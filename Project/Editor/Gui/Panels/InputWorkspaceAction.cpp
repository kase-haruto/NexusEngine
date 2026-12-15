#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Services/LocalizationService.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Project/ProjectJson.h"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace NexusEngine {
using namespace InputWorkspace;
namespace {
// 選択中の型・Triggerを色で示し、列幅が狭い場合は次の行へ送る。
void Segments(const char* id, const char* const* names, size_t count, size_t& current) {
    ImGui::PushID(id);
    for (size_t index = 0; index < count; ++index) {
        if (index != 0) {
            const float width = ImGui::CalcTextSize(names[index]).x + ImGui::GetStyle().FramePadding.x * 2.f;
            if (ImGui::GetItemRectMax().x + width + ImGui::GetStyle().ItemSpacing.x <
                ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x) {
                ImGui::SameLine();
            }
        }
        const bool selected = index == current;
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        }
        if (ImGui::Button(names[index])) {
            current = index;
        }
        if (selected) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::PopID();
}
}

void InputConfigurationPanel::DrawAction(const EditorContext& context) {
    const auto& text = context.text;
    BeginCard("ActionBasics", text.Text("input.workspace.basics"));
    FieldLabel(text.Text("input.label.Action_ID"));
    EditText("##ActionId", action_.name, 64);
    ImGui::TextWrapped("%s", text.Text("input.workspace.actionIdHelp").c_str());
    FieldLabel(text.Text("input.label.Display_Name"));
    EditText("##DisplayName", action_.displayName);
    FieldLabel(text.Text("input.label.Description"));
    EditText("##Description", action_.description, 512);

    FieldLabel(text.Text("input.label.Value_Type"));
    constexpr std::array types{"Button", "Axis1D", "Axis2D", "Axis3D"};
    auto type = static_cast<size_t>(action_.type);
    Segments("ActionType", types.data(), types.size(), type);
    action_.type = static_cast<InputActionType>(type);

    if (action_.type != InputActionType::Button) {
        FieldLabel(text.Text("input.label.Axis_Aggregation"));
        int aggregation = static_cast<int>(action_.aggregation);
        if (ImGui::Combo("##AxisAggregation", &aggregation, InputOptions(text, {"input.option.Sum", "input.option.Strongest"}).c_str())) {
            action_.aggregation = static_cast<InputAxisAggregation>(aggregation);
        }
    }
    EndCard();

    BeginCard("ActionTrigger", text.Text("input.workspace.triggerCard"));
    FieldLabel(text.Text("input.label.Trigger"));
    constexpr std::array triggers{"Down", "Pressed", "Released", "Hold", "Tap", "Chord", "Double Tap"};
    constexpr std::array help{"input.workspace.down", "input.workspace.pressed", "input.workspace.released",
        "input.workspace.hold", "input.workspace.tap", "input.workspace.chord", "input.workspace.doubleTap"};
    auto trigger = static_cast<size_t>(action_.trigger.kind);
    Segments("ActionTriggerKind", triggers.data(), triggers.size(), trigger);
    action_.trigger.kind = static_cast<InputTriggerKind>(trigger);
    ImGui::TextWrapped("%s", text.Text(help[trigger]).c_str());
    ImGui::TextUnformatted(text.Text("input.label.Actuation_Threshold").c_str());
    constexpr float maxThreshold = .99999994f; // floatで表せる1未満の最大値。
    const float numericWidth = ImGui::GetFontSize() * 6.f;
    ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - numericWidth - ImGui::GetStyle().ItemSpacing.x));
    ImGui::SliderFloat("##Threshold", &action_.trigger.threshold, 0, maxThreshold, "%.3f",
        ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(numericWidth);
    float threshold = action_.trigger.threshold;
    if (ImGui::InputFloat("##ThresholdValue", &threshold, 0.f, 0.f, "%.6f") && std::isfinite(threshold)) {
        action_.trigger.threshold = std::clamp(threshold, 0.f, maxThreshold);
    }
    if (action_.trigger.kind == InputTriggerKind::Hold || action_.trigger.kind == InputTriggerKind::Tap ||
        action_.trigger.kind == InputTriggerKind::DoubleTap) {
        FieldLabel(text.Text("input.label.Seconds"));
        ImGui::DragFloat("##TriggerSeconds", &action_.trigger.seconds, .01f, .01f, 60, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    }
    if (action_.trigger.kind == InputTriggerKind::Chord) {
        FieldLabel(text.Text("input.label.Required_Action_ID"));
        EditText("##RequiredActionId", action_.trigger.chord, 64);
    }
    Toggle(text.Text("input.label.Consume_Lower_Priority_Input"), action_.consumeInput);
    ImGui::TextWrapped("%s", text.Text("input.workspace.consumeHelp").c_str());
    ImGui::SeparatorText("Modifier");
    EditModifiers(action_.modifiers, text);
    EndCard();

    BeginCard("ActionUsage", text.Text("input.workspace.usage"));
    bool used = false;
    for (const auto& path : contexts_) {
        const auto found = contextCatalog_.find(path);
        if (found == contextCatalog_.end()) {
            continue;
        }
        // 同一ファイルへの旧相対パス参照とUUID参照を同じ使用先として数える。
        const auto count = std::ranges::count_if(found->second.mappings, [&](const auto& binding) {
            const auto& reference = AssetPath(binding.action);
            return !reference.empty() && SameFilePath(reference, edited_);
        });
        if (count == 0) {
            continue;
        }
        used = true;
        ImGui::PushID(ProjectJson::Utf8(path).c_str());
        ImGui::Text("%s  ·  %zu Binding", ProjectJson::Utf8(path.stem()).c_str(), static_cast<size_t>(count));
        ImGui::SameLine();
        if (ImGui::SmallButton(text.Label("input.workspace.open", "OpenUsage").c_str())) {
            detailOpen_ = path;
        }
        ImGui::PopID();
    }
    if (!used) {
        ImGui::TextDisabled("%s", text.Text("input.workspace.noUsage").c_str());
    }
    constexpr std::array calls{"Down", "Value", "Vector2", "Vector3"};
    std::ostringstream snippet;
    snippet << "var actions = World.ReadActions();\nvar value = actions." << calls[type] << "(" << std::quoted(action_.name) << ");";
    ImGui::Spacing();
    ImGui::TextWrapped("%s", snippet.str().c_str());
    EndCard();
}
}
