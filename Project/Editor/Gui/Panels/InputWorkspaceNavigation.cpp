#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/LocalizationService.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Project/ProjectJson.h"
#include <algorithm>
#include <numeric>

namespace NexusEngine {
using namespace InputWorkspace;

const std::filesystem::path& InputConfigurationPanel::AssetPath(const std::string& reference) {
    const auto [entry, inserted] = pathsByReference_.try_emplace(reference);
    if (inserted && !reference.empty()) {
        if (const auto path = ResolveAssetReference(assets_, reference)) {
            const auto& candidates = path->extension() == ".inputaction" ? actions_ : contexts_;
            const auto listed = std::ranges::find_if(candidates, [&](const auto& candidate) {
                return SameFilePath(candidate, *path);
            });
            entry->second = listed == candidates.end() ? *path : *listed;
        }
    }
    return entry->second;
}

const InputActionAsset* InputConfigurationPanel::DescribeAction(const std::string& reference) {
    const auto& path = AssetPath(reference);
    if (path.empty()) {
        return nullptr;
    }
    if (actionMode_ && SameFilePath(path, edited_)) {
        return &action_;
    }
    const auto item = actionCatalog_.find(path);
    return item == actionCatalog_.end() ? nullptr : &item->second;
}

bool InputConfigurationPanel::MatchesBinding(const InputAssetMapping& mapping) {
    if (search_.empty() || Matches(search_, mapping.action) || Matches(search_, KeyName(mapping.binding))) {
        return true;
    }
    const auto* action = DescribeAction(mapping.action);
    return action && (Matches(search_, action->name) || Matches(search_, action->displayName) ||
        Matches(search_, TypeName(action->type)) || Matches(search_, TriggerName(action->trigger.kind)));
}

std::optional<size_t> InputConfigurationPanel::Registration(const std::filesystem::path& path) {
    for (size_t index = 0; index < references_.size(); ++index) {
        if (SameFilePath(AssetPath(references_[index].asset), path)) {
            return index;
        }
    }
    return std::nullopt;
}

std::vector<size_t> InputConfigurationPanel::PriorityOrder() const {
    std::vector<size_t> order(references_.size());
    std::iota(order.begin(), order.end(), size_t{0});
    // 同一priorityはRuntimeと同じ設定順。表示順でのsortを設定配列へ書き戻さない。
    std::stable_sort(order.begin(), order.end(), [&](size_t lhs, size_t rhs) {
        return references_[lhs].priority > references_[rhs].priority;
    });
    return order;
}

void InputConfigurationPanel::MovePriority(size_t index, size_t neighbor) {
    auto order = PriorityOrder();
    std::iter_swap(std::ranges::find(order, index), std::ranges::find(order, neighbor));
    std::swap(references_[index].priority, references_[neighbor].priority);
    // 優先度を交換した結果、別のContextと同値になっても画面の前後関係を保つ。
    std::vector<InputContextReference> reordered;
    reordered.reserve(order.size());
    for (const auto position : order) {
        reordered.push_back(std::move(references_[position]));
    }
    references_ = std::move(reordered);
}

void InputConfigurationPanel::OpenFromUi(const std::filesystem::path& path) {
    if (edited_ != path) {
        const auto result = RequestOpen(path);
        error_ = result ? "" : result.error().GetMessageText();
    }
}

void InputConfigurationPanel::OpenProject() {
    if (edited_.empty()) {
        return;
    }
    if (HasUnsavedChanges()) {
        error_ = "Save or discard Input edits before opening another Asset.";
        return;
    }
    edited_.clear();
    undo_.clear();
    redo_.clear();
    editStart_.reset();
    expandedBinding_.reset();
    previewAction_.clear();
    error_.clear();
}

void InputConfigurationPanel::DrawAssetCreation(const EditorContext& context, bool action) {
    const auto& text = context.text;
    const char* extension = action ? ".inputaction" : ".inputcontext";
    const auto popup = text.Label(action ? "input.createAction" : "input.createContext", extension);
    ImGui::PushID(extension);
    ImGui::BeginDisabled(context.session.IsPlaying() || !context.browser || HasUnsavedChanges());
    if (ImGui::SmallButton(text.Label("input.workspace.add", "Create").c_str())) {
        newAssetName_.clear();
        ImGui::OpenPopup(popup.c_str());
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopupModal(popup.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(text.Text("input.workspace.assetName").c_str());
        EditText("##NewInputAsset", newAssetName_, 80, action ? "IA_PlayerMove" : "IM_Player");
        auto folder = assets_ / "Input";
        std::error_code error;
        if (!std::filesystem::is_directory(folder, error)) {
            folder = assets_;
        }
        ImGui::TextDisabled("%s/", ProjectJson::Utf8(folder.filename()).c_str());

        // IDの発行とAsset一覧更新はContent Browserと同じ生成callbackに任せる。
        // パスへ変換する前に入力を単一のファイル名に限定する。
        const bool valid = !newAssetName_.empty() && newAssetName_.back() != ' ' && newAssetName_.back() != '.' &&
            newAssetName_.find_first_of("\\/:*?\"<>|") == std::string::npos &&
            std::ranges::none_of(newAssetName_, [](unsigned char ch) {
                return ch < 32;
            });
        ImGui::BeginDisabled(!valid || context.session.IsPlaying() || !context.browser || HasUnsavedChanges());
        if (ImGui::Button(text.Text("input.workspace.add").c_str())) {
            const auto path = folder / ProjectJson::Path(newAssetName_ + extension);
            const auto group = context.browser->assetCreators.find("input.category");
            if (group != context.browser->assetCreators.end()) {
                const auto creator = std::ranges::find(group->second, extension, &ContentAssetCreator::extension);
                if (creator != group->second.end() && creator->enabled(folder)) {
                    if (std::filesystem::exists(path, error) || error) {
                        error_ = text.Text("input.workspace.existingFile");
                    } else if (const auto result = creator->execute(path); !result) {
                        error_ = result.error().GetMessageText();
                    } else {
                        error_.clear();
                        search_.clear();
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(text.Text("input.captureCancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        if (!error_.empty()) {
            ImGui::TextWrapped("%s", error_.c_str());
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void InputConfigurationPanel::DrawNavigation(const EditorContext& context) {
    const auto& text = context.text;
    ImGui::SeparatorText(text.Text("input.workspace.project").c_str());
    if (ImGui::Selectable("Input.settings", edited_.empty())) {
        OpenProject();
    }
    ImGui::SeparatorText(text.Text("input.workspace.context").c_str());
    DrawAssetCreation(context, false);

    const auto order = PriorityOrder();
    std::optional<std::pair<size_t, size_t>> move;
    const auto drawContext = [&](const std::filesystem::path& path, std::optional<size_t> index) {
        const auto found = contextCatalog_.find(path);
        const auto* value = path == edited_ && !actionMode_ ? &context_ :
            found == contextCatalog_.end() ? nullptr : &found->second;
        const auto label = ProjectJson::Utf8(path.stem());
        if (!Matches(search_, label) && (!value || (!Matches(search_, value->name) &&
            !std::ranges::any_of(value->mappings, [&](const auto& mapping) {
                return MatchesBinding(mapping);
            })))) {
            return;
        }
        ImGui::PushID(ProjectJson::Utf8(path).c_str());
        const bool selected = !edited_.empty() && SameFilePath(edited_, path);
        const auto color = index && references_[*index].active ? ImVec4(.4f, .83f, .56f, 1.f) :
            ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        const auto caption = index ? std::to_string(references_[*index].priority) : "—";
        const float badgeWidth = std::max(ImGui::GetFontSize() * 4.f,
            ImGui::CalcTextSize(caption.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.f + ImGui::GetStyle().ItemSpacing.x);
        ImGui::TextColored(color, "•");
        ImGui::SameLine();
        const float width = std::max(ImGui::GetFontSize() * 2.f, ImGui::GetContentRegionAvail().x - badgeWidth);
        ImGui::PushClipRect(ImGui::GetCursorScreenPos(), {ImGui::GetCursorScreenPos().x + width,
            ImGui::GetCursorScreenPos().y + ImGui::GetTextLineHeightWithSpacing()}, true);
        if (ImGui::Selectable((label + "###ContextAsset").c_str(), selected, 0, {width, 0})) {
            detailOpen_ = path;
        }
        ImGui::PopClipRect();
        ImGui::SetItemTooltip("%s", ProjectJson::Utf8(path.lexically_relative(assets_)).c_str());
        ImGui::SameLine();
        Keycap(caption);
        if (selected && index) {
            const auto pos = std::ranges::find(order, *index);
            if (pos != order.end()) {
                ImGui::BeginDisabled(context.session.IsPlaying());
                ImGui::BeginDisabled(pos == order.begin());
                if (ImGui::SmallButton("↑##PriorityUp")) {
                    move = {*index, *(pos - 1)};
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(pos + 1 == order.end());
                if (ImGui::SmallButton("↓##PriorityDown")) {
                    move = {*index, *(pos + 1)};
                }
                ImGui::EndDisabled();
                ImGui::EndDisabled();
            }
        }
        ImGui::PopID();
    };
    for (const auto index : order) {
        const auto path = AssetPath(references_[index].asset);
        if (!path.empty()) {
            drawContext(path, index);
        }
    }
    for (const auto& path : contexts_) {
        if (!Registration(path)) {
            drawContext(path, std::nullopt);
        }
    }

    // 一覧のインデックスは描画中固定し、ボタン操作を次の配列に反映する。
    if (move) {
        MovePriority(move->first, move->second);
    }
    ImGui::SeparatorText(text.Text("input.workspace.action").c_str());
    DrawAssetCreation(context, true);
    for (const auto& path : actions_) {
        const auto label = ProjectJson::Utf8(path.stem());
        const auto found = actionCatalog_.find(path);
        const auto* value = actionMode_ && path == edited_ ? &action_ :
            found == actionCatalog_.end() ? nullptr : &found->second;
        if (!Matches(search_, label) && (!value || (!Matches(search_, value->name) &&
            !Matches(search_, value->displayName) && !Matches(search_, TypeName(value->type))))) {
            continue;
        }
        ImGui::PushID(ProjectJson::Utf8(path).c_str());
        const auto* type = value ? TypeName(value->type) : "!";
        const float width = std::max(ImGui::GetFontSize() * 2.f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 4.f);
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::PushClipRect(at, {at.x + width, at.y + ImGui::GetTextLineHeightWithSpacing()}, true);
        if (ImGui::Selectable((label + "###ActionAsset").c_str(), path == edited_, 0, {width, 0})) {
            detailOpen_ = path;
        }
        ImGui::PopClipRect();
        ImGui::SetItemTooltip("%s", ProjectJson::Utf8(path.lexically_relative(assets_)).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", type);
        ImGui::PopID();
    }
}

void InputConfigurationPanel::DrawProject(const EditorContext& context) {
    const auto& text = context.text;
    ImGui::SeparatorText("Input.settings");
    CopyDetails(text, ProjectJson::Utf8(file_), {});
    ImGui::TextWrapped("%s", text.Text("input.workspace.priorityHelp").c_str());
    for (const auto index : PriorityOrder()) {
        const auto path = AssetPath(references_[index].asset);
        const auto title = path.empty() ? text.Text("input.workspace.missingContext") : ProjectJson::Utf8(path.stem());
        auto& value = references_[index];
        ImGui::PushID(static_cast<int>(index));
        BeginCard("ProjectContext", title);
        if (!path.empty() && ImGui::SmallButton(text.Label("input.workspace.open", "OpenContext").c_str())) {
            detailOpen_ = path;
        }
        Toggle(text.Text("input.label.Active_at_Start"), value.active);
        FieldLabel(text.Text("input.label.Priority"));
        ImGui::InputInt("##Priority", &value.priority);
        const bool remove = ImGui::SmallButton(text.Label("input.label.Remove_Context", "RemoveContext").c_str());
        EndCard();
        ImGui::PopID();
        if (remove) {
            references_.erase(references_.begin() + static_cast<ptrdiff_t>(index));
            break;
        }
    }
    ImGui::BeginDisabled(references_.size() >= 32);
    if (ImGui::BeginCombo(text.Label("input.label.Add_Mapping_Context", "AddContext").c_str(), text.Text("input.workspace.selectAsset").c_str())) {
        for (const auto& path : contexts_) {
            if (Registration(path)) {
                continue;
            }
            const auto label = ProjectJson::Utf8(path.lexically_relative(assets_));
            if (ImGui::Selectable(label.c_str())) {
                const auto reference = EnsureAssetIdentity(assets_, path);
                if (reference) {
                    references_.push_back({*reference, 0, true});
                } else {
                    error_ = reference.error().GetMessageText();
                }
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}
}
