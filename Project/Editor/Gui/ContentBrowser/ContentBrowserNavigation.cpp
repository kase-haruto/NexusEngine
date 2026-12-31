#include "ContentBrowserPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/AssetItemWidget.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Core/EditorSession.h"
#include "Foundation/Utility/String/ConvertString.h"
#include <algorithm>
#include "Editor/Services/ContentDragPayload.h"
#include <cstdio>

namespace NexusEngine {
void ContentBrowserPanel::DrawToolbar(const EditorContext &context) {
    const float iconWidth = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 2.f;
    const auto nextIcon = [iconWidth] {
        UI::ContinueToolbarRow(iconWidth);
    };
    const auto button = [&](const char *icon, const char *key, bool enabled = true, bool selected = false, const char* stableId = nullptr) {
        const auto label = context.text.Label(key, stableId ? stableId : icon);
        return UI::IconButton(icon, label.c_str(), enabled, selected);
    };
    if (button("back", "cb.back", state_.history.CanBack())) {
        if (auto location = state_.history.Back()) {
            Navigate(location->root, location->path, false);
        }
    }
    nextIcon();
    if (button("forward", "cb.forward", state_.history.CanForward())) {
        if (auto location = state_.history.Forward()) {
            Navigate(location->root, location->path, false);
        }
    }
    nextIcon();
    if (button("folder_up", "asset.up", roots_[rootIndex_].current != roots_[rootIndex_].catalog->Root())) {
        Navigate(rootIndex_, roots_[rootIndex_].current.parent_path());
    }
    nextIcon();
    if (button("add", "browser.create", !context.session.IsPlaying() && !roots_[rootIndex_].readOnly)) {
        ImGui::OpenPopup("ContentAdd");
    }
    if (ImGui::BeginPopup("ContentAdd")) {
        DrawCreateMenu(context, roots_[rootIndex_].current);
        if (UI::IconMenuItem("folder", context.text.Text("cb.newFolder").c_str(), false,
                             !roots_[rootIndex_].readOnly)) {
            folderRequested_ = true;
        }
        ImGui::EndPopup();
    }
    nextIcon();
    if (button("import", "cb.import",
               !context.session.IsPlaying() && !roots_[rootIndex_].readOnly && !roots_[rootIndex_].source)) {
        RequestImport();
    }
    nextIcon();
    if (button("save", "cb.saveLevel", context.commands.CanExecute("file.save"))) {
        context.commands.Execute("file.save");
    }
    nextIcon();
    if (button("save_all", "cb.saveAll", services_->documents.AnyDirty() && !context.session.IsPlaying())) {
        const auto result = services_->documents.SaveAll();
        if (!result) {
            error_ = result.error().GetMessageText();
        }
    }
    nextIcon();
    if (button("refresh", "asset.refresh")) {
        for (const auto &root : roots_) {
            root.catalog->Refresh();
        }
        const auto libraryReload = services_->library.Reload();
        if (!libraryReload) {
            error_ = libraryReload.error().GetMessageText();
        }
        if (context.assets) {
            context.assets->RefreshPreviews();
        }
    }
    nextIcon();
    if (button("copy_path", "cb.editPath")) {
        ImGui::OpenPopup("ContentPathInput");
    }
    nextIcon();
    if (button("folder", "cb.sources", true, state_.showSources)) {
        state_.showSources = !state_.showSources;
        Persist();
    }
    nextIcon();
    if (button("asset.batchEdit", "cb.batch.title", !context.session.IsPlaying() && state_.selection.size() > 1 &&
        state_.selection.size() <= 256 && !mutation_.Busy() && !import_.Busy() && !mutationRequested_ && !importRequested_, false, "rename")) {
        batchEdit_.Open(state_.selection, context.session.Generation());
    }
    nextIcon();
    if (button("asset.health", "cb.health.title", true, false, "info")) {
        healthRequested_ = true;
    }
    if (context.session.IsDirty()) {
        UI::ContinueToolbarRow(ImGui::GetFontSize());
        UI::EditorIcon("dirty");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", context.text.Text("cb.dirtyLevel").c_str());
        }
    }
    const auto &active = roots_[rootIndex_];
    auto &catalog = *active.catalog;
    if (ImGui::BeginPopup("ContentPathInput")) {
        ImGui::SetNextItemWidth(std::min(420.f * ImGui::GetStyle().FontScaleMain, ImGui::GetIO().DisplaySize.x * .8f));
        if (ImGui::InputTextWithHint("##ContentDirectPath", context.text.Text("cb.pathHint").c_str(),
                                     directPath_.data(), directPath_.size(), ImGuiInputTextFlags_EnterReturnsTrue)) {
            const std::filesystem::path requested{ConvertString(std::string(directPath_.data()))};
            pendingNavigate_ =
                ContentLocation{rootIndex_, requested.is_absolute() ? requested : active.catalog->Root() / requested};
        }
        ImGui::EndPopup();
    }

    // 表示中のスコープを独立した場所行に示し、virtual/複数folderで古いpathを
    // 現在地として見せない。従来の書き込み先はTooltipで明示する。
    if (!virtualView_.empty() || folders_.size() != 1) {
        std::string location = context.text.Text("cb.multiFolders") + " (" + std::to_string(folders_.size()) + ")";
        if (virtualView_ == "Recent") {
            location = context.text.Text("cb.recentOpened");
        } else if (virtualView_ == "Modified") {
            location = context.text.Text("cb.recentModified");
        } else if (virtualView_ == "Collection") {
            location = context.text.Text("cb.collections");
            if (const auto* collection = services_->library.Find(collectionId_)) {
                location += " / " + collection->name;
            }
        }
        // Sourcesを閉じても仮想一覧から通常のfolderへ戻れる。既存Navigateを使う。
        if (UI::IconButton("folder_up", context.text.Label("cb.returnFolder", "ReturnContentFolder").c_str())) {
            pendingNavigate_ = ContentLocation{rootIndex_, active.current};
        }
        UI::ContinueToolbarRow(ImGui::GetFontSize() * 5.f);
        UI::IconSectionHeading(virtualView_ == "Collection" ? "collection" : "folder_open", location);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s: %s", context.text.Text("cb.commandFolder").c_str(),
                AssetCatalog::Utf8(active.current).c_str());
        }
    } else {
        const auto& location = folders_.front();
        const auto& scope = roots_[location.root];
        const auto rootPath = scope.catalog->Root();
        auto path = rootPath;
        const float maxWidth = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto crumb = [&](const std::string& name, const std::filesystem::path& folder, bool first) {
            const float width = std::min(maxWidth, ImGui::CalcTextSize(name.c_str(), nullptr, true).x +
                ImGui::GetStyle().FramePadding.x * 2.f);
            if (!first) {
                // 矢印も含めて実際の行幅に収まる時だけ続ける。折返しは単独buttonから。
                const float separator = ImGui::CalcTextSize(">").x;
                const float spacing = ImGui::GetStyle().ItemSpacing.x;
                const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
                if (ImGui::GetItemRectMax().x + spacing * 2.f + separator + width <= right) {
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled(">");
                    ImGui::SameLine();
                }
            }
            const bool current = folder == location.path;
            if (current) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
            }
            if (ImGui::Button(name.c_str(), {width, 0.f})) {
                pendingNavigate_ = ContentLocation{location.root, folder};
            }
            if (current) {
                UI::DrawSelectionIndicator(true);
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
                if (location.root != rootIndex_ || location.path != active.current) {
                    ImGui::SetTooltip("%s%s%s: %s", AssetCatalog::Utf8(folder).c_str(), "\n",
                        context.text.Text("cb.commandFolder").c_str(), AssetCatalog::Utf8(active.current).c_str());
                } else {
                    ImGui::SetTooltip("%s", AssetCatalog::Utf8(folder).c_str());
                }
            }
            FolderDrop(context, folder);
        };
        crumb(context.text.Text(scope.label), rootPath, true);
        for (const auto &part : location.path.lexically_relative(rootPath)) {
            if (part == "." || part.empty()) {
                continue;
            }
            path /= part;
            ImGui::PushID(AssetCatalog::Utf8(path).c_str());
            crumb(AssetCatalog::Utf8(part), path, false);
            ImGui::PopID();
        }
    }
    ImGui::Separator();
    if (button("filter", "cb.filters", true, !state_.filters.empty())) {
        ImGui::OpenPopup("ContentFilters");
    }
    if (ImGui::BeginPopup("ContentFilters")) {
        for (const auto &type : catalog.Types().Types()) {
            bool enabled = state_.filters.contains(type.labelKey);
            if (UI::IconMenuItem(type.icon, context.text.Text(type.labelKey).c_str(), enabled)) {
                enabled = !enabled;
                if (enabled) {
                    state_.filters.insert(type.labelKey);
                } else {
                    state_.filters.erase(type.labelKey);
                }
                Persist();
            }
        }
        if (ImGui::Button(context.text.Text("cb.clearFilters").c_str())) {
            state_.filters.clear();
            Persist();
        }
        ImGui::EndPopup();
    }
    const auto clearLabel = context.text.Label("cb.clearQuery", "ClearContentQuery");
    const float clearWidth = ImGui::CalcTextSize(clearLabel.c_str(), nullptr, true).x +
        ImGui::GetStyle().FramePadding.x * 2.f;
    UI::ContinueToolbarRow(ImGui::GetFontSize() * 6.f);
    const float available = ImGui::GetContentRegionAvail().x;
    const float controlsWidth = clearWidth + iconWidth * 5.f + ImGui::GetStyle().ItemSpacing.x * 6.f;
    const float searchWidth = available >= controlsWidth + ImGui::GetFontSize() * 8.f
        ? available - controlsWidth : available;
    UI::SearchBar("ContentBrowserSearch", state_.search, context.text.Text("cb.searchHint").c_str(), searchWidth);
    UI::ContinueToolbarRow(clearWidth);
    ImGui::BeginDisabled(state_.search.empty() && state_.filters.empty());
    if (ImGui::Button(clearLabel.c_str(), {clearWidth, 0.f})) {
        state_.search.clear();
        state_.filters.clear();
        Persist();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", context.text.Text("cb.clearQueryHelp").c_str());
    }
    ImGui::EndDisabled();
    const auto query = ContentSearchParser::Parse(state_.search);
    searchError_ = query.error;
    nextIcon();
    if (button("view_grid", "cb.grid", true, state_.view == ContentViewMode::Grid)) {
        state_.view = ContentViewMode::Grid;
        Persist();
    }
    nextIcon();
    if (button("view_list", "cb.list", true, state_.view == ContentViewMode::List)) {
        state_.view = ContentViewMode::List;
        Persist();
    }
    nextIcon();
    if (button("view_details", "cb.details", true, state_.view == ContentViewMode::Details)) {
        state_.view = ContentViewMode::Details;
        Persist();
    }
    nextIcon();
    if (button(state_.descending ? "sort_descending" : "sort_ascending", "cb.reverseSort")) {
        state_.descending = !state_.descending;
        Persist();
    }
    nextIcon();
    if (button("settings", "cb.settings")) {
        ImGui::OpenPopup("ContentSettings");
    }
    if (ImGui::BeginPopup("ContentSettings")) {
        bool changed = false;
        int sort = static_cast<int>(state_.sort);
        const std::array sortLabels{context.text.Text("cb.name"), context.text.Text("cb.type"),
            context.text.Text("cb.size"), context.text.Text("cb.modified")};
        const char* sorts[] = {sortLabels[0].c_str(), sortLabels[1].c_str(), sortLabels[2].c_str(), sortLabels[3].c_str()};
        if (ImGui::Combo(context.text.Text("cb.sort").c_str(), &sort, sorts, 4)) {
            state_.sort = static_cast<ContentSort>(sort);
            changed = true;
        }
        changed |= ImGui::Checkbox(context.text.Text("cb.showProjectContent").c_str(), &showProject_);
        changed |= ImGui::Checkbox(context.text.Text("cb.developerContent").c_str(), &showDeveloper_);
        changed |= ImGui::Checkbox(context.text.Text("cb.engineContent").c_str(), &showEngine_);
        changed |= ImGui::Checkbox(context.text.Text("cb.showEditorContent").c_str(), &showEditor_);
        changed |= ImGui::Checkbox(context.text.Text("cb.pluginContent").c_str(), &showPlugins_);
        changed |= ImGui::Checkbox(context.text.Text("cb.recursive").c_str(), &recursive_);
        bool automatic = catalog.AutomaticRefresh();
        if (ImGui::Checkbox(context.text.Text("cb.automatic").c_str(), &automatic)) {
            for (auto &value : roots_) {
                if (!value.engine && !value.plugin) {
                    value.catalog->SetAutomaticRefresh(automatic);
                }
            }
            if (settings_) {
                settings_->user.contentBrowser[AssetCatalog::Utf8(assets_.Root()) + ".monitor"] =
                    automatic ? "on" : "off";
                if (!settings_->SaveUser()) {
                    error_ = "Could not save monitor preferences.";
                }
            }
        }
        if (!catalog.WatchStatus().empty()) {
            ImGui::TextWrapped("%s", catalog.WatchStatus().c_str());
        }
        changed |= ImGui::Checkbox(context.text.Text("cb.sources").c_str(), &state_.showSources);
        changed |= ImGui::Checkbox(context.text.Text("cb.folders").c_str(), &state_.showFolders);
        changed |= ImGui::Checkbox(context.text.Text("cb.sourceFiles").c_str(), &state_.showSourceFiles);
        for (const auto &type : catalog.Types().Types()) {
            if (!type.source) {
                continue;
            }
            bool shown = !state_.hiddenTypes.contains(type.labelKey);
            if (ImGui::Checkbox(context.text.Text(type.labelKey).c_str(), &shown)) {
                if (shown) {
                    state_.hiddenTypes.erase(type.labelKey);
                } else {
                    state_.hiddenTypes.insert(type.labelKey);
                }
                changed = true;
            }
        }
        changed |= ImGui::Checkbox(context.text.Text("cb.folderFirst").c_str(), &state_.folderFirst);
        changed |=
            ImGui::SliderFloat(context.text.Text("cb.thumbnailSize").c_str(), &state_.thumbnailSize, 40, 160, "%.0f");
        if (changed) {
            Persist();
        }
        ImGui::TextWrapped(
            "%s", context.text.Text(catalog.AutomaticRefresh() ? "cb.autoDescription" : "cb.manualRefresh").c_str());
        ImGui::EndPopup();
    }
    if (!searchError_.empty()) {
        ImGui::TextWrapped("%s", searchError_.c_str());
    }
    if (!error_.empty()) {
        UI::EditorIcon("warning");
        nextIcon();
        ImGui::TextWrapped("%s", error_.c_str());
        if (ImGui::SmallButton(context.text.Text("cb.dismiss").c_str())) {
            error_.clear();
        }
    }
}
void ContentBrowserPanel::DrawSources(const EditorContext &context) {
    UI::IconSectionHeading("favorite", context.text.Text("cb.favorites"));
    if (state_.favorites.empty()) {
        ImGui::TextDisabled("%s", context.text.Text("cb.noFavorites").c_str());
    }
    for (const auto &path : state_.favorites) {
        ImGui::PushID(AssetCatalog::Utf8(path).c_str());
        UI::EditorIcon("favorite");
        ImGui::SameLine();
        if (ImGui::Selectable(AssetCatalog::Utf8(path.filename()).c_str())) {
            for (size_t i = 0; i < roots_.size(); ++i) {
                const auto relative = path.lexically_relative(roots_[i].catalog->Root());
                if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
                    continue;
                }
                if (roots_[i].catalog->Navigate(path)) {
                    pendingNavigate_ = ContentLocation{i, path};
                } else {
                    Open(path);
                }
                break;
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", AssetCatalog::Utf8(path).c_str());
        }
        if (ImGui::BeginPopupContextItem("FavoriteActions")) {
            if (UI::IconMenuItem("favorite", context.text.Text("cb.removeFavorite").c_str())) {
                // 描画中のvectorを変更しない。削除候補を値で保存しloop後に適用する。
                favoriteRemoval_ = path;
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (favoriteRemoval_) {
        state_.ToggleFavorite(*favoriteRemoval_);
        favoriteRemoval_.reset();
        Persist();
    }
    UI::IconSectionHeading("project", context.text.Text("cb.project"));
    UI::SearchBar("ContentFolderSearch", state_.folderSearch, context.text.Text("cb.folderSearch").c_str());
    std::function<void(size_t, const std::filesystem::path &, size_t)> tree;
    tree = [&](size_t root, const std::filesystem::path &path, size_t depth) {
        auto &catalog = *roots_[root].catalog;
        const auto key = AssetCatalog::Utf8(path);
        ImGui::PushID(static_cast<int>(root));
        ImGui::PushID(key.c_str());
        const bool top = path == catalog.Root();
        const auto name = top ? context.text.Text(roots_[root].label) : AssetCatalog::Utf8(path.filename());
        // 検索しても未展開の全treeを走査しない。既に表示した子の名前を絞り込む。
        const bool selected = std::ranges::find(folders_, ContentLocation{root, path}) != folders_.end();
        const auto flags = ImGuiTreeNodeFlags_OpenOnArrow | (top ? ImGuiTreeNodeFlags_DefaultOpen : 0) |
                           (selected ? ImGuiTreeNodeFlags_Selected : 0);
        bool open = false;
        {
            const UI::SelectedItemStyleScope selectionStyle(selected);
            open = ImGui::TreeNodeEx("folder", flags, "    %s", name.c_str());
        }
        if (selected) {
            UI::DrawSelectionIndicator();
        }
        const auto start = ImGui::GetItemRectMin();
        UI::DrawEditorIcon(open ? "folder_open" : "folder", {start.x + ImGui::GetTreeNodeToLabelSpacing(), start.y + 1},
                           ImGui::GetFontSize());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            ChooseFolder(root, path, ImGui::GetIO().KeyCtrl);
        }
        FolderDrop(context, path);
        if (ImGui::BeginDragDropSource()) {
            std::vector<std::filesystem::path> paths;
            if (std::ranges::find(folders_, ContentLocation{root, path}) != folders_.end()) {
                for (const auto &folder : folders_) {
                    paths.push_back(folder.path);
                }
            } else {
                paths.push_back(path);
            }
            const auto payload = ContentDragPayload::Encode(paths);
            if (payload) {
                ImGui::SetDragDropPayload("NEXUS_CONTENT_ITEMS", payload->data(), payload->size());
            }
            ImGui::Text("%zu folders", paths.size());
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem("FolderCreateActions")) {
            DrawCreateMenu(context, path);
            if (UI::IconMenuItem("favorite", context.text.Text("cb.toggleFavorite").c_str())) {
                state_.ToggleFavorite(path);
                Persist();
            }
            ImGui::EndPopup();
        }
        if (open) {
            if (depth < 16) {
                for (const auto &entry : *catalog.Snapshot(path)) {
                    if (entry.directory &&
                        (state_.folderSearch.empty() || entry.name.find(state_.folderSearch) != std::string::npos)) {
                        tree(root, entry.path, depth + 1);
                    }
                }
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        ImGui::PopID();
    };
    for (size_t i = 0; i < roots_.size(); ++i) {
        const auto& root = roots_[i];
        const bool projectContent = root.id == "Content" || root.id == "Levels";
        if ((root.id == "Developer" && !showDeveloper_) || (root.engine && !showEngine_) || (root.id == "Editor" && !showEditor_) ||
            (projectContent && !showProject_) || (root.plugin && !showPlugins_)) {
            continue;
        }
        tree(i, roots_[i].catalog->Root(), 0);
    }
    DrawLibrary(context);
}
} // namespace NexusEngine
