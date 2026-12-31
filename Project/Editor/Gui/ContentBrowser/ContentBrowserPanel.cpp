#include "ContentBrowserPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Gui/Widgets/AssetItemWidget.h"
#include "Editor/Services/EditorSettings.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/SceneEditService.h"
#include "Editor/Core/EditorSession.h"
#include "Foundation/Logging/Logger.h"
#include "Editor/Services/ContentDragPayload.h"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <sstream>
#include <iomanip>
#include "ThirdParty/nlohmann/json.hpp"
#include <chrono>

namespace NexusEngine {
ContentBrowserPanel::ContentBrowserPanel(AssetCatalog &assets, std::function<void(const std::filesystem::path &)> open,
                                         AssetCatalog *sources, SourceCreationService *creation,
                                         EditorSettingsStore *settings, AssetCatalog *levels,
                                         std::shared_ptr<ContentBrowserServices> services, std::string id)
    : creation_(creation), assets_(assets), sources_(sources), settings_(settings), open_(std::move(open)) {
    services_ = std::move(services);
    id_ = std::move(id);
    titleKey_ = id_ == "ContentBrowser" ? "panel.content" : "panel.content" + id_.substr(14);
    const auto projectKey = AssetCatalog::Utf8(assets.Root());
    settingsKey_ = projectKey + (id_ == "ContentBrowser" ? "" : "#" + id_);
    if (!services_) {
        services_ = std::make_shared<ContentBrowserServices>();
        services_->AddRoot("Content", "browser.assets", "content", assets);
        if (sources) {
            services_->AddRoot("Source", "browser.source", "source", *sources, false, true);
        }
        if (levels) {
            services_->AddRoot("Levels", "asset.level", "asset_level", *levels);
        }
        services_->library.Initialize(settings, projectKey,
                                      settings ? settings->ProjectDirectory() : std::filesystem::path{});
    }
    services_->settings = settings_;
    fileRevision_ = services_->fileRevision;
    SyncRoots();
    state_.Load(settings_, settingsKey_);
    state_.history.Visit({0, roots_[0].current});
    folders_.push_back({0, roots_[0].current});
    if (settings_) {
        const auto preferences = settings_->user.contentBrowser.find(settingsKey_ + ".extras");
        if (preferences != settings_->user.contentBrowser.end()) {
            try {
                const auto value = nlohmann::json::parse(preferences->second);
                recursive_ = value.value("recursive", false);
                showEngine_ = value.value("engine", false);
                showEditor_ = value.value("editor", false);
                showProject_ = value.value("project", true);
                showDeveloper_ = value.value("developer", false);
                showPlugins_ = value.value("plugins", false);
            } catch (const std::exception &) {
            }
        }
    }
    if (creation_) {
        sourceRevision_ = creation_->Revision();
    }
}
void ContentBrowserPanel::RegisterRoot(std::string labelKey, std::string icon, AssetCatalog &catalog) {
    services_->AddRoot(labelKey, labelKey, icon, catalog);
    SyncRoots();
}
std::array<float, 2> ContentBrowserPanel::InitialSize() const noexcept {
    // 新規のfloating BrowserでもToolbarとSourcesを操作できる幅を確保する。
    return {900, 540};
}
std::string_view ContentBrowserPanel::Id() const noexcept {
    return id_;
}
std::string_view ContentBrowserPanel::TitleKey() const noexcept {
    return titleKey_;
}
void ContentBrowserPanel::Persist() {
    if (settings_) {
        settings_->user.contentBrowser[settingsKey_ + ".extras"] =
            nlohmann::json{{"recursive", recursive_}, {"engine", showEngine_}, {"editor", showEditor_},
                           {"project", showProject_}, {"developer", showDeveloper_}, {"plugins", showPlugins_}}.dump();
    }

    if (!state_.Save(settings_, settingsKey_)) {
        error_ = "Could not save Content Browser preferences.";
    }
}
bool ContentBrowserPanel::Navigate(size_t root, const std::filesystem::path &path, bool history) {
    if (root >= roots_.size() || !roots_[root].catalog->Navigate(path)) {
        error_ = "The folder is unavailable or outside this project's registered roots. Refresh the listing.";
        return false;
    }
    rootIndex_ = root;
    roots_[root].current = roots_[root].catalog->Current();
    virtualView_.clear();
    collectionId_.clear();
    folders_ = {{root, roots_[root].current}};
    state_.selection.clear();
    if (history) {
        state_.history.Visit({root, roots_[root].catalog->Current()});
    }
    return true;
}
void ContentBrowserPanel::Open(const std::filesystem::path &path) {
    const auto selectedRoot = services_->RootFor(path);
    const auto &handler = (selectedRoot ? services_->roots[*selectedRoot].catalog : roots_[rootIndex_].catalog)
                              ->Types()
                              .Classify(path, false);
    const auto reference = services_->Reference(path);
    if (reference) {
        static_cast<void>(services_->library.Opened(*reference));
    }
    if (handler.open) {
        handler.open(path);
    } else if (open_) {
        open_(path);
    }
}
void ContentBrowserPanel::DrawAssetView(const EditorContext &context) {
    auto &catalog = *roots_[rootIndex_].catalog;
    const auto snapshot = Listing();
    std::ostringstream key;
    key << std::quoted(state_.search) << static_cast<int>(state_.sort) << state_.descending << state_.folderFirst
        << state_.showFolders << state_.showSourceFiles;
    key << "hidden:";
    for (const auto &hidden : state_.hiddenTypes) {
        key << std::quoted(hidden);
    }
    key << "filters:";
    for (const auto &filter : state_.filters) {
        key << std::quoted(filter);
    }
    if (visibleSnapshot_ != snapshot || visibleKey_ != key.str()) {
        visibleSnapshot_ = snapshot;
        visibleKey_ = key.str();
        visible_ = state_.Visible(*snapshot, catalog.Types());
        if (virtualView_ == "Recent") {
            std::map<std::filesystem::path, size_t> order;
            for (size_t index = 0; index < snapshot->size(); ++index) {
                order[(*snapshot)[index].path] = index;
            }
            std::ranges::sort(visible_, [&](const auto &a, const auto &b) {
                return order.at(a.path) < order.at(b.path);
            });
        }
        if (virtualView_ == "Modified" && visible_.size() > 1000) {
            visible_.resize(1000);
        }
    }
    ImGui::BeginChild("asset-list", {0, -ImGui::GetFrameHeightWithSpacing()});
    DrawPendingSource(context);
    const bool grid = state_.view == ContentViewMode::Grid;
    const bool details = state_.view == ContentViewMode::Details;
    const auto tile = UI::MeasureAssetTiles(ImGui::GetContentRegionAvail().x,
        state_.thumbnailSize * ImGui::GetFontSize() / 18.f);
    const int columns = grid ? tile.columns : 1;
    const bool table = (grid || details) && !visible_.empty();
    const bool tableOpen =
        table && ImGui::BeginTable("ContentItems", grid ? columns : 4,
            ImGuiTableFlags_SizingStretchSame | (details ? ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable : 0));
    if (details && tableOpen) {
        ImGui::TableSetupColumn(context.text.Text("cb.name").c_str(), ImGuiTableColumnFlags_WidthStretch, 2.3f);
        ImGui::TableSetupColumn(context.text.Text("cb.type").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.25f);
        ImGui::TableSetupColumn(context.text.Text("cb.size").c_str(), ImGuiTableColumnFlags_WidthStretch, .85f);
        ImGui::TableSetupColumn(context.text.Text("cb.modified").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();
    }
    if (visible_.empty()) {
        // 空の一覧も従来の右クリック・Prefab受け口を保持する。実データの有無のみ示す。
        const auto empty = context.text.Text(state_.search.empty() && state_.filters.empty() ?
            "cb.emptyFolder" : "cb.noMatches");
        ImGui::TextDisabled("%s", empty.c_str());
    }
    ImGuiListClipper clipper;
    const float itemHeight = grid ? tile.itemHeight : ImGui::GetFrameHeight();
    // 可視行の実際の高さ（Table CellPaddingを含む）をClipperに計測させ、
    // scroll後もカードのクリック位置と表示を一致させる。
    clipper.Begin(table && !tableOpen ? 0 : static_cast<int>((visible_.size() + columns - 1) / columns));
    if (revealScroll_ && (!table || tableOpen)) {
        const auto target = std::ranges::find(visible_, *revealScroll_, &AssetEntry::path);
        if (target != visible_.end()) {
            clipper.IncludeItemByIndex(static_cast<int>((target - visible_.begin()) / columns));
        } else {
            revealScroll_.reset();
        }
    }
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int column = 0; column < columns; ++column) {
                const auto index = static_cast<size_t>(row * columns + column);
                if (index >= visible_.size()) {
                    break;
                }
                const auto &entry = visible_[index];
                const auto ownerRoot = services_->RootFor(entry.path);
                const auto &type =
                    (ownerRoot ? services_->roots[*ownerRoot].catalog : &catalog)->Types().Find(entry.typeKey);
                // 操作はMaterialのまま、派生材質の表示だけを区別する。
                const auto icon = type.id == "Material" && _wcsicmp(entry.path.extension().c_str(), L".nxmatinstance") == 0
                    ? std::string_view{"asset_material_instance"} : std::string_view{type.icon};
                const auto path = AssetCatalog::Utf8(entry.path);
                ImGui::PushID(path.c_str());
                if (tableOpen) {
                    ImGui::TableNextColumn();
                }
                const auto start = ImGui::GetCursorScreenPos();
                const float width = ImGui::GetContentRegionAvail().x;
                const bool selected = state_.Selected(entry.path);
                bool clicked = false;
                {
                    const UI::SelectedItemStyleScope selectionStyle(selected);
                    clicked = ImGui::Selectable("###ContentItem", selected, ImGuiSelectableFlags_AllowDoubleClick,
                                                {0, itemHeight});
                }
                if (selected) {
                    UI::DrawSelectionIndicator(grid);
                }
                if (clicked) {
                    state_.Select(visible_, index, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
                    services_->Select(state_.selection, context.selection.Revision());
                    if (ImGui::IsMouseDoubleClicked(0)) {
                        if (entry.directory) {
                            if (ownerRoot) {
                                pendingNavigate_ = ContentLocation{*ownerRoot, entry.path};
                            }
                        } else {
                            Open(entry.path);
                        }
                    }
                }
                if (revealScroll_ && entry.path == *revealScroll_) {
                    // Clipperに強制提出した行でも次frameに沿ってscrollerを移動する。
                    ImGui::SetScrollHereY(.5f);
                    revealScroll_.reset();
                }
                const bool highlight = ImGui::IsItemHovered();
                const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
                const auto image =
                    grid && context.assets && type.preview != ContentPreview::None
                        ? context.assets->PreviewImage(path, type.preview == ContentPreview::Texture, -1)
                        : ImTextureRef{};
                UI::DrawAssetItemVisual(start, width, itemHeight, grid ? tile.previewSide : 0.f,
                    icon, entry.name, context.text.Text(type.labelKey), image, state_.Selected(entry.path), highlight,
                    entry.missing, services_->documents.Dirty(entry.path),
                    ownerRoot && services_->roots[*ownerRoot].readOnly);
                if (entry.directory) {
                    FolderDrop(context, entry.path);
                }
                if (ImGui::BeginPopupContextItem("ContentItemActions")) {
                    if (!state_.Selected(entry.path)) {
                        state_.Select(visible_, index, false, false);
                    }
                    DrawEntryActions(context, entry);
                    ImGui::EndPopup();
                }
                if (ImGui::BeginDragDropSource()) {
                    if (!state_.Selected(entry.path)) {
                        state_.Select(visible_, index, false, false);
                    }
                    if (state_.selection.size() > 1 || entry.directory) {
                        const auto payload = ContentDragPayload::Encode(state_.selection);
                        if (payload) {
                            ImGui::SetDragDropPayload("NEXUS_CONTENT_ITEMS", payload->data(), payload->size());
                        }
                        ImGui::Text("%zu items", state_.selection.size());
                    } else {
                        // 単一fileは既存Details / Animation Editorの契約を保つ。
                        ImGui::SetDragDropPayload(type.source ? "NEXUS_SOURCE_PATH" : "NEXUS_ASSET_PATH", path.c_str(),
                                                  path.size() + 1);
                        ImGui::TextUnformatted(entry.name.c_str());
                    }
                    ImGui::EndDragDropSource();
                }
                if (hovered && !ImGui::GetDragDropPayload()) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.f);
                    ImGui::TextWrapped("%s", entry.name.c_str());
                    ImGui::TextDisabled("%s", context.text.Text(type.labelKey).c_str());
                    ImGui::TextWrapped("%s", path.c_str());
                    ImGui::PopTextWrapPos();
                    if (context.assets && type.preview != ContentPreview::None) {
                        context.assets->DrawPreview(path, type.preview == ContentPreview::Texture, -1, 160);
                    }
                    ImGui::EndTooltip();
                }
                if (details && tableOpen) {
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(context.text.Text(type.labelKey).c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%llu B", static_cast<unsigned long long>(entry.bytes));
                    ImGui::TableNextColumn();
                    const auto stamp = std::chrono::clock_cast<std::chrono::system_clock>(entry.modified);
                    const auto time = std::chrono::system_clock::to_time_t(stamp);
                    std::tm value{};
                    gmtime_s(&value, &time);
                    char text[32]{};
                    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &value);
                    ImGui::TextUnformatted(text);
                }
                ImGui::PopID();
            }
        }
    }
    if (tableOpen) {
        ImGui::EndTable();
    }
    if (ImGui::BeginPopupContextWindow("ContentCreateActions",
                                       ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        DrawCreateMenu(context, roots_[rootIndex_].current);
        ImGui::Separator();
        DrawClipboardActions(context, roots_[rootIndex_].current);
        ImGui::Separator();
        if (UI::IconMenuItem("folder", context.text.Text("cb.newFolder").c_str(), false,
                             !context.session.IsPlaying() && !roots_[rootIndex_].readOnly)) {
            folderRequested_ = true;
        }
        if (UI::IconMenuItem("refresh", context.text.Text("asset.refresh").c_str())) {
            catalog.Refresh();
            if (context.assets) {
                context.assets->RefreshPreviews();
            }
        }
        if (UI::IconMenuItem("view_list", context.text.Text("cb.selectAll").c_str(), false, !visible_.empty())) {
            state_.selection.clear();
            for (const auto& entry : visible_) {
                state_.selection.push_back(entry.path);
            }
            services_->Select(state_.selection, context.selection.Revision());
        }
        if (UI::IconMenuItem("viewport.select", context.text.Text("cb.clearSelection").c_str(), false, !state_.selection.empty())) {
            state_.selection.clear();
            services_->ClearSelection();
        }
        if (UI::IconMenuItem("filter", context.text.Text("cb.clearFilters").c_str())) {
            state_.filters.clear();
            state_.search.clear();
            Persist();
        }
        ImGui::EndPopup();
    }
    if (!pendingSourceModule_ && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A)) {
        state_.selection.clear();
        for (const auto &entry : visible_) {
            state_.selection.push_back(entry.path);
        }
        services_->Select(state_.selection, context.selection.Revision());
    }
    // Text入力・Popupと競合させず、このBrowserにfocusがある時だけfile操作を受け取る。
    if (!pendingSourceModule_ && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        const auto& io = ImGui::GetIO();
        if (io.KeyCtrl && !io.KeyAlt && !io.KeyShift) {
            if (ImGui::IsKeyPressed(ImGuiKey_C)) {
                CopyFiles(false);
            }
            if (!context.session.IsPlaying() && ImGui::IsKeyPressed(ImGuiKey_X)) {
                CopyFiles(true);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_V)) {
                PasteFiles(context, roots_[rootIndex_].current);
            }
        } else if (!io.KeyCtrl && !io.KeyAlt && !io.KeyShift) {
            if (ImGui::IsKeyPressed(ImGuiKey_F2) && !context.session.IsPlaying() && !roots_[rootIndex_].readOnly &&
                state_.selection.size() == 1) {
                renameSource_ = state_.selection.front();
                const auto root = services_->RootFor(renameSource_);
                if (root && !services_->roots[*root].readOnly) {
                    const auto relative = AssetCatalog::Utf8(renameSource_.lexically_relative(services_->roots[*root].catalog->Root()));
                    std::snprintf(renamePath_.data(), renamePath_.size(), "%s", relative.c_str());
                    renameRequested_ = true;
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Enter) && state_.selection.size() == 1) {
                const auto selected = state_.selection.front();
                const auto entry = std::ranges::find(visible_, selected, &AssetEntry::path);
                const auto root = services_->RootFor(selected);
                if (entry != visible_.end() && root) {
                    if (entry->directory) {
                        pendingNavigate_ = ContentLocation{*root, selected};
                    } else {
                        Open(selected);
                    }
                }
            }
        }
    }
    if (ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && ImGui::IsMouseClicked(0) && !ImGui::GetIO().KeyCtrl) {
        state_.selection.clear();
        services_->ClearSelection();
    }
    ImGui::EndChild();
    // Folder rows have smaller drop rectangles and take priority over the list.
    // Merged and virtual views do not have a single destination directory.
    if (virtualView_.empty() && folders_.size() == 1) {
        FolderDrop(context, folders_.front().path, true);
    }
    UI::EditorIcon("info");
    ImGui::SameLine();
    if (visible_.size() != snapshot->size()) {
        ImGui::Text(context.text.Text("cb.filteredStatus").c_str(), visible_.size(), snapshot->size(),
                    state_.selection.size());
    } else {
        ImGui::Text(context.text.Text("cb.status").c_str(), visible_.size(), state_.selection.size());
    }
}
void ContentBrowserPanel::Draw(const EditorContext &context) {
    SyncRoots();
    if(id_ == "ContentBrowser" && services_->revealAsset) {
        const auto file = std::move(*services_->revealAsset);
        services_->revealAsset.reset();
        const auto root = services_->RootFor(file);
        std::error_code error;
        if (root && std::filesystem::is_regular_file(file, error) && !error &&
            Navigate(*root, file.parent_path(), true)) {
            // Revealは表示だけの明示要求。主SelectionServiceやAsset GUIDを書き換えず、
            // 絞込/表示範囲を一時解除して対象行を必ず提出する。
            state_.search.clear();
            state_.filters.clear();
            recursive_ = false;
            const auto& current = roots_[*root];
            const auto& type = current.catalog->Types().Classify(file, false);
            state_.hiddenTypes.erase(type.labelKey);
            if (type.source) {
                state_.showSourceFiles = true;
            }
            if (current.engine) {
                showEngine_ = true;
            } else if (current.plugin) {
                showPlugins_ = true;
            } else if (current.id == "Editor") {
                showEditor_ = true;
            } else if (current.id == "Developer") {
                showDeveloper_ = true;
            } else {
                showProject_ = true;
            }
            if (const auto listing = current.catalog->Snapshot(file.parent_path());
                std::ranges::find(*listing, file, &AssetEntry::path) == listing->end()) {
                current.catalog->Refresh();
            }
            state_.selection = {file};
            revealScroll_ = file;
        } else {
            error_ = context.text.Text("cb.revealUnavailable");
        }
    }
    services_->Poll();
    DrawToolbar(context);
    healthPanel_.Draw(healthRequested_, *services_, context.text, import_.ErrorText());
    healthRequested_ = false;
    DrawSourceBuild(context);
    if (!ImGui::BeginTable("browser", state_.showSources ? 2 : 1,
                           ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        return;
    }
    if (state_.showSources) {
        const float initialWidth = std::min(190.f * ImGui::GetStyle().FontScaleMain,
            ImGui::GetContentRegionAvail().x * .38f);
        ImGui::TableSetupColumn("folders", ImGuiTableColumnFlags_WidthFixed, initialWidth);
    }
    ImGui::TableSetupColumn("assets", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (state_.showSources) {
        ImGui::BeginChild("ContentSources", {0, 0});
        DrawSources(context);
        ImGui::EndChild();
        ImGui::TableNextColumn();
    }
    DrawAssetView(context);
    ImGui::EndTable();
    // フレームごとのcontextを保持せず、ワークスペース所有の編集サービスを使う。
    if (prefabDrop_ && context.content) {
        const auto [folder, root] = *prefabDrop_;
        prefabDrop_.reset();
        creationFolder_ = folder;
        pendingCreator_ = ContentAssetCreator{"prefab.create", "asset_prefab", ".nxprefab",
            [edits = &context.sceneEdits, session = &context.session, assets = context.content->Root(),
                generation = context.session.Generation(), root](const std::filesystem::path& file) -> Result<void> {
                if (session->Generation() != generation) {
                    return std::unexpected(Error(ErrorCategory::Scene, 50, "The scene changed. Drag the entity again."));
                }
                return edits->CreatePrefab(assets, file.parent_path(), root, file.filename());
            }, {}};
    }
    if (prefabVariant_ && context.content) {
        const auto base = std::move(*prefabVariant_);
        prefabVariant_.reset();
        creationFolder_ = base.parent_path();
        pendingCreator_ = ContentAssetCreator{"prefab.variant", "asset_prefab", ".nxprefab",
            [edits = &context.sceneEdits, assets = context.content->Root(), base](const std::filesystem::path& file) {
                return edits->CreatePrefabVariant(assets, base, file.filename());
            }, {}};
    }
    if (pendingNavigate_) {
        Navigate(pendingNavigate_->root, pendingNavigate_->path);
        pendingNavigate_.reset();
    }
    DrawSourceCreation(context);
    DrawDialogs(context);
    DrawLibraryDialogs(context);
    DrawImport(context);
    batchEdit_.Draw(context, services_, state_.selection, [this](auto moves) {
        RequestMoves(std::move(moves));
    });
    DrawMutation(context);
    if (attach_) {
        const auto *type = context.types.Find(*attach_);
        if (!type || attachSelectionRevision_ != context.selection.Revision() ||
            !context.sceneEdits.AddComponent(*type)) {
            error_ = context.text.Text("edit.rejected");
        }
        attach_.reset();
    }
}
} // namespace NexusEngine
