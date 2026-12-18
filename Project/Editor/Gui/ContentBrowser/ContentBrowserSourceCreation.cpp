#include "ContentBrowserPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include <cstdio>
#include "Foundation/Utility/String/ConvertString.h"
#include "Platform/FileSystem/AtomicFile.h"

namespace NexusEngine {
namespace {
struct SourceTemplate {
    const char *kind;
    const char *icon;
    const char *label;
    const char *description;
    const char *defaultName;
};

constexpr SourceTemplate sourceTemplates[]{
    {"Behaviour", "source", "source.create.behaviour", "source.create.behaviourDesc", "NewBehaviour"},
    {"Class", "code_editor", "source.create.class", "source.create.classDesc", "NewClass"},
    {"Header", "source_header", "source.create.header", "source.create.headerDesc", "NewHeader"},
    {"Source", "source_cpp", "source.create.implementation", "source.create.implementationDesc", "NewSource"},
};

bool DrawSourceTemplate(const EditorContext &context, const SourceTemplate &entry, float width, bool selected,
                        bool &activate) {
    const float font = ImGui::GetFontSize();
    const float height = font * 3.2f;
    const auto start = ImGui::GetCursorScreenPos();
    auto *draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(start, {start.x + width, start.y + height}, ImGui::GetColorU32(ImGuiCol_FrameBg), 5);
    // カード全体をキーボードとマウスで選択できるようにし、選択後もモーダルを開いておく。
    ImGui::PushID(entry.kind);
    const bool clicked = ImGui::Selectable("##SourceTemplate", selected,
                                           ImGuiSelectableFlags_NoAutoClosePopups | ImGuiSelectableFlags_AllowDoubleClick,
                                           {width, height});
    activate = (clicked && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) ||
               (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    ImGui::PopID();

    const float side = font * 1.75f;
    const float inset = font * 0.65f;
    UI::DrawEditorIcon(entry.icon, {start.x + inset, start.y + (height - side) * 0.5f}, side, selected);
    const float textX = start.x + inset * 2 + side;
    const auto name = context.text.Text(entry.label);
    const auto description = context.text.Text(entry.description);
    draw->PushClipRect({textX, start.y}, {start.x + width - inset, start.y + height}, true);
    draw->AddText({textX, start.y + font * 0.45f}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
    draw->AddText({textX, start.y + font * 1.7f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), description.c_str());
    draw->PopClipRect();
    return clicked;
}
} // namespace

void ContentBrowserPanel::RequestSourceClone(const std::filesystem::path &file) {
    const bool cpp = file.extension() != ".cs";
    RequestSource(cpp, file.parent_path());
    sourceClone_ = file;
    auto declaration = file;
    if (cpp && file.extension() == ".cpp") {
        auto header = file;
        header.replace_extension(".h");
        std::error_code error;
        if (std::filesystem::is_regular_file(header, error)) {
            declaration = header;
        }
    }
    const auto metadata = ContentMetadataProvider::Read(declaration, sources_->Root(), false);
    sourceCloneClass_ =
        metadata && !metadata->className.empty() ? metadata->className : AssetCatalog::Utf8(file.stem());
    const auto text = ContentMetadataProvider::Text(declaration);
    const bool behaviour = text && (text->find("ScriptType") != std::string::npos ||
                                    text->find("EntityBehaviourContext") != std::string::npos);
    sourceKind_ = behaviour ? 0 : 1;
    std::error_code error;
    if (cpp && !behaviour) {
        auto pair = file;
        pair.replace_extension(file.extension() == ".h" ? ".cpp" : ".h");
        if (!std::filesystem::is_regular_file(pair, error)) {
            sourceKind_ = file.extension() == ".h" ? 2 : 3;
        }
    }
    std::snprintf(sourceName_.data(), sourceName_.size(), "%s_Copy", sourceCloneClass_.c_str());
}

void ContentBrowserPanel::RequestSource(bool cpp, const std::filesystem::path &hint) {
    pendingSourceModule_.reset();
    sourceClone_.clear();
    sourceCloneClass_.clear();
    sourceCpp_ = cpp;
    sourceRequested_ = true;
    sourceModule_ = 0;
    sourceModules_.clear();
    sourceName_.fill(0);
    sourceError_.clear();
    sourceNamespace_.fill(0);
    sourceBase_.fill(0);
    sourceBaseHeader_.fill(0);
    sourceDirectory_.fill(0);
    sourceKind_ = 0;
    const auto modules = creation_->Modules(cpp);
    if (!modules) {
        sourceError_ = modules.error().GetMessageText();
        return;
    }
    sourceModules_ = *modules;
    // Source内の右クリックでは、そのfolderを所有するModuleを初期選択する。
    for (size_t index = 0; index < sourceModules_.size(); ++index) {
        auto cursor = hint.lexically_normal();
        while (!cursor.empty()) {
            if (cursor == sourceModules_[index].directory.lexically_normal()) {
                sourceModule_ = static_cast<int>(index);
                const auto relative = hint.lexically_relative(sourceModules_[index].directory);
                if (relative != ".") {
                    std::snprintf(sourceDirectory_.data(), sourceDirectory_.size(), "%s",
                                  AssetCatalog::Utf8(relative).c_str());
                }
                return;
            }
            const auto parent = cursor.parent_path();
            if (parent == cursor) {
                break;
            }
            cursor = parent;
        }
    }
}
void ContentBrowserPanel::DrawCreateMenu(const EditorContext &context, const std::filesystem::path &directory) {
    const bool available = creation_ && creation_->Available();
    const auto root = services_->RootFor(directory);
    const bool enabled = available && creation_->CanCreate() && !context.session.IsPlaying() &&
                         (!root || !services_->roots[*root].readOnly);
    const bool assetEnabled = root && !services_->roots[*root].readOnly && !services_->roots[*root].source &&
        !context.session.IsPlaying();
    if (ImGui::BeginMenu(context.text.Text("browser.create").c_str(), enabled || assetEnabled)) {
        ImGui::BeginDisabled(!enabled);
        if (UI::IconMenuItem("source_csharp", context.text.Text("source.create.csharp").c_str())) {
            RequestSource(false, directory);
        }
        if (UI::IconMenuItem("source_cpp", context.text.Text("source.create.cpp").c_str())) {
            RequestSource(true, directory);
        }
        ImGui::EndDisabled();
        for(const auto& [category, creators] : services_->assetCreators) {
            if(!ImGui::BeginMenu(context.text.Text(category).c_str(), assetEnabled)) {
                continue;
            }
            for(const auto& creator : creators) {
                if(UI::IconMenuItem(creator.icon, context.text.Text(creator.labelKey).c_str(), false,
                    !creator.enabled || creator.enabled(directory))) {
                    creationFolder_ = directory;
                    pendingCreator_ = creator;
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (!available) {
        ImGui::TextDisabled("%s", context.text.Text("source.create.projectRequired").c_str());
    } else if (root && services_->roots[*root].readOnly) {
        ImGui::TextDisabled("%s", context.text.Text("source.create.readOnly").c_str());
    }
}
void ContentBrowserPanel::DrawSourceCreation(const EditorContext &context) {
    if (pendingCreator_) {
        const auto title = context.text.Label(pendingCreator_->labelKey, "CreateNamedAsset");
        if (!ImGui::IsPopupOpen(title.c_str())) {
            assetName_.fill(0);
            creationError_.clear();
            ImGui::OpenPopup(title.c_str());
        }
        if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (pendingCreator_->labelKey == "prefab.create") {
                const auto relative = creationFolder_.lexically_relative(assets_.Root());
                const auto display = relative == "." ? assets_.Root().filename() : assets_.Root().filename() / relative;
                ImGui::TextWrapped("%s: %s", context.text.Text("prefab.destination").c_str(), AssetCatalog::Utf8(display).c_str());
            }
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.f);
            const bool enter = ImGui::InputText("##AssetName", assetName_.data(), assetName_.size(),
                                                ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            ImGui::TextUnformatted(pendingCreator_->extension.c_str());
            const std::string name(assetName_.data());
            const bool valid = !name.empty() && name.back() != ' ' && name.back() != '.' &&
                !name.starts_with(".nexus") && name.find_first_of("/\\:*?\"<>|") == std::string::npos &&
                !context.session.IsPlaying();
            ImGui::BeginDisabled(!valid);
            const bool apply = ImGui::Button(context.text.Text("cb.apply").c_str());
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(context.text.Text("cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                pendingCreator_.reset();
                ImGui::CloseCurrentPopup();
            } else if (valid && (enter || apply)) {
                // 入力中に作成先が変わった場合にも、既存ファイルの上書きを防ぐ。
                const auto file = creationFolder_ / ConvertString(name + pendingCreator_->extension);
                const auto checked = ResolveFileWithinRoot(assets_.Root(), AssetCatalog::Utf8(file.lexically_relative(assets_.Root())));
                std::error_code error;
                if (!checked || std::filesystem::exists(file, error) || error ||
                    (pendingCreator_->enabled && !pendingCreator_->enabled(creationFolder_))) {
                    creationError_ = "Invalid destination or file already exists.";
                } else {
                    const auto result = pendingCreator_->execute(file);
                    if (result) {
                        assets_.Refresh();
                        services_->revealAsset = file;
                        pendingCreator_.reset();
                        ImGui::CloseCurrentPopup();
                    } else {
                        creationError_ = result.error().GetMessageText();
                    }
                }
            }
            if (!creationError_.empty()) {
                ImGui::TextUnformatted(creationError_.c_str());
            }
            ImGui::EndPopup();
        }
    }
    if (creation_ && sourceRevision_ != creation_->Revision()) {
        sourceRevision_ = creation_->Revision();
        sourceError_ = creation_->ErrorText();
        if (waitingForCreation_ && !creation_->CreatedFile().empty()) {
            // workerはImGui/catalogを操作しない。成功したframe境界で一覧を更新する。
            if (sources_) {
                sources_->Refresh();
                sources_->Navigate(creation_->CreatedFile().parent_path());
                const auto root = services_->RootFor(creation_->CreatedFile());
                if (root && Navigate(*root, sources_->Current())) {
                    state_.selection = {creation_->CreatedFile()};
                }
            }
            if (sourceOpen_ && open_) {
                Open(creation_->CreatedFile());
            }
        }
        waitingForCreation_ = false;
    }

    const auto title = context.text.Label("source.create.title", "CreateSource");
    if (sourceRequested_) {
        sourceRequested_ = false;
        ImGui::OpenPopup(title.c_str());
    }
    if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(context.text.Text(sourceCpp_ ? "source.create.cpp" : "source.create.csharp").c_str());
        if (sourceModules_.empty()) {
            ImGui::TextWrapped("%s", context.text.Text("source.create.noModule").c_str());
            if (ImGui::Button(context.text.Text("source.create.modules").c_str()) &&
                context.commands.Execute("project.development")) {
                ImGui::CloseCurrentPopup();
            }
        } else {
            const float width = ImGui::GetFontSize() * 33.0f;
            const int templateCount = sourceCpp_ ? 4 : 2;
            ImGui::TextUnformatted(context.text.Text("source.create.choose").c_str());
            bool activate = false;
            ImGui::BeginDisabled(context.session.IsPlaying() || !creation_->CanCreate());
            for (int index = 0; index < templateCount; ++index) {
                bool activateCard = false;
                if (DrawSourceTemplate(context, sourceTemplates[index], width, sourceKind_ == index, activateCard) ||
                    activateCard) {
                    sourceKind_ = index;
                }
                activate = activate || activateCard;
            }
            ImGui::EndDisabled();

            // 毎回閉じた状態で開き、既定のモジュールと保存先でそのまま作成できるようにする。
            if (ImGui::IsWindowAppearing()) {
                ImGui::SetNextItemOpen(false);
            }
            if (ImGui::CollapsingHeader(context.text.Label("source.create.advanced", "SourceAdvanced").c_str())) {
                ImGui::PushItemWidth(width * 0.5f);
                if (ImGui::BeginCombo(context.text.Text("source.create.module").c_str(),
                                      sourceModules_[static_cast<size_t>(sourceModule_)].id.c_str())) {
                    for (size_t index = 0; index < sourceModules_.size(); ++index) {
                        if (ImGui::Selectable(sourceModules_[index].id.c_str(),
                                              sourceModule_ == static_cast<int>(index))) {
                            sourceModule_ = static_cast<int>(index);
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::InputText(context.text.Text("cb.sourceDirectory").c_str(), sourceDirectory_.data(),
                                 sourceDirectory_.size());
                ImGui::InputText(context.text.Label("source.create.namespace", "SourceNamespace").c_str(),
                                 sourceNamespace_.data(), sourceNamespace_.size());
                if (sourceKind_ != 3) {
                    ImGui::InputText(context.text.Text("cb.baseClass").c_str(), sourceBase_.data(), sourceBase_.size());
                }
                if (sourceCpp_ && sourceKind_ != 3) {
                    ImGui::InputText(context.text.Text("cb.baseHeader").c_str(), sourceBaseHeader_.data(),
                                     sourceBaseHeader_.size());
                }
                ImGui::Checkbox(context.text.Text("source.create.open").c_str(), &sourceOpen_);
                ImGui::PopItemWidth();
            }

            const auto &selected = sourceModules_[static_cast<size_t>(sourceModule_)];
            const auto directory =
                selected.directory / std::filesystem::path(reinterpret_cast<const char8_t *>(sourceDirectory_.data()));
            const std::string name = sourceClone_.empty()
                                         ? (sourceCpp_ || sourceKind_ != 0 ? sourceTemplates[sourceKind_].defaultName : "NewScript")
                                         : sourceName_.data();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
            if (selected.createModule) {
                ImGui::TextWrapped("%s", context.text.Text("source.create.autoModule").c_str());
            }
            ImGui::TextWrapped("%s: %s", context.text.Text("source.create.destination").c_str(),
                               AssetCatalog::Utf8(directory.lexically_normal()).c_str());
            if (sourceCpp_ && sourceKind_ != 3) {
                ImGui::BulletText("%s.h", name.c_str());
            }
            if (!sourceCpp_ || sourceKind_ != 2) {
                ImGui::BulletText("%s%s", name.c_str(), sourceCpp_ ? ".cpp" : ".cs");
            }
            if (sourceKind_ == 0) {
                ImGui::TextWrapped("%s", context.text.Text(sourceCpp_ ? "source.create.helpCpp" : "source.create.help").c_str());
            }
            ImGui::PopTextWrapPos();
            if (activate && !context.session.IsPlaying() && creation_->CanCreate()) {
                // 一覧で名前を確定してから生成し、型名・C++ペア・登録情報を同じ名前で公開する。
                pendingSourceModule_ = selected;
                pendingSourceOptions_ = {
                    sourceTemplates[sourceKind_].kind, sourceNamespace_.data(),
                    sourceKind_ != 3 ? sourceBase_.data() : "",
                    sourceCpp_ && sourceKind_ != 3 ? sourceBaseHeader_.data() : "",
                    sourceDirectory_.data(),
                    sourceClone_.empty() ? std::string{} : AssetCatalog::Utf8(sourceClone_.lexically_relative(selected.directory)),
                    sourceCloneClass_};
                std::snprintf(sourceName_.data(), sourceName_.size(), "%s", name.c_str());
                focusSourceName_ = true;
                if (const auto root = services_->RootFor(selected.directory)) {
                    if (!Navigate(*root, directory)) {
                        Navigate(*root, selected.directory);
                    }
                }
                ImGui::CloseCurrentPopup();
            }
        }
        if (ImGui::Button(context.text.Text("cancel").c_str())) {
            ImGui::CloseCurrentPopup();
        }
        if (!sourceError_.empty()) {
            ImGui::TextWrapped("%s", sourceError_.c_str());
        }
        ImGui::EndPopup();
    }
    // 非同期生成失敗も、modalを閉じた後にBrowser内へ残して通知する。
    if (!sourceError_.empty()) {
        ImGui::TextWrapped("%s", sourceError_.c_str());
    }
}

void ContentBrowserPanel::DrawPendingSource(const EditorContext &context) {
    if (!pendingSourceModule_) {
        return;
    }
    const auto &module = *pendingSourceModule_;
    const auto &kind = pendingSourceOptions_.kind;
    const char *extensions = !module.cpp ? ".cs" : kind == "Header" ? ".h" : kind == "Source" ? ".cpp" : ".h + .cpp";
    const bool cancel = ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    const bool enabled = !context.session.IsPlaying() && creation_->CanCreate();
    ImGui::BeginDisabled(!enabled);
    if (focusSourceName_ && enabled) {
        ImGui::SetWindowFocus();
        ImGui::SetScrollY(0);
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.55f);
    const bool accept = ImGui::InputText("##PendingSourceName", sourceName_.data(), sourceName_.size(),
                                        ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue);
    // ポップアップを閉じた直後はフォーカスの復元と重なるため、入力が有効になるまで要求する。
    if (ImGui::IsItemActive()) {
        focusSourceName_ = false;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", context.text.Text("source.create.renameHint").c_str());
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", extensions);
    ImGui::SameLine();
    const bool cancelClicked = ImGui::SmallButton(context.text.Text("cancel").c_str());
    if (cancel || cancelClicked) {
        pendingSourceModule_.reset();
        sourceError_.clear();
    } else if (accept && enabled) {
        auto result = creation_->Create(module, sourceName_.data(), pendingSourceOptions_);
        if (result) {
            pendingSourceModule_.reset();
            waitingForCreation_ = true;
            sourceError_.clear();
        } else {
            sourceError_ = result.error().GetMessageText();
            focusSourceName_ = true;
        }
    }
}

void ContentBrowserPanel::DrawSourceBuild(const EditorContext &context) {
    if (!creation_ || !creation_->Available() || !roots_[rootIndex_].source || roots_[rootIndex_].readOnly) {
        return;
    }
    ImGui::BeginDisabled(!context.commands.CanExecute("project.build"));
    if (ImGui::Button(context.text.Text("source.build.action").c_str())) {
        context.commands.Execute("project.build");
    }
    ImGui::EndDisabled();
}

} // namespace NexusEngine
