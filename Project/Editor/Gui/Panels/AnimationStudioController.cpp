#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "AnimationStudioView.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Runtime/Scene/Components/AnimatorComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <set>
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
namespace {
bool Choice(const char* label, std::string& value, std::initializer_list<const char*> choices) {
    bool changed = false;
    if(ImGui::BeginCombo(label, value.c_str())) {
        for(const auto* choice : choices) {
            if(ImGui::Selectable(choice, value == choice)) {
                value = choice;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawController(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    const auto available = ImGui::GetContentRegionAvail().x;
    if(available < 640) {
        if(ImGui::Button("Graph")) {
            narrowDetailsActive_ = false;
        }
        ImGui::SameLine();
        if(ImGui::Button("Details")) {
            narrowDetailsActive_ = true;
        }
        if(narrowDetailsActive_) {
            DrawControllerDetails(context, controller, changed);
        } else {
            ImGui::SeparatorText("State Machine");
            DrawControllerGraph(context, controller, changed);
        }
        return;
    }
    if(ImGui::Checkbox("Details", &controllerDetailsOpen_)) {
        parameterDetailsOpen_ = controllerDetailsOpen_;
    }
    const bool sideBySide = controllerDetailsOpen_;
    const float height = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);
    if(sideBySide) {
        if(!ImGui::BeginTable("ControllerLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
            return;
        }
        ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch, .67f);
        ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, .33f);
        ImGui::TableNextColumn();
    }
    if(!sideBySide || ImGui::BeginChild("ControllerGraph", {0, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::SeparatorText("State Machine");
        DrawControllerGraph(context, controller, changed);
    }
    if(sideBySide) {
        ImGui::EndChild();
    }
    if(controllerDetailsOpen_) {
        ImGui::TableNextColumn();
        if(ImGui::BeginChild("ControllerDetails", {0, height}, ImGuiChildFlags_Borders)) {
            DrawControllerDetails(context, controller, changed);
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawControllerDetails(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    ImGui::SeparatorText("Details");
    if(parameterDetailsOpen_) {
        parametersTab_ = true;
        parameterDetailsOpen_ = false;
    }
    if(ImGui::Selectable("Selection", !parametersTab_, 0, {ImGui::CalcTextSize("Selection").x + 12, 0})) {
        parametersTab_ = false;
    }
    ImGui::SameLine();
    if(ImGui::Selectable("Parameters", parametersTab_)) {
        parametersTab_ = true;
    }
    ImGui::Separator();
    if(parametersTab_) {
        if(ImGui::Button("+ Parameter")) {
            std::string name;
            size_t number = 1;
            do {
                name = "Parameter" + std::to_string(number++);
            } while(std::ranges::any_of(controller.parameters, [&](const auto& parameter) { return parameter.name == name; }));
            controller.parameters.push_back({std::move(name), "Float", 0});
            changed = true;
        }
        for(size_t index = 0; index < controller.parameters.size(); ++index) {
            auto& parameter = controller.parameters[index];
            ImGui::PushID(static_cast<int>(index));
            const bool expanded = ImGui::TreeNodeEx("Parameter", ImGuiTreeNodeFlags_DefaultOpen, "%s (%s)",
                parameter.name.c_str(), parameter.type.c_str());
            bool remove = false;
            if(expanded) {
                remove = DrawParameterDetails(context, controller, parameter, changed);
                ImGui::TreePop();
            }
            ImGui::PopID();
            if(remove) {
                preview_.ClearParameter(document_, parameter.name);
                controller.parameters.erase(controller.parameters.begin() + index);
                changed = true;
                break;
            }
        }
        return;
    }
    const int edgeIndex = document_.selectedTransition;
    if(edgeIndex >= 0 && edgeIndex < static_cast<int>(controller.transitions.size())) {
        auto& edge = controller.transitions[edgeIndex];
        ImGui::PushID(edgeIndex);
        ImGui::TextDisabled("Transition");
        ImGui::TextWrapped("%s → %s", edge.from.c_str(), edge.to.c_str());
        {
            UI::PropertyTable table("Endpoints");
            if(table.Row("From", "Any State または遷移元の名前")) {
                changed |= AnimationStudioWidgets::TextField("##From", edge.from);
            }
            if(table.Row("To")) {
                changed |= AnimationStudioWidgets::TextField("##To", edge.to);
            }
        }
        DrawTransitionSettings(edge, changed);
        ImGui::Text("Priority %d / %zu", edgeIndex + 1, controller.transitions.size());
        ImGui::BeginDisabled(edgeIndex == 0);
        if(ImGui::SmallButton("↑##Priority")) {
            std::swap(controller.transitions[edgeIndex], controller.transitions[edgeIndex - 1]);
            --document_.selectedTransition;
            clearGraphSelection_ = true;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(edgeIndex + 1 == static_cast<int>(controller.transitions.size()));
        if(ImGui::SmallButton("↓##Priority")) {
            std::swap(controller.transitions[edgeIndex], controller.transitions[edgeIndex + 1]);
            ++document_.selectedTransition;
            clearGraphSelection_ = true;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(UI::IconButton("edit.delete", "Delete transition")) {
            controller.transitions.erase(controller.transitions.begin() + edgeIndex);
            clearGraphSelection_ = true;
            document_.selectedTransition = -1;
            controllerSelection_ = false;
            changed = true;
        }
        ImGui::PopID();
        return;
    }
    if(!controllerSelection_ || document_.selected < 0 || document_.selected >= static_cast<int>(controller.states.size())) {
        ImGui::TextDisabled("Controller");
        ImGui::TextWrapped("Entry: %s", controller.entry.c_str());
        ImGui::Text("%zu states  /  %zu transitions", controller.states.size(), controller.transitions.size());
        ImGui::TextWrapped("Select a state or transition in the graph.");
        return;
    }
    auto& state = controller.states[document_.selected];
    ImGui::PushID(document_.selected);
    ImGui::TextDisabled("State · %s", state.blend.c_str());
    ImGui::TextWrapped("%s", state.name.c_str());
    if(ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen)) {
        UI::PropertyTable table("GeneralRows");
        if(table.Row("Entry State")) {
            if(state.name == controller.entry) {
                ImGui::TextDisabled("Entry");
            } else if(ImGui::Button("Set as Entry")) {
                controller.entry = state.name;
                changed = true;
            }
        }
    }
    if(ImGui::CollapsingHeader("Playback", ImGuiTreeNodeFlags_DefaultOpen)) {
        UI::PropertyTable table("PlaybackRows");
        if(table.Row("Speed")) {
            changed |= ImGui::DragFloat("##Speed", &state.speed, .01f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Loop")) {
            changed |= ImGui::Checkbox("##Loop", &state.loop);
        }
    }
    if(ImGui::CollapsingHeader("Motion / Blend", ImGuiTreeNodeFlags_DefaultOpen)) {
        {
            UI::PropertyTable table("MotionRows");
            if(table.Row("Motion Type")) {
                changed |= Choice("##MotionType", state.blend, {"Clip", "1D", "2D"});
            }
            if(state.blend == "Clip" && table.Row("Clip")) {
                changed |= widgets_.AssetField(context, document_, "Clip", state.asset, ".nxanim");
            }
            if(state.blend != "Clip" && table.Row("Parameter X")) {
                changed |= AnimationStudioWidgets::TextField("##ParameterX", state.parameterX);
            }
            if(state.blend == "2D" && table.Row("Parameter Y")) {
                changed |= AnimationStudioWidgets::TextField("##ParameterY", state.parameterY);
            }
        }
        if(state.blend != "Clip") {
            DrawBlendEditor(context, controller, state, changed);
        }
    }
    ImGui::PopID();
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawTransitionSettings(AnimatorTransition& transition, bool& changed) {
    {
        UI::PropertyTable table("TransitionRows");
        if(table.Row("Blend Duration", "遷移にかかる時間（秒）")) {
            changed |= ImGui::DragFloat("##Duration", &transition.duration, .01f, 0, 100, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Has Exit Time")) {
            changed |= ImGui::Checkbox("##HasExitTime", &transition.hasExitTime);
        }
        if(transition.hasExitTime && table.Row("Exit Time", "クリップ長に対する割合")) {
            changed |= ImGui::DragFloat("##ExitTime", &transition.exitTime, .01f, 0, 100, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Start Offset")) {
            changed |= ImGui::DragFloat("##Offset", &transition.offset, .01f, 0, 100000, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        }
    }
    ImGui::SeparatorText("Conditions");
    if(ImGui::Button("条件追加")) {
        transition.conditions.push_back({});
        changed = true;
    }
    for(size_t conditionIndex = 0; conditionIndex < transition.conditions.size(); ++conditionIndex) {
        ImGui::PushID(static_cast<int>(conditionIndex));
        auto& condition = transition.conditions[conditionIndex];
        {
            UI::PropertyTable table("ConditionRows");
            if(table.Row("Parameter")) {
                changed |= AnimationStudioWidgets::TextField("##Parameter", condition.parameter);
            }
            if(table.Row("Operator")) {
                changed |= Choice("##Operator", condition.operation, {">", "<", "==", "!=", "True", "False"});
            }
            if(table.Row("Value")) {
                changed |= ImGui::DragFloat("##Value", &condition.value, .01f);
            }
        }
        if(UI::IconButton("edit.delete", "Remove condition")) {
            transition.conditions.erase(transition.conditions.begin()+conditionIndex);
            changed = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawBlendEditor(const EditorContext& context, const AnimatorDocument& controller,
    AnimatorState& state, bool& changed) {
    const bool twoAxes = state.blend == "2D";
    AnimationControllerPlayer inputs;
    const auto* live = AnimationStudioDiagnostics::ControllerInputs(context, document_);
    const auto parameterValue = [&](const std::string& name) {
        const auto definition = std::ranges::find(controller.parameters, name, &AnimatorParameter::name);
        if(definition == controller.parameters.end()) {
            return 0.0f;
        }
        return live ? live->GetParameter(controller, name, definition->type).value_or(definition->value) : definition->value;
    };
    const float x = parameterValue(state.parameterX);
    const float y = twoAxes ? parameterValue(state.parameterY) : 0;
    inputs.SetFloat(state.parameterX, x);
    if(twoAxes) {
        inputs.SetFloat(state.parameterY, y);
    }
    auto weights = inputs.Weights(state);
    ImGui::Text("%s: %.3g", live ? "Live X" : "Default X", x);
    if(twoAxes) {
        ImGui::Text("Y: %.3g", y);
    }
    if(!state.motions.empty()) {
        const ImVec2 size{(std::max)(1.0f, ImGui::GetContentRegionAvail().x), ImGui::GetFrameHeight() * (twoAxes ? 7 : 3)};
        ImGui::InvisibleButton("BlendCanvas", size);
        const auto start = ImGui::GetItemRectMin();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(start, {start.x + size.x, start.y + size.y}, ImGui::GetColorU32(ImGuiCol_FrameBg));
        float lowX = (std::min)(0.0f, x), highX = (std::max)(1.0f, x);
        float lowY = (std::min)(0.0f, y), highY = (std::max)(1.0f, y);
        for(const auto& motion : state.motions) {
            lowX = (std::min)(lowX, motion.x);
            highX = (std::max)(highX, motion.x);
            lowY = (std::min)(lowY, motion.y);
            highY = (std::max)(highY, motion.y);
        }
        const float margin = (std::min)(12.0f, size.x * .20f);
        const float width = (std::max)(1.0f, size.x - 2 * margin), height = size.y - 2 * margin;
        const auto point = [&](float px, float py) {
            return ImVec2{start.x + margin + (px - lowX) * width / (highX - lowX),
                twoAxes ? start.y + size.y - margin - (py - lowY) * height / (highY - lowY) : start.y + size.y * .5f};
        };
        const auto axis = point(lowX, lowY);
        draw->AddLine(axis, point(highX, lowY), ImGui::GetColorU32(ImGuiCol_Border));
        if(twoAxes) {
            draw->AddLine(axis, point(lowX, highY), ImGui::GetColorU32(ImGuiCol_Border));
        }
        const auto mouse = ImGui::GetMousePos();
        if(ImGui::IsItemActivated()) {
            draggedMotion_ = -1;
            float closest = 144;
            for(size_t index = 0; index < state.motions.size(); ++index) {
                const auto& motion = state.motions[index];
                const auto marker = point(motion.x, motion.y);
                const float dx = mouse.x - marker.x, dy = mouse.y - marker.y;
                const float distance = dx * dx + dy * dy;
                if(distance < closest) {
                    draggedMotion_ = static_cast<int>(index);
                    closest = distance;
                }
            }
        }
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            draggedMotion_ >= 0 && draggedMotion_ < static_cast<int>(state.motions.size())) {
            auto& motion = state.motions[draggedMotion_];
            const float tx = std::clamp((mouse.x - start.x - margin) / width, 0.0f, 1.0f);
            const float ty = std::clamp((start.y + size.y - margin - mouse.y) / height, 0.0f, 1.0f);
            const float nextX = std::lerp(lowX, highX, tx), nextY = twoAxes ? std::lerp(lowY, highY, ty) : motion.y;
            if(std::ranges::none_of(state.motions, [&](const auto& other) {
                return &other != &motion && other.x == nextX && (!twoAxes || other.y == nextY);
            })) {
                changed |= motion.x != nextX || motion.y != nextY;
                motion.x = nextX;
                motion.y = nextY;
                weights = inputs.Weights(state);
            }
        }
        if(ImGui::IsItemDeactivated()) {
            draggedMotion_ = -1;
        }
        draw->AddCircle(point(x, y), 8, ImGui::GetColorU32(ImGuiCol_Text), 0, 2);
        for(size_t index = 0; index < state.motions.size(); ++index) {
            const auto& motion = state.motions[index];
            const auto marker = point(motion.x, motion.y);
            draw->AddCircleFilled(marker, 4 + weights[index] * 4, ImGui::GetColorU32(ImGuiCol_SliderGrabActive));
            const auto label = std::to_string(index + 1);
            draw->AddText({marker.x + 5, marker.y - ImGui::GetFontSize()}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        }
        ImGui::SetItemTooltip("マーカーをドラッグして Threshold を変更。白い輪は Parameter 値。");
    }
    const int columns = twoAxes ? 6 : 5;
    if(ImGui::BeginTable("MotionTable", columns, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInner)) {
        ImGui::TableSetupColumn("Motion Clip", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn(twoAxes ? "X" : "Threshold");
        if(twoAxes) {
            ImGui::TableSetupColumn("Y");
        }
        ImGui::TableSetupColumn("Speed");
        ImGui::TableSetupColumn("Weight");
        ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        for(size_t index = 0; index < state.motions.size(); ++index) {
            auto& motion = state.motions[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= widgets_.AssetField(context, document_, "Motion Clip", motion.asset, ".nxanim");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::DragFloat("##X", &motion.x, .01f);
            if(twoAxes) {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                changed |= ImGui::DragFloat("##Y", &motion.y, .01f);
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::DragFloat("##Speed", &motion.speed, .01f, .001f, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TableNextColumn();
            ImGui::Text("%.0f%%", weights[index] * 100);
            ImGui::TableNextColumn();
            const bool remove = UI::IconButton("edit.delete", "Remove motion");
            ImGui::PopID();
            if(remove) {
                state.motions.erase(state.motions.begin() + index);
                changed = true;
                break;
            }
        }
        ImGui::EndTable();
    }
    if(ImGui::Button("+ Motion")) {
        AnimatorMotion motion;
        motion.asset = state.asset;
        if(!state.motions.empty()) {
            const auto highest = std::ranges::max_element(state.motions, {}, &AnimatorMotion::x);
            motion.x = highest->x + 1;
        }
        state.motions.push_back(std::move(motion));
        changed = true;
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
bool AnimationStudioView::DrawParameterDetails(const EditorContext& context, AnimatorDocument& controller, AnimatorParameter& parameter, bool& changed) {
    {
    UI::PropertyTable table("ParameterRows");
    auto name = parameter.name;
    if(table.Row("Name", "名前を入力して Enter で確定") &&
        AnimationStudioWidgets::TextField("##Name", name, ImGuiInputTextFlags_EnterReturnsTrue) && name != parameter.name && !name.empty() &&
        std::ranges::none_of(controller.parameters, [&](const auto& other) { return other.name == name; })) {
        // 名前を確定した時点で参照元も同じUndo操作で更新する。
        for(auto& state : controller.states) {
            if(state.parameterX == parameter.name) {
                state.parameterX = name;
            }
            if(state.parameterY == parameter.name) {
                state.parameterY = name;
            }
        }
        for(auto& transition : controller.transitions) {
            for(auto& condition : transition.conditions) {
                if(condition.parameter == parameter.name) {
                    condition.parameter = name;
                }
            }
        }
        preview_.ClearParameter(document_, parameter.name);
        parameter.name = std::move(name);
        changed = true;
    }
    if(table.Row("Type") && Choice("##Type", parameter.type, {"Float", "Int", "Bool", "Trigger"})) {
        if(parameter.type == "Bool") {
            parameter.value = parameter.value != 0 ? 1.0f : 0.0f;
        } else if(parameter.type == "Int") {
            parameter.value = std::trunc(parameter.value);
        } else if(parameter.type == "Trigger") {
            parameter.value = 0;
        }
        preview_.ClearParameter(document_, parameter.name);
        changed = true;
    }
    if(table.Row("Default", "コントローラーに保存する既定値")) {
    if(parameter.type == "Bool") {
        bool enabled = parameter.value != 0;
        if(ImGui::Checkbox("##Default", &enabled)) {
            parameter.value = enabled ? 1.0f : 0.0f;
            changed = true;
        }
    } else if(parameter.type == "Int") {
        int value = static_cast<int>(std::clamp(parameter.value, -2147483648.0f, 2147483520.0f));
        if(ImGui::DragInt("##Default", &value, 1.0f, INT32_MIN, 2147483520)) {
            parameter.value = static_cast<float>(value);
            changed = true;
        }
    } else if(parameter.type == "Float") {
        changed |= ImGui::DragFloat("##Default", &parameter.value, .01f);
    } else {
        ImGui::TextDisabled("—");
    }
    }
    }
    if(const auto* live = AnimationStudioDiagnostics::ControllerInputs(context, document_)) {
        if(const auto value = live->GetParameter(controller, parameter.name, parameter.type)) {
            ImGui::TextDisabled("%s: %.3g", document_.PreviewLevel() ? "Preview" : "Runtime", *value);
        }
    }
    if(UI::IconButton("edit.copy", "Copy parameter name")) {
        ImGui::SetClipboardText(parameter.name.c_str());
    }
    ImGui::SameLine();
    const bool inUse = std::ranges::any_of(controller.states, [&](const auto& state) {
        return (state.blend != "Clip" && state.parameterX == parameter.name) ||
            (state.blend == "2D" && state.parameterY == parameter.name);
    }) || std::ranges::any_of(controller.transitions, [&](const auto& transition) {
        return std::ranges::any_of(transition.conditions, [&](const auto& condition) { return condition.parameter == parameter.name; });
    });
    ImGui::BeginDisabled(inUse);
    const bool remove = UI::IconButton("edit.delete", "Remove parameter");
    ImGui::EndDisabled();
    if(inUse && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("遷移条件またはブレンドで使用中");
    }
    return remove;
}
////////////////////////////////////////////////////////////////////////////////////////////
#include "AnimationStudioGraph.inl"

} // namespace NexusEngine
