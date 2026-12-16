#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Project/ProjectJson.h"
#include <algorithm>

namespace NexusEngine {
using namespace InputWorkspace;
namespace {
constexpr std::array WasdBindings{
    InputBinding{InputBindingSource::Key, 'W', 0, {0, 1, 0}},
    InputBinding{InputBindingSource::Key, 'A', 0, {-1, 0, 0}},
    InputBinding{InputBindingSource::Key, 'S', 0, {0, -1, 0}},
    InputBinding{InputBindingSource::Key, 'D', 0, {1, 0, 0}}
};

void DrawWasd(const InputFrame* input) {
    // キーキャップは既存Bindingから検出したプリセットの図。配列順には依存しない。
    constexpr std::array codes{'W', 'A', 'S', 'D'};
    const float start = ImGui::GetCursorPosX();
    ImGui::SetCursorPosX(start + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
    for (const char key : codes) {
        Keycap(std::string(1, key), input && input->focused && input->down[static_cast<size_t>(key)] != 0);
        if (key == 'A' || key == 'S') {
            ImGui::SameLine();
        }
    }
}
}

void InputConfigurationPanel::DrawContext(const EditorContext& context) {
    const auto& text = context.text;
    BeginCard("ContextSettings", text.Text("input.workspace.context"));
    FieldLabel(text.Text("input.label.Context_ID"));
    EditText("##ContextId", context_.name, 64);
    if (const auto index = Registration(edited_)) {
        auto& entry = references_[*index];
        FieldLabel(text.Text("input.label.Priority"));
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 8.f));
        ImGui::InputInt("##ContextPriority", &entry.priority);
        if (ImGui::GetContentRegionAvail().x >= ImGui::GetFontSize() * 25.f) {
            ImGui::SameLine();
        }
        Toggle(text.Text("input.label.Active_at_Start"), entry.active);
        ImGui::TextWrapped("%s", text.Text("input.workspace.priorityHelp").c_str());
    } else {
        ImGui::TextWrapped("%s", text.Text("input.workspace.unregistered").c_str());
        ImGui::BeginDisabled(references_.size() >= 32);
        if (ImGui::SmallButton(text.Label("input.workspace.register", "RegisterContext").c_str())) {
            const auto reference = EnsureAssetIdentity(assets_, edited_);
            if (reference) {
                references_.push_back({*reference, 0, true});
            } else {
                error_ = reference.error().GetMessageText();
            }
        }
        ImGui::EndDisabled();
    }
    EndCard();

    ImGui::BeginDisabled(context_.mappings.size() >= 256);
    if (ImGui::Button(text.Label("input.label.Add_Mapping", "Add Mapping").c_str())) {
        search_.clear();
        expandedBinding_ = context_.mappings.size();
        context_.mappings.emplace_back();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(context_.mappings.size() > 252);
    if (ImGui::SmallButton(text.Label("input.workspace.addWasd", "Add WASD").c_str())) {
        ImGui::OpenPopup("##SelectWasdAction");
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##SelectWasdAction")) {
        bool hasAxis2D = false;
        for (const auto& path : actions_) {
            const auto item = actionCatalog_.find(path);
            if (item == actionCatalog_.end() || item->second.type != InputActionType::Axis2D) {
                continue;
            }
            hasAxis2D = true;
            if (ImGui::Selectable(ProjectJson::Utf8(path.lexically_relative(assets_)).c_str())) {
                const auto reference = EnsureAssetIdentity(assets_, path);
                if (reference) {
                    AddWasd(*reference);
                    search_.clear();
                } else {
                    error_ = reference.error().GetMessageText();
                }
            }
        }
        if (!hasAxis2D) {
            ImGui::TextDisabled("%s", text.Text("input.workspace.requiresAxis2D").c_str());
        }
        ImGui::EndPopup();
    }

    // 表示用のグループは参照先ファイルで作る。保存とドラッグには元のBindingインデックスを使う。
    std::vector<std::string> order;
    std::unordered_map<std::string, std::vector<size_t>> groups;
    for (size_t index = 0; index < context_.mappings.size(); ++index) {
        const auto& reference = context_.mappings[index].action;
        const auto& path = AssetPath(reference);
        const auto key = path.empty() ? reference : ProjectJson::Utf8(path);
        const auto [group, inserted] = groups.try_emplace(key);
        if (inserted) {
            order.push_back(key);
        }
        group->second.push_back(index);
    }
    const auto* level = context.session.GetPlayLevel();
    const auto* physical = level ? &level->Input() : context.editorInput;
    const bool wholeContext = Matches(search_, context_.name) || Matches(search_, ProjectJson::Utf8(edited_.stem()));
    for (const auto& key : order) {
        const auto& indices = groups.at(key);
        if (!wholeContext && !std::ranges::any_of(indices, [&](size_t i) {
            return MatchesBinding(context_.mappings[i]);
        })) {
            continue;
        }
        const auto reference = context_.mappings[indices.front()].action;
        const auto* action = DescribeAction(reference);
        const auto name = action ? (action->displayName.empty() ? action->name : action->displayName) :
            text.Text(reference.empty() ? "input.unassigned" : "input.missing");
        const bool wasd = action && action->type == InputActionType::Axis2D && std::ranges::all_of(WasdBindings, [&](const auto& direction) {
            return std::ranges::any_of(indices, [&](size_t i) {
                return context_.mappings[i].binding == direction;
            });
        });
        ImGui::PushID(key.c_str());
        BeginCard("BindingGroup", name + (wasd ? "  ·  WASD" : ""));
        const bool sideBySide = wasd && ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 23.f &&
            ImGui::BeginTable("WasdBindings", 2, ImGuiTableFlags_SizingStretchProp);
        if (sideBySide) {
            ImGui::TableSetupColumn("WASD", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeightWithSpacing() * 3.f);
            ImGui::TableSetupColumn("Bindings", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableNextColumn();
        }
        if (wasd) {
            DrawWasd(physical);
        }
        if (sideBySide) {
            ImGui::TableNextColumn();
        }
        bool structureChanged = false;
        for (const size_t index : indices) {
            if ((wholeContext || MatchesBinding(context_.mappings[index])) && DrawMapping(index, name.c_str(), context)) {
                structureChanged = true;
                break;
            }
        }
        if (!structureChanged && !reference.empty() && context_.mappings.size() < 256 &&
            ImGui::SmallButton(text.Label("input.addBinding", "Add Action Binding").c_str())) {
            InputAssetMapping binding;
            binding.action = reference;
            const size_t position = indices.back() + 1;
            context_.mappings.insert(context_.mappings.begin() + static_cast<ptrdiff_t>(position), std::move(binding));
            expandedBinding_ = position;
            structureChanged = true;
        }
        if (sideBySide) {
            ImGui::EndTable();
        }
        EndCard();
        ImGui::PopID();
        if (structureChanged) {
            break;
        }
    }
}

void InputConfigurationPanel::AddWasd(std::string reference) {
    const auto* action = DescribeAction(reference);
    if (!action || action->type != InputActionType::Axis2D) {
        return;
    }
    const auto& path = AssetPath(reference);
    for (const auto& binding : WasdBindings) {
        // UUIDと旧相対参照が同じActionを指す場合も、既存の方向Bindingを重複追加しない。
        const bool exists = std::ranges::any_of(context_.mappings, [&](const auto& mapping) {
            return mapping.binding == binding && mapping.modifiers.empty() && SameFilePath(path, AssetPath(mapping.action));
        });
        if (!exists) {
            context_.mappings.push_back({reference, binding, {}});
        }
    }
    error_.clear();
}
}
