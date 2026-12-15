#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <algorithm>
#include <cstring>
#include <cmath>

namespace NexusEngine {
using namespace InputWorkspace;
namespace {
const char* Direction(const InputBinding& binding) {
    const float x = binding.scale[0];
    const float y = binding.scale[1];
    if (y > 0.f) {
        return x < 0.f ? "↖" : x > 0.f ? "↗" : "↑";
    }
    if (y < 0.f) {
        return x < 0.f ? "↙" : x > 0.f ? "↘" : "↓";
    }
    return x < 0.f ? "←" : x > 0.f ? "→" : "·";
}

void DrawDirectionPicker(InputBinding& binding, const LocalizationService& text) {
    ImGui::TextUnformatted(text.Text("input.workspace.direction").c_str());
    constexpr std::array arrows{"↖", "↑", "↗", "←", "·", "→", "↙", "↓", "↘"};
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const float x = static_cast<float>(column - 1);
            const float y = static_cast<float>(1 - row);
            if (column != 0) {
                ImGui::SameLine();
            }
            const bool selected = binding.scale[0] == x && binding.scale[1] == y;
            if (selected) {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            }
            const float side = ImGui::GetFrameHeight();
            if (ImGui::Button(arrows[static_cast<size_t>(row * 3 + column)], {side, side})) {
                // PickerはXY平面だけを変更する。Axis3DのZ手入力はそのまま残す。
                binding.scale[0] = x;
                binding.scale[1] = y;
            }
            if (selected) {
                ImGui::PopStyleColor();
            }
        }
    }
}
}
bool InputConfigurationPanel::DrawMapping(size_t index, const char* title, const EditorContext& context) {
    const auto& text = context.text;
    auto& mapping = context_.mappings[index];
    ImGui::PushID(static_cast<int>(index));
    const auto bindingLabel = context.text.Text("input.binding");
    const auto* summaryAction = DescribeAction(mapping.action);
    const bool threeDimensional = summaryAction && summaryAction->type == InputActionType::Axis3D;
    const auto modifiers = mapping.modifiers.empty() ? std::string{} : "  [Modifier ×" + std::to_string(mapping.modifiers.size()) + "]";
    const auto trigger = summaryAction ? std::string("  [") + TriggerName(summaryAction->trigger.kind) + "]" : "";
    const auto& scale = mapping.binding.scale;
    Keycap(KeyName(mapping.binding));
    if (ImGui::IsItemClicked()) {
        expandedBinding_ = index;
    }
    ImGui::SameLine();
    if (expandedBinding_ == index) {
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        expandedBinding_.reset();
    }
    const bool expanded = threeDimensional ?
        ImGui::TreeNodeEx("Mapping", ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth,
            "%s  %s  (%.2g, %.2g, %.2g)%s%s", title, Direction(mapping.binding), scale[0], scale[1], scale[2],
            modifiers.c_str(), trigger.c_str()) :
        ImGui::TreeNodeEx("Mapping", ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth,
            "%s  %s  (%.2g, %.2g)%s%s", title, Direction(mapping.binding), scale[0], scale[1], modifiers.c_str(), trigger.c_str());
    std::optional<size_t> moveFrom;
    if(ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("NEXUS_INPUT_MAPPING", &index, sizeof(index));
        ImGui::Text("%s %zu · %s", bindingLabel.c_str(), index + 1, KeyName(mapping.binding).c_str());
        ImGui::EndDragDropSource();
    }
    if(ImGui::BeginDragDropTarget()) {
        const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_INPUT_MAPPING");
        if(payload && payload->DataSize == sizeof(size_t)) {
            size_t source = 0;
            std::memcpy(&source, payload->Data, sizeof(source));
            if(source != index && source < context_.mappings.size()) {
                moveFrom = source;
            }
        }
        ImGui::EndDragDropTarget();
    }
    if(expanded) {
        // 十分な幅がある時は入力元と寄与を横に並べる。
        const bool twoColumns = ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 27.f &&
            ImGui::BeginTable("MappingFields", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame);
        if (twoColumns) {
            ImGui::TableNextColumn();
        }
        ImGui::TextUnformatted(text.Text("input.label.Input_Action").c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if(ImGui::BeginCombo("##BindingAction", title)) {
            for(const auto& path : actions_) {
                if(ImGui::Selectable(ProjectJson::Utf8(path.lexically_relative(assets_)).c_str())) {
                    const auto ref = EnsureAssetIdentity(assets_, path);
                    if(ref) {
                        mapping.action = *ref;
                    }
                }
            }
            ImGui::EndCombo();
        }
        ImGui::TextUnformatted(text.Text("input.label.Source").c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        int source = static_cast<int>(mapping.binding.source);
        if(ImGui::Combo("##BindingSource", &source, InputOptions(text, {"input.option.Keyboard_Mouse_Button", "input.option.Gamepad_Button", "input.option.Left_Stick_X", "input.option.Left_Stick_Y", "input.option.Right_Stick_X", "input.option.Right_Stick_Y", "input.option.Left_Trigger", "input.option.Right_Trigger", "input.option.Mouse_Delta_X", "input.option.Mouse_Delta_Y", "input.option.Wheel"}).c_str())) {
            mapping.binding.source = static_cast<InputBindingSource>(source);
            mapping.binding.code = source == 1 ? NEXUS_PAD_A : source == 0 ? 32 : 0;
        }
        int code = static_cast<int>(mapping.binding.code);
        int slot = static_cast<int>(mapping.binding.slot);
        if(source == 0) {
            if(ImGui::BeginCombo(InputLabel(text, "input.label.Key", "Key").c_str(), KeyName(mapping.binding).c_str())) {
                for(int key = 32; key <= 90; ++key) {
                    if(key != 32 && !(key >= 48 && key <= 57) && !(key >= 65 && key <= 90)) {
                        continue;
                    }
                    const auto label = key == 32 ? std::string("Space") : std::string(1, static_cast<char>(key));
                    if(ImGui::Selectable(label.c_str(), code == key)) {
                        mapping.binding.code = static_cast<uint32_t>(key);
                    }
                }
                for(const auto& [key, label] : {std::pair{1u, "Mouse Left"}, {2u, "Mouse Right"}, {4u, "Mouse Middle"},
                    {13u, "Enter"}, {16u, "Shift"}, {17u, "Ctrl"}, {18u, "Alt"}, {27u, "Escape"},
                    {37u, "Arrow Left"}, {38u, "Arrow Up"}, {39u, "Arrow Right"}, {40u, "Arrow Down"}}) {
                    if(ImGui::Selectable(label, mapping.binding.code == key)) {
                        mapping.binding.code = key;
                    }
                }
                ImGui::EndCombo();
            }
            if (ImGui::TreeNode(text.Label("input.workspace.rawDetails", "KeyDetails").c_str())) {
                if (ImGui::InputInt(InputLabel(text, "input.label.Virtual_Key", "Virtual Key").c_str(), &code, 0)) {
                    mapping.binding.code = static_cast<uint32_t>(std::clamp(code, 0, 255));
                }
                ImGui::TreePop();
            }
        } else if(source == 1 && ImGui::BeginCombo(InputLabel(text, "input.label.Button", "Button").c_str(), KeyName(mapping.binding).c_str())) {
            for(const auto& [key, label] : {std::pair{0x1000u, "A"}, {0x2000u, "B"}, {0x4000u, "X"}, {0x8000u, "Y"},
                {0x10u, "Start"}, {0x20u, "Back"}, {0x100u, "LB"}, {0x200u, "RB"},
                {1u, "DPad Up"}, {2u, "DPad Down"}, {4u, "DPad Left"}, {8u, "DPad Right"}, {0x40u, "LS"}, {0x80u, "RS"}}) {
                if(ImGui::Selectable(label, mapping.binding.code == key)) {
                    mapping.binding.code = key;
                }
            }
            ImGui::EndCombo();
        }
        if (source == 1 && ImGui::TreeNode(text.Label("input.workspace.rawDetails", "PadDetails").c_str())) {
            ImGui::Text("Mask 0x%04X", mapping.binding.code);
            ImGui::TreePop();
        }
        if(source >= 1 && source <= 7 && ImGui::SliderInt(InputLabel(text, "input.label.Gamepad_Slot", "Gamepad Slot").c_str(), &slot, 0, 3)) {
            mapping.binding.slot = static_cast<uint32_t>(slot);
        }
        DrawBindingCapture(mapping.binding, context);
        if (twoColumns) {
            ImGui::TableNextColumn();
        }
        const auto* selectedAction = DescribeAction(mapping.action);
        DrawDirectionPicker(mapping.binding, text);
        if(selectedAction && selectedAction->type == InputActionType::Axis3D) {
            ImGui::DragFloat3(InputLabel(text, "input.label.Contribution_XYZ", "Contribution X/Y/Z").c_str(),
                mapping.binding.scale.data(), .01f, -100, 100);
        } else {
            ImGui::DragFloat2(InputLabel(text, "input.label.Contribution_X_Y", "Contribution X/Y").c_str(),
                mapping.binding.scale.data(), .01f, -100, 100);
        }
        if(selectedAction && (selectedAction->type == InputActionType::Button || selectedAction->type == InputActionType::Axis1D) &&
            mapping.binding.scale[1] != 0) {
            ImGui::TextDisabled("This Action keeps only X after its Modifiers.");
        }
        if (twoColumns) {
            ImGui::EndTable();
        }
        // 重複の詳細は診断列へ集約し、行を折りたたんだ状態でも確認できるようにする。
        ImGui::SeparatorText("Modifier");
        EditModifiers(mapping.modifiers, text);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(.38f, .17f, .19f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .71f, .7f, 1.f));
        const bool remove = ImGui::SmallButton(InputLabel(text, "input.label.Remove_Mapping", "Remove Mapping").c_str());
        ImGui::PopStyleColor(2);
        ImGui::SetItemTooltip("%s", text.Text("input.workspace.removeUndo").c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(!selectedAction || selectedAction->type != InputActionType::Axis2D || context_.mappings.size() > 252);
        const bool wasd = ImGui::SmallButton(text.Label("input.workspace.addWasd", "Add WASD").c_str());
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(context_.mappings.size() >= 256);
        const bool duplicate = ImGui::SmallButton(InputLabel(text, "input.label.Duplicate_Mapping", "Duplicate Mapping").c_str());
        ImGui::EndDisabled();
        ImGui::TreePop();
        if(remove) {
            context_.mappings.erase(context_.mappings.begin() + static_cast<ptrdiff_t>(index));
            ImGui::PopID();
            return true;
        }
        if(duplicate || wasd) {
            // 挿入でmappingへの参照が無効になるため、変更後の一覧は次のframeで描画する。
            if(duplicate) {
                const auto copy = mapping;
                context_.mappings.insert(context_.mappings.begin() + static_cast<ptrdiff_t>(index + 1), copy);
                expandedBinding_ = index + 1;
            } else {
                AddWasd(mapping.action);
            }
            ImGui::PopID();
            return true;
        }
    }
    ImGui::PopID();
    if(moveFrom) {
        auto& mappings = context_.mappings;
        auto binding = std::move(mappings[*moveFrom]);
        mappings.erase(mappings.begin() + static_cast<ptrdiff_t>(*moveFrom));
        mappings.insert(mappings.begin() + static_cast<ptrdiff_t>(index), std::move(binding));
        return true;
    }
    return false;
}
////////////////////////////
// モーダル表示中は既存のEditor・Viewportのポップアップ入力抑止を使う
////////////////////////////
void InputConfigurationPanel::DrawBindingCapture(InputBinding& binding, const EditorContext& context) {
    constexpr auto popupId = "###InputBindingCapture";
    ImGui::BeginDisabled(!context.editorInput);
    if(ImGui::SmallButton(context.text.Text("input.workspace.capture").c_str())) {
        captureOpenedFrame_ = ImGui::GetFrameCount();
        captureCommitted_ = false;
        ImGui::OpenPopup(popupId);
    }
    ImGui::EndDisabled();
    const auto title = context.text.Text("input.capture") + popupId;
    if(!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if(captureCommitted_) {
        // モーダルを同じframeで閉じると、後段のショートカットに登録キーが渡る。
        // キーの解放edgeも通過してから閉じ、Viewportの押しっぱなし操作も防ぐ。
        ImGui::TextUnformatted(context.text.Text("input.captureRelease").c_str());
        if(context.editorInput) {
            const auto& frame = *context.editorInput;
            const bool active = std::ranges::any_of(frame.down, [](uint8_t value) { return value != 0; }) ||
                std::ranges::any_of(frame.pressed, [](uint8_t value) { return value != 0; }) ||
                std::ranges::any_of(frame.released, [](uint8_t value) { return value != 0; });
            const bool padActive = binding.source == InputBindingSource::GamepadButton &&
                ((frame.gamepads[binding.slot].down | frame.gamepads[binding.slot].released |
                    frame.gamepads[binding.slot].pressed) & binding.code) != 0;
            if(!active && !padActive) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
        return;
    }
    ImGui::TextUnformatted(context.text.Text("input.capturePrompt").c_str());
    ImGui::TextDisabled("%s", context.text.Text("input.workspace.escape").c_str());
    const bool cancelButton = ImGui::Button(context.text.Label("input.captureCancel", "CancelCapture").c_str());
    const bool cancel = cancelButton || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false) || context.session.IsPlaying();
    if(cancel) {
        ImGui::CloseCurrentPopup();
    } else if(context.editorInput && context.editorInput->focused && captureOpenedFrame_ < ImGui::GetFrameCount()) {
        const auto& frame = *context.editorInput;
        const auto pressed = std::ranges::find(frame.pressed, uint8_t{1});
        if(pressed != frame.pressed.end()) {
            binding.source = InputBindingSource::Key;
            binding.code = static_cast<uint32_t>(pressed - frame.pressed.begin());
            binding.slot = 0;
            captureCommitted_ = true;
        } else {
            for(size_t slot = 0; slot < frame.gamepads.size(); ++slot) {
                const auto& pad = frame.gamepads[slot];
                const uint32_t buttons = pad.pressed & GamepadFrame::ButtonMask;
                if(pad.connected && buttons != 0) {
                    binding.source = InputBindingSource::GamepadButton;
                    binding.code = buttons & (0u - buttons);
                    binding.slot = static_cast<uint32_t>(slot);
                    captureCommitted_ = true;
                    break;
                }
            }
        }
    }
    ImGui::EndPopup();
}
////////////////////////////
// 選択されたAxis2D Actionへキーボードの4方向を割り当てる
////////////////////////////
}
