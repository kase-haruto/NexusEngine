#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <algorithm>
#include <cmath>

namespace NexusEngine {
using namespace InputWorkspace;
void InputConfigurationPanel::DrawLiveInput(const EditorContext& context) {
    const auto& text = context.text;
    // 診断はPlay中にも表示し、現在の評価値とTrigger結果を確認できるようにする。
    if(auto* level = context.session.GetPlayLevel()) {
        const auto& snapshot3D = level->EnhancedInputActions3D();
        const auto& snapshot = snapshot3D.base;
        if (!ImGui::CollapsingHeader(context.text.Label("input.workspace.allActions", "LiveInput").c_str())) {
            return;
        }
        ImGui::TextWrapped("Focus: %s / Top Context: %s", snapshot.frame.focused ? "yes" : "no", snapshot.frame.context);
        if(ImGui::TreeNode(InputLabel(text, "input.label.Physical_Input", "Physical Input").c_str())) {
            // Levelが使用したframeを表示する。Editorからデバイスを再取得しない。
            const auto& physical = level->Input();
            if(ImGui::TreeNode(InputLabel(text, "input.label.Keyboard_Mouse", "Keyboard / Mouse").c_str())) {
                ImGui::TextWrapped("Mouse (%.1f, %.1f) / Delta (%.1f, %.1f) / Wheel %.2f",
                    physical.mouseX, physical.mouseY, physical.deltaX, physical.deltaY, physical.wheel);
                for(size_t key = 0; key < physical.down.size(); ++key) {
                    if(physical.down[key] || physical.pressed[key] || physical.released[key]) {
                        ImGui::TextWrapped("VK %u  Down %u  Pressed %u  Released %u", static_cast<unsigned>(key),
                            static_cast<unsigned>(physical.down[key]), static_cast<unsigned>(physical.pressed[key]),
                            static_cast<unsigned>(physical.released[key]));
                    }
                }
                ImGui::TreePop();
            }
            for(size_t slot = 0; slot < physical.gamepads.size(); ++slot) {
                const auto& pad = physical.gamepads[slot];
                ImGui::Text("Gamepad %u %s", static_cast<unsigned>(slot), pad.connected ? "Connected" : "Disconnected");
                if(pad.connected) {
                    ImGui::TextWrapped("Buttons 0x%04X / Left (%.2f, %.2f) / Right (%.2f, %.2f) / Triggers (%.2f, %.2f)",
                        pad.down, pad.leftStick[0], pad.leftStick[1], pad.rightStick[0], pad.rightStick[1],
                        pad.leftTrigger, pad.rightTrigger);
                }
            }
            ImGui::TreePop();
        }
        for(uint32_t index = 0; index < snapshot.frame.count; ++index) {
            const auto& value = snapshot.frame.actions[index];
            ImGui::TextWrapped("%s: (%.3f, %.3f, %.3f) events=%u", value.name, value.value[0], value.value[1],
                snapshot3D.z[index], snapshot.events[index]);
        }
        if(ImGui::TreeNode(context.text.Label("input.trace", "InputEvaluationTrace").c_str())) {
            if(const auto* trace = level->RequestInputDebugFrame()) {
                for(const auto& active : trace->contexts) {
                    const auto priority = context.text.Text("input.tracePriority");
                    ImGui::Text("%s (%s %d)", active.name.data(), priority.c_str(), active.priority);
                }
                for(uint32_t index = 0; index < snapshot.frame.count; ++index) {
                    const auto& unmodified = trace->beforeActionModifiers[index];
                    const auto& after = trace->afterActionModifiers[index];
                    ImGui::TextWrapped("%s: (%.3f, %.3f) -> (%.3f, %.3f)", snapshot.frame.actions[index].name,
                        unmodified[0], unmodified[1], after[0], after[1]);
                }
                // 長いAction名と値の末尾を狭い診断列でも確認できるよう、Traceの行は独立してスクロールする。
                // 一行の高さを固定し、描画範囲に入るBindingだけを列挙する。
                constexpr std::array states{"input.traceEvaluated", "input.traceShadowed", "input.traceConsumed",
                    "input.traceDisconnected", "input.traceSuppressed", "input.traceInvalid"};
                const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
                const float height = rowHeight * static_cast<float>(std::clamp<size_t>(trace->mappings.size(), 2, 9));
                if (ImGui::BeginChild("TraceBindings", {0, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
                    ImGuiListClipper clipper;
                    clipper.Begin(static_cast<int>(trace->mappings.size()), rowHeight);
                    while (clipper.Step()) {
                        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                            const auto& mapping = trace->mappings[row];
                            const auto status = context.text.Text(states[static_cast<size_t>(mapping.state)]);
                            ImGui::Text("%s / %s #%zu: %s (%.3f, %.3f) -> (%.3f, %.3f)",
                                mapping.context.data(), mapping.action.data(), mapping.index + 1, status.c_str(),
                                mapping.before[0], mapping.before[1], mapping.after[0], mapping.after[1]);
                        }
                    }
                }
                ImGui::EndChild();
            }
            ImGui::TreePop();
        }
    }
}
namespace {
// 値の表示半径だけを正規化する。Actionの成分やしきい値を丸めて評価し直さない。
void DrawVectorPad(float x, float y) {
    const float size = std::max(1.f, std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 10.f));
    const auto origin = ImGui::GetCursorScreenPos();
    const float radius = size * .42f;
    const ImVec2 center{origin.x + ImGui::GetContentRegionAvail().x * .5f, origin.y + size * .5f};
    auto* draw = ImGui::GetWindowDrawList();
    const auto frame = ImGui::GetColorU32(ImGuiCol_Border);
    draw->AddCircleFilled(center, radius, ImGui::GetColorU32(ImGuiCol_FrameBg));
    draw->AddCircle(center, radius, frame);
    draw->AddLine({center.x - radius, center.y}, {center.x + radius, center.y}, frame);
    draw->AddLine({center.x, center.y - radius}, {center.x, center.y + radius}, frame);

    const float length = std::hypot(x, y);
    const auto ink = ImGui::GetColorU32(ImGuiCol_CheckMark);
    if (length > .0001f) {
        const float drawLength = std::min(radius, radius * length);
        const ImVec2 direction{x / length, -y / length};
        const ImVec2 tip{center.x + direction.x * drawLength, center.y + direction.y * drawLength};
        draw->AddLine(center, tip, ink, 2.f);
        const float head = std::min(8.f, drawLength * .42f);
        const ImVec2 base{tip.x - direction.x * head, tip.y - direction.y * head};
        draw->AddTriangleFilled(tip, {base.x - direction.y * head * .45f, base.y + direction.x * head * .45f},
            {base.x + direction.y * head * .45f, base.y - direction.x * head * .45f}, ink);
    }
    draw->AddCircleFilled(center, 2.5f, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::Dummy({size, size});
}

bool IsPhysicalActive(const InputFrame& frame, const InputBinding& binding) {
    if (!frame.focused) {
        return false;
    }
    switch (binding.source) {
    case InputBindingSource::Key:
        return binding.code < frame.down.size() && frame.down[binding.code] != 0;
    case InputBindingSource::MouseX:
        return frame.deltaX != 0.f;
    case InputBindingSource::MouseY:
        return frame.deltaY != 0.f;
    case InputBindingSource::Wheel:
        return frame.wheel != 0.f;
    default:
        break;
    }
    if (binding.slot >= frame.gamepads.size()) {
        return false;
    }
    const auto& pad = frame.gamepads[binding.slot];
    if (!pad.connected) {
        return false;
    }
    switch (binding.source) {
    case InputBindingSource::GamepadButton:
        return (pad.down & binding.code) != 0;
    case InputBindingSource::LeftX:
        return pad.leftStick[0] != 0.f;
    case InputBindingSource::LeftY:
        return pad.leftStick[1] != 0.f;
    case InputBindingSource::RightX:
        return pad.rightStick[0] != 0.f;
    case InputBindingSource::RightY:
        return pad.rightStick[1] != 0.f;
    case InputBindingSource::LeftTrigger:
        return pad.leftTrigger != 0.f;
    case InputBindingSource::RightTrigger:
        return pad.rightTrigger != 0.f;
    default:
        return false;
    }
}
}

void InputConfigurationPanel::DrawPreview(const EditorContext& context) {
    const auto& text = context.text;
    const auto* level = context.session.GetPlayLevel();
    const InputFrame* physical = level ? &level->Input() : context.editorInput;
    BeginCard("InputLivePreview", text.Text("input.workspace.live"));
    if (level) {
        ImGui::TextWrapped("%s", text.Text("input.workspace.playPreview").c_str());
    } else {
        ImGui::TextWrapped("%s", text.Text(physical ? "input.workspace.editorPreview" : "input.workspace.noPreview").c_str());
    }

    const InputActionAsset* selected = nullptr;
    std::filesystem::path selectedPath;
    if (!edited_.empty() && actionMode_) {
        selected = level ? &savedAction_ : &action_;
        selectedPath = edited_;
    } else if (!edited_.empty()) {
        const auto& mappings = level ? savedContext_.mappings : context_.mappings;
        std::vector<std::string> options;
        for (const auto& mapping : mappings) {
            if (DescribeAction(mapping.action) && std::ranges::find(options, mapping.action) == options.end()) {
                options.push_back(mapping.action);
            }
        }
        if (!options.empty()) {
            if (std::ranges::find(options, previewAction_) == options.end()) {
                previewAction_ = options.front();
            }
            const auto* current = DescribeAction(previewAction_);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##PreviewAction", current->name.c_str())) {
                for (const auto& option : options) {
                    ImGui::PushID(option.c_str());
                    if (ImGui::Selectable(DescribeAction(option)->name.c_str(), option == previewAction_)) {
                        previewAction_ = option;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            selected = DescribeAction(previewAction_);
            selectedPath = AssetPath(previewAction_);
        }
    }

    std::array<float, 3> value{};
    uint32_t events = 0;
    bool evaluated = false;
    if (selected) {
        if (level) {
            const auto& snapshot = level->EnhancedInputActions3D();
            for (uint32_t index = 0; index < snapshot.base.frame.count; ++index) {
                const auto& action = snapshot.base.frame.actions[index];
                if (selected->name == action.name) {
                    value = {action.value[0], action.value[1], snapshot.z[index]};
                    events = snapshot.base.events[index];
                    evaluated = true;
                    break;
                }
            }
        }
        if (selected->type == InputActionType::Button) {
            Keycap(selected->name, (events & NEXUS_INPUT_TRIGGERED) != 0);
        } else {
            DrawVectorPad(value[0], value[1]);
        }
        if (evaluated && selected->type == InputActionType::Axis3D) {
            ImGui::Text("(%.3f, %.3f, %.3f)", value[0], value[1], value[2]);
        } else if (evaluated && selected->type == InputActionType::Axis2D) {
            ImGui::Text("(%.3f, %.3f)", value[0], value[1]);
        } else if (evaluated) {
            ImGui::Text("%.3f", value[0]);
        } else {
            ImGui::TextDisabled("—");
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text.Text("input.workspace.selectPreview").c_str());
        ImGui::PopStyleColor();
    }

    if (physical && physical->focused && selected) {
        std::vector<InputBinding> active;
        const auto collect = [&](const auto& mappings) {
            for (const auto& mapping : mappings) {
                if (SameFilePath(AssetPath(mapping.action), selectedPath) && IsPhysicalActive(*physical, mapping.binding) &&
                    !std::ranges::any_of(active, [&](const auto& other) {
                        return SameControl(other, mapping.binding);
                    })) {
                    active.push_back(mapping.binding);
                }
            }
        };
        if (!actionMode_) {
            collect(level ? savedContext_.mappings : context_.mappings);
        } else {
            for (const auto& [path, asset] : contextCatalog_) {
                collect(asset.mappings);
            }
        }
        if (!active.empty()) {
            ImGui::TextUnformatted(text.Text("input.workspace.activeControls").c_str());
            for (const auto& binding : active) {
                const auto label = KeyName(binding);
                const float width = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.f;
                if (&binding != &active.front() && ImGui::GetItemRectMax().x + width + ImGui::GetStyle().ItemSpacing.x <
                    ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) {
                    ImGui::SameLine();
                }
                Keycap(label, true);
            }
        }
    }
    DrawLiveInput(context);
    EndCard();

    if (selected) {
        BeginCard("InputTriggerStatus", text.Text("input.workspace.triggerStatus"));
        ImGui::Text("%s", TriggerName(selected->trigger.kind));
        if (evaluated) {
            const auto status = (events & NEXUS_INPUT_TRIGGERED) ? "input.workspace.firing" :
                (events & NEXUS_INPUT_ONGOING) ? "input.workspace.ongoing" : "input.workspace.idle";
            ImGui::TextWrapped("%s", text.Text(status).c_str());
        } else {
            ImGui::TextDisabled("%s", text.Text("input.workspace.notEvaluated").c_str());
        }
        const auto threshold = text.Text("input.label.Actuation_Threshold");
        ImGui::Text("%s %.3f", threshold.c_str(), selected->trigger.threshold);
        if (evaluated && selected->type != InputActionType::Button) {
            const float magnitude = std::hypot(value[0], value[1], value[2]);
            ImGui::Text("%.3f %s %.3f", magnitude, magnitude > selected->trigger.threshold ? ">" : "≤", selected->trigger.threshold);
        }
        EndCard();
    }

    DrawValidation(context);
    BeginCard("InputEvaluationOrder", text.Text("input.workspace.evaluation"));
    ImGui::TextWrapped("%s", text.Text("input.workspace.priorityHelp").c_str());
    if (selected) {
        ImGui::TextWrapped("%s", text.Text(selected->consumeInput ? "input.workspace.consumeHelp" :
            "input.workspace.passThrough").c_str());
    }
    EndCard();
}

void InputConfigurationPanel::DrawValidation(const EditorContext& context) {
    const auto& text = context.text;
    BeginCard("InputValidation", text.Text("input.workspace.validation"));
    size_t warnings = 0;
    const auto warn = [&](const std::string& message) {
        ++warnings;
        if (warnings <= 12) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .72f, .36f, 1.f));
            ImGui::TextWrapped("%s", message.c_str());
            ImGui::PopStyleColor();
        }
    };

    // 検証は下書きと読込済みアセットの表示情報を比較する。保存や評価を実行しない。
    std::unordered_map<std::string, size_t> ids;
    for (const auto& [path, asset] : actionCatalog_) {
        ++ids[actionMode_ && path == edited_ ? action_.name : asset.name];
    }
    for (const auto& [id, count] : ids) {
        if (count > 1 && (edited_.empty() || !actionMode_ || id == action_.name)) {
            warn(text.Text("input.workspace.duplicateAction") + " " + id);
        }
    }
    for (const auto& reference : references_) {
        const auto& path = AssetPath(reference.asset);
        if (path.empty()) {
            warn(text.Text("input.workspace.missingContext"));
        } else if (!contextCatalog_.contains(path)) {
            warn(ProjectJson::Utf8(path.stem()) + " · " + text.Text("input.workspace.invalidContext"));
        }
    }

    const auto inspect = [&](const InputMappingContextAsset& asset, bool onlySelectedAction) {
        for (size_t index = 0; index < asset.mappings.size(); ++index) {
            const auto& mapping = asset.mappings[index];
            if (onlySelectedAction && !SameFilePath(AssetPath(mapping.action), edited_)) {
                continue;
            }
            const auto prefix = asset.name + " #" + std::to_string(index + 1) + " · ";
            if (!DescribeAction(mapping.action)) {
                warn(prefix + text.Text(mapping.action.empty() ? "input.unassigned" : "input.missing"));
            }
            // 同じ組を二重表示しない。Action表示では他Actionとの重複も確認する。
            for (size_t other = 0; other < (onlySelectedAction ? asset.mappings.size() : index); ++other) {
                if (other > index && SameFilePath(AssetPath(asset.mappings[other].action), edited_)) {
                    continue;
                }
                if (index != other && SameControl(mapping.binding, asset.mappings[other].binding)) {
                    warn(prefix + text.Text("input.workspace.duplicateKey") + " " + KeyName(mapping.binding) +
                        " (#" + std::to_string(other + 1) + ")");
                }
            }
        }
    };
    if (!edited_.empty() && !actionMode_) {
        inspect(context_, false);
    } else {
        for (const auto& path : contexts_) {
            if (const auto asset = contextCatalog_.find(path); asset != contextCatalog_.end()) {
                inspect(asset->second, !edited_.empty());
            }
        }
    }
    if (warnings > 12) {
        ImGui::TextDisabled("+%zu", warnings - 12);
    } else if (warnings == 0) {
        ImGui::TextColored({.4f, .83f, .56f, 1.f}, "%s", text.Text("input.workspace.valid").c_str());
    }
    EndCard();
}
}
