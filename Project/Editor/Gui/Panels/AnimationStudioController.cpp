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
void AnimationStudioView::DrawControllerGraph(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    // ID空間はCanvasごとに独立する。1/2はEntry/Any State、10以降は実StateとTransition。
    // 保存対象はDocumentの論理座標だけで、倍率とpanは表示状態として分離する。
    UI::NodeEditorSession session(nodeEditor_);
    if(clearGraphSelection_) {
        nodeEditor_.ClearSelection();
        clearGraphSelection_ = false;
    }
    if(graphReference_ != document_.reference) {
        graphReference_ = document_.reference;
        pendingState_.reset();
        nodeEditor_.ClearGroups();
        dragPin_ = 0;
        nodeEditor_.ClearSelection();
        nodeEditor_.SetPanning({180,0});
        nodeZoom_ = 1;
        controllerSelection_ = false;
        contextState_ = contextTransition_ = -1;
    }
    std::vector<std::string> names;
    for(const auto& state : controller.states) {
        names.push_back(state.name);
    }
    if (names.size() < graphStateNames_.size()) {
        // 削除で配列由来のノードIDが詰まるため、別ステートへコメントを引き継がない。
        nodeEditor_.ClearGroups();
    }
    if(names != graphStateNames_) {
        nodeEditor_.ClearSelection();
        graphStateNames_ = std::move(names);
    }
    bool frameAll = ImGui::Button("全ノードを表示");
    ImGui::SameLine();
    const bool resetZoom = ImGui::Button("100%");
    ImGui::SameLine();
    const bool zoomOut = ImGui::Button("-##GraphZoom");
    ImGui::SameLine();
    const bool zoomIn = ImGui::Button("+##GraphZoom");
    ImGui::SameLine();
    ImGui::Text("%.0f%%", nodeZoom_*100);
    ImGui::SameLine();
    if(ImGui::Button("Parameters")) {
        controllerDetailsOpen_ = parameterDetailsOpen_ = true;
        narrowDetailsActive_ = true;
    }
    ImGui::TextUnformatted("ピンで接続、中ドラッグで移動、ホイールでズーム。");
    std::string currentState;
    std::string nextState;
    float blend = 0;
    float progress = -1;
    auto* level = document_.PreviewLevel() ? document_.PreviewLevel() : context.session.GetPlayLevel();
    if(level) {
        auto actor = level->FindEntity(document_.PreviewLevel() ? document_.PreviewTarget() : context.session.GetSelection());
        const auto matchesAsset = [&](const std::string& reference) {
            const auto assigned = ResolveAnimationPath(document_.root, reference);
            const auto editing = ResolveAnimationPath(document_.root, document_.reference);
            return assigned && editing && *assigned == *editing;
        };
        if(const auto* skeletal = actor.GetComponent<SkeletalAnimationComponent>()) {
            if(!skeletal->directPlayback && matchesAsset(skeletal->controllerAsset)) {
                currentState = skeletal->controller.State();
                nextState = skeletal->controller.NextState();
                blend = skeletal->controller.BlendWeight();
            }
        } else if(const auto* keyframe = actor.GetComponent<KeyframeAnimationComponent>()) {
            if(!keyframe->directPlayback && matchesAsset(keyframe->controllerAsset)) {
                currentState = keyframe->controller.State();
                nextState = keyframe->controller.NextState();
                blend = keyframe->controller.BlendWeight();
            }
        } else if(const auto* animator = actor.GetComponent<AnimatorComponent>()) {
            if(matchesAsset(animator->controllerAsset)) {
                currentState = animator->state;
                nextState = animator->nextState;
            }
        }
        if(const auto* player = AnimationStudioDiagnostics::ControllerInputs(context, document_); player && !player->Samples().empty()) {
            const auto& sample = player->Samples().front();
            const auto clip = level->Animations().PlaybackClip(sample.asset);
            if(clip && (*clip)->duration > 0) {
                progress = std::clamp(sample.time / (*clip)->duration, 0.0f, 1.0f);
            }
        }
    }
    const auto region = ImGui::GetContentRegionAvail();
    const auto canvasHeight = (std::max)(230.0f, region.y - 8.0f);
    // ImNodesの子から来るホイールをこのWindowで受け止め、親の設定欄へ渡さない。
    // ImGuiのスクロール位置は毎フレーム原点へ戻し、倍率とpanはNodeEditorだけで管理する。
    ImGui::SetNextWindowContentSize({(std::max)(1.0f, region.x) + 2.0f, canvasHeight + 2.0f});
    ImGui::SetNextWindowScroll({0, 0});
    // 折りたたみや狭いドックで描画領域がクリップされている間はImNodesを更新しない。
    if(!ImGui::BeginChild("AnimatorCanvas", {0, canvasHeight}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::EndChild();
        return;
    }
    const float drawZoom = nodeZoom_;
    const auto origin = ImGui::GetCursorScreenPos();
    std::array<float,2> size{};
    bool hovered = false;
    std::vector<UI::NodeEditor::Layout> layouts{{1,{-160,20}},{2,{-160,140}}};
    {
        auto& theme = nodeEditor_.Theme();
        if (theme.types.empty()) {
            theme.types["Exec"] = {theme.white, UI::PinShape::Triangle};
            theme.categories = {{"State", theme.blue}, {"Entry", theme.gold}, {"Active", theme.green},
                {"Next", theme.gold}, {"Any State", theme.cyan}};
        }
        std::set<std::string> sources, destinations;
        destinations.insert(controller.entry);
        for (const auto& edge : controller.transitions) {
            sources.insert(edge.from);
            destinations.insert(edge.to);
        }
        // 接続済みの出力ピンからも、新しい遷移のドラッグを開始できるようにする。
        UI::NodeEditorCanvas canvas(nodeEditor_, drawZoom, false);
        const auto available = ImGui::GetWindowSize();
        size = {available.x,available.y};
        for(int special : {1,2}) {
            const auto position = special == 1 ? std::array<float,2>{-160,20} : std::array<float,2>{-160,140};
            nodeEditor_.SetNodePosition(special,{position[0]*drawZoom,position[1]*drawZoom});
            const auto name = special == 1 ? "Entry" : "Any State";
            UI::NodeDef def{special, name, name};
            def.draggable = false;
            const bool linked = special == 1 ?
                std::ranges::find(controller.states, controller.entry, &AnimatorState::name) != controller.states.end() :
                sources.contains(name);
            def.pins.push_back({special * 3 + 1, special == 1 ? "Start" : "Transition", "Exec",
                UI::PinDirection::Output, linked});
            nodeEditor_.DrawNode(def);
        }
        for(size_t index = 0; index < controller.states.size(); ++index) {
            auto& state = controller.states[index];
            const int id = static_cast<int>(index)+10;
            layouts.push_back({id,state.position});
            nodeEditor_.SetNodePosition(id,{state.position[0]*drawZoom,state.position[1]*drawZoom});
            const auto category = state.name == currentState ? "Active" : state.name == nextState ? "Next" :
                state.name == controller.entry ? "Entry" : "State";
            UI::NodeDef def{id, state.name, category};
            def.pins = {{id * 3, "State", "Exec", UI::PinDirection::Input, destinations.contains(state.name)},
                {id * 3 + 1, "Transition", "Exec", UI::PinDirection::Output, sources.contains(state.name)}};
            if (drawZoom >= .65f || state.name == currentState || state.name == nextState) {
                def.bodyId = id * 3 + 2;
                def.body = [&] {
                    if(state.name == currentState) {
                        ImGui::TextUnformatted("Active");
                        if(progress >= 0) {
                            ImGui::ProgressBar(progress, {110 * drawZoom, 0});
                        }
                    }
                    if(state.name == nextState) {
                        ImGui::ProgressBar(blend, {120 * drawZoom, 0});
                    }
                    if(drawZoom >= .65f) {
                        const auto oldName = state.name;
                        ImGui::SetNextItemWidth(160 * drawZoom);
                        if(AnimationStudioWidgets::TextField("##StateName", state.name)) {
                            if(controller.entry == oldName) {
                                controller.entry = state.name;
                            }
                            for(auto& transition : controller.transitions) {
                                if(transition.from == oldName) {
                                    transition.from = state.name;
                                }
                                if(transition.to == oldName) {
                                    transition.to = state.name;
                                }
                            }
                            changed = true;
                        }
                        ImGui::SetItemTooltip("State name");
                        if(state.blend == "Clip") {
                            ImGui::SetNextItemWidth(160 * drawZoom);
                            changed |= widgets_.AssetField(context, document_, "Clip", state.asset, ".nxanim");
                        } else {
                            ImGui::TextUnformatted(state.blend.c_str());
                        }
                        ImGui::SetNextItemWidth(96 * drawZoom);
                        changed |= ImGui::DragFloat("Speed", &state.speed, .01f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                        changed |= ImGui::Checkbox("Loop", &state.loop);
                    }
                };
            }
            nodeEditor_.DrawNode(def);
        }
        const auto stateId = [&](const std::string& name) {
            const auto found = std::ranges::find(controller.states,name,&AnimatorState::name);
            return found == controller.states.end() ? -1 : static_cast<int>(found-controller.states.begin())+10;
        };
        const int entry = stateId(controller.entry);
        if(entry >= 10) {
            nodeEditor_.DrawWire({1, 4, entry * 3, "Exec"});
        }
        for(size_t index = 0; index < controller.transitions.size(); ++index) {
            const auto& transition = controller.transitions[index];
            const int from = transition.from == "Any State" ? 2 : stateId(transition.from);
            const int to = stateId(transition.to);
            if(from >= 0 && to >= 10) {
                const bool active = transition.from == currentState && transition.to == nextState;
                nodeEditor_.DrawWire({static_cast<int>(index) + 10, from * 3 + 1, to * 3, "Exec", true, active});
            }
        }
        nodeEditor_.MiniMap();
        hovered = ImGui::IsWindowHovered() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
        canvas.Close();
    }
    int start = 0, end = 0, destroyed = 0;
    nodeEditor_.ConnectionFeedback([](int output, int input) {
        return output % 3 == 1 && input % 3 == 0 && input / 3 >= 10 && output / 3 != input / 3;
    });
    const auto connect = [&](int outputPin, int inputPin) {
        int startPin = outputPin;
        int endPin = inputPin;
        if(startPin%3 == 0) {
            std::swap(startPin,endPin);
        }
        const int from = startPin/3, to = endPin/3;
        if(startPin%3 == 1 && endPin%3 == 0 && to >= 10 && to-10 < static_cast<int>(controller.states.size()) && from != to) {
            if(from == 1) {
                controller.entry = controller.states[to-10].name;
                changed = true;
            } else if(from == 2 || (from >= 10 && from-10 < static_cast<int>(controller.states.size()))) {
                AnimatorTransition transition;
                transition.from = from == 2 ? "Any State" : controller.states[from-10].name;
                transition.to = controller.states[to-10].name;
                controller.transitions.push_back(std::move(transition));
                document_.selectedTransition = static_cast<int>(controller.transitions.size())-1;
                changed = true;
            }
        }
    };
    if (nodeEditor_.LinkCreated(start, end)) {
        connect(start, end);
    }
    if(nodeEditor_.LinkDestroyed(destroyed) && destroyed >= 10 && destroyed-10 < static_cast<int>(controller.transitions.size())) {
        controller.transitions.erase(controller.transitions.begin()+destroyed-10);
        nodeEditor_.ClearSelection();
        changed = true;
    }
    const auto nodes = nodeEditor_.SelectedNodes(), links = nodeEditor_.SelectedLinks();
    if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && nodes.empty() && links.empty() && !ImGui::IsAnyItemActive()) {
        controllerSelection_ = false;
        document_.selectedTransition = -1;
    }
    if(nodes.size() == 1 && nodes[0] >= 10 && nodes[0]-10 < static_cast<int>(controller.states.size())) {
        if(!controllerSelection_ || document_.selected != nodes[0]-10) {
            parametersTab_ = false;
        }
        controllerSelection_ = true;
        document_.selected = nodes[0]-10;
        document_.selectedTransition = -1;
    }
    if(links.size() == 1 && links[0] >= 10 && links[0]-10 < static_cast<int>(controller.transitions.size())) {
        if(document_.selectedTransition != links[0]-10) {
            parametersTab_ = false;
        }
        document_.selectedTransition = links[0]-10;
    }
    int hoveredLink = 0;
    if(hovered && nodeEditor_.HoveredLink(hoveredLink) && hoveredLink >= 10 &&
        hoveredLink - 10 < static_cast<int>(controller.transitions.size())) {
        const auto& transition = controller.transitions[hoveredLink - 10];
        if(ImGui::BeginTooltip()) {
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            for(const auto& condition : transition.conditions) {
                ImGui::Text("%s %s %.3g", condition.parameter.c_str(), condition.operation.c_str(), condition.value);
            }
            ImGui::EndTooltip();
        }
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            document_.selectedTransition = hoveredLink - 10;
            ImGui::OpenPopup("Transition Settings");
        }
    }
    if(ImGui::BeginPopup("Transition Settings")) {
        const int index = document_.selectedTransition;
        if(index >= 0 && index < static_cast<int>(controller.transitions.size())) {
            auto& transition = controller.transitions[index];
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            DrawTransitionSettings(transition, changed);
            // Runtimeは配列順に評価し、最初に成立した遷移を使う。
            ImGui::Text("Priority: %d", index + 1);
            ImGui::BeginDisabled(index == 0);
            if(ImGui::Button("Raise priority")) {
                std::swap(controller.transitions[index], controller.transitions[index - 1]);
                --document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(index + 1 >= static_cast<int>(controller.transitions.size()));
            if(ImGui::Button("Lower priority")) {
                std::swap(controller.transitions[index], controller.transitions[index + 1]);
                ++document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndPopup();
    }
    // ドラッグ結果を論理座標へ戻す。pan/zoom操作そのものではアセットをdirtyにしない。
    for(size_t index = 0; index < controller.states.size(); ++index) {
        const auto position = nodeEditor_.NodePosition(static_cast<int>(index)+10);
        const std::array<float,2> logical{position[0]/drawZoom,position[1]/drawZoom};
        auto& state = controller.states[index];
        if(std::abs(logical[0]-state.position[0]) > .01f || std::abs(logical[1]-state.position[1]) > .01f) {
            state.position = logical;
            changed = true;
        }
    }
    UI::NodeActions actions;
    const auto selectedStates = [&] {
        auto ids = nodeEditor_.SelectedNodes();
        std::erase_if(ids, [&](int id) {
            return id < 10 || id - 10 >= static_cast<int>(controller.states.size());
        });
        return ids;
    };
    actions.Shortcuts(hovered, !selectedStates().empty(), !stateClipboard_.empty());
    if (actions.remove) {
        std::set<std::string> removed;
        for(int id : nodes) {
            if(id >= 10 && id-10 < static_cast<int>(controller.states.size())) {
                removed.insert(controller.states[id-10].name);
            }
        }
        // 最後のStateは残す。空Controllerは保存時に拒否されるため、編集操作でも壊さない。
        if(removed.size() < controller.states.size()) {
            std::erase_if(controller.states,[&](const auto& state) { return removed.contains(state.name); });
            std::erase_if(controller.transitions,[&](const auto& transition) { return removed.contains(transition.from) || removed.contains(transition.to); });
            if(removed.contains(controller.entry) && !controller.states.empty()) {
                controller.entry = controller.states.front().name;
            }
            changed |= !removed.empty();
        }
        if(removed.empty()) {
            auto ordered = links;
            std::ranges::sort(ordered,std::greater<>());
            for(int id : ordered) {
                if(id >= 10 && id-10 < static_cast<int>(controller.transitions.size())) {
                    controller.transitions.erase(controller.transitions.begin()+id-10);
                    changed = true;
                }
            }
        }
        nodeEditor_.ClearSelection();
    }
    UI::NodeEditor::ContextHit hit{};
    int dropped = 0;
    const auto cursor = ImGui::GetMousePos();
    const auto pan = nodeEditor_.Panning();
    std::array destination{(cursor.x - origin.x - pan[0]) / drawZoom, (cursor.y - origin.y - pan[1]) / drawZoom};
    if (nodeEditor_.ContextClick({origin.x, origin.y}, drawZoom, hit) || nodeEditor_.DroppedPin(dropped)) {
        dragPin_ = dropped;
        if (dropped) {
            hit = {UI::NodeEditor::ContextTarget::Canvas, 0, destination};
        }
        // ステートのピンを右クリックした場合も所属ステートの操作を維持する。
        const int node = hit.target == UI::NodeEditor::ContextTarget::Node ? hit.id :
            hit.target == UI::NodeEditor::ContextTarget::Pin ? hit.id / 3 : 0;
        contextState_ = node >= 10 ? node - 10 : -1;
        contextTransition_ = hit.target == UI::NodeEditor::ContextTarget::Link && hit.id >= 10 ? hit.id - 10 : -1;
        if (contextState_ >= 0 && !nodeEditor_.NodeSelected(node)) {
            nodeEditor_.ClearSelection();
            nodeEditor_.SelectNode(node);
        }
        contextGraphPosition_ = hit.position;
        ImGui::OpenPopup("Controller Context");
    }
    bool openTransition = false;
    bool openStateName = false;
    const auto uniqueName = [&](const std::string& prefix) {
        size_t suffix = 1;
        std::string name;
        do {
            name = prefix + std::to_string(suffix++);
        } while(std::ranges::find(controller.states, name, &AnimatorState::name) != controller.states.end());
        return name;
    };
    const auto addState = [&](AnimatorState state) {
        if(controller.states.empty()) {
            controller.entry = state.name;
        }
        controller.states.push_back(std::move(state));
        controllerSelection_ = true;
        parametersTab_ = false;
        document_.selected = static_cast<int>(controller.states.size()) - 1;
        document_.selectedTransition = -1;
        nodeEditor_.ClearSelection();
        changed = true;
    };
    if(ImGui::BeginPopup("Controller Context")) {
        destination = contextGraphPosition_;
        if(contextState_ >= 0 && contextState_ < static_cast<int>(controller.states.size())) {
            const auto state = controller.states[contextState_];
            if(ImGui::MenuItem("State Details")) {
                controllerDetailsOpen_ = true;
                narrowDetailsActive_ = true;
                controllerSelection_ = true;
                parametersTab_ = false;
                document_.selectedTransition = -1;
                document_.selected = contextState_;
                nodeEditor_.ClearSelection();
            }
            if(ImGui::MenuItem("Set as Entry")) {
                controller.entry = state.name;
                changed = true;
            }
            if (ImGui::MenuItem("Duplicate State", "Ctrl+D", false, controller.states.size() < 1024)) {
                actions.duplicate = true;
            }
            if(ImGui::MenuItem("Delete State", nullptr, false, controller.states.size() > 1)) {
                controller.states.erase(controller.states.begin() + contextState_);
                std::erase_if(controller.transitions, [&](const auto& edge) { return edge.from == state.name || edge.to == state.name; });
                if(controller.entry == state.name) {
                    controller.entry = controller.states.front().name;
                }
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else if(contextTransition_ >= 0 && contextTransition_ < static_cast<int>(controller.transitions.size())) {
            if(ImGui::MenuItem("Edit Transition")) {
                parametersTab_ = false;
                document_.selectedTransition = contextTransition_;
                nodeEditor_.ClearSelection();
                openTransition = true;
            }
            if(ImGui::MenuItem("Delete Transition")) {
                controller.transitions.erase(controller.transitions.begin() + contextTransition_);
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else {
            const bool quickAdd = !dragPin_ && ImGui::MenuItem("Add State", nullptr, false, controller.states.size() < 1024);
            const bool fromPalette = controller.states.size() < 1024 &&
                nodeEditor_.Palette({{0, "State", "Animation", "clip transition motion ステート"}}) == 0;
            if (quickAdd || fromPalette) {
                AnimatorState state;
                if(!controller.states.empty()) {
                    state.asset = controller.states.front().asset;
                }
                state.name = uniqueName("State");
                state.position = contextGraphPosition_;
                pendingState_ = std::move(state);
                openStateName = true;
            }
            if(ImGui::MenuItem("Parameters")) {
                controllerDetailsOpen_ = parameterDetailsOpen_ = true;
                narrowDetailsActive_ = true;
            }
            if(ImGui::MenuItem("Frame All")) {
                frameAll = true;
            }
        }
        const auto selection = selectedStates();
        actions.copy |= ImGui::MenuItem("Copy", "Ctrl+C", false, !selection.empty());
        actions.paste |= ImGui::MenuItem("Paste", "Ctrl+V", false, !stateClipboard_.empty());
        nodeEditor_.GroupMenu(selection);
        ImGui::EndPopup();
    }
    // 遷移の参照はステート名なので、複製した全ステートの名前を確定してから張り直す。
    std::vector<AnimatorState> states;
    std::vector<AnimatorTransition> transitions;
    if (actions.copy || actions.duplicate) {
        std::set<std::string> included;
        for (int id : selectedStates()) {
            states.push_back(controller.states[id - 10]);
            included.insert(states.back().name);
        }
        for (const auto& edge : controller.transitions) {
            if (included.contains(edge.from) && included.contains(edge.to)) {
                transitions.push_back(edge);
            }
        }
        if (actions.copy) {
            stateClipboard_ = states;
            transitionClipboard_ = transitions;
        }
    }
    if (actions.paste) {
        states = stateClipboard_;
        transitions = transitionClipboard_;
    }
    if ((actions.duplicate || actions.paste) && controller.states.size() + states.size() <= 1024) {
        std::map<std::string, std::string> renamed;
        for (auto state : states) {
            const auto name = uniqueName(state.name + "_Copy");
            renamed[state.name] = name;
            state.name = name;
            for (size_t axis = 0; axis < 2; ++axis) {
                state.position[axis] += actions.paste ? destination[axis] - states.front().position[axis] : 40.f;
            }
            addState(std::move(state));
        }
        for (auto& edge : transitions) {
            edge.from = renamed.at(edge.from);
            edge.to = renamed.at(edge.to);
            controller.transitions.push_back(std::move(edge));
        }
    }
    // メニュー終了後にキャンバスのID階層で開き、名前が確定した時点で追加を履歴に残す。
    const auto stateNamePopup = context.text.Label("animation.state.name", "ControllerStateName");
    if(openStateName) {
        ImGui::OpenPopup(stateNamePopup.c_str());
    }
    if(ImGui::BeginPopupModal(stateNamePopup.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if(pendingState_) {
            if(ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            const bool enter = ImGui::InputText("##StateName", &pendingState_->name,
                ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            constexpr std::string_view whitespace = " \t\r\n";
            const auto first = pendingState_->name.find_first_not_of(whitespace);
            const auto name = first == std::string::npos ? std::string{} :
                pendingState_->name.substr(first, pendingState_->name.find_last_not_of(whitespace) - first + 1);
            const bool valid = !name.empty() && name != "Any State" && controller.states.size() < 1024 &&
                std::ranges::find(controller.states, name, &AnimatorState::name) == controller.states.end();
            if(!name.empty() && !valid) {
                ImGui::TextDisabled("%s", context.text.Text("animation.state.invalidName").c_str());
            }
            ImGui::BeginDisabled(!valid);
            const bool apply = ImGui::Button(context.text.Text("cb.apply").c_str());
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool cancel = ImGui::Button(context.text.Text("cancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape);
            if(!cancel && valid && (enter || apply)) {
                pendingState_->name = name;
                addState(std::move(*pendingState_));
                if (dragPin_) {
                    const int added = (document_.selected + 10) * 3;
                    connect(dragPin_, dragPin_ % 3 == 1 ? added : added + 1);
                }
            }
            if(cancel || (valid && (enter || apply))) {
                pendingState_.reset();
                ImGui::CloseCurrentPopup();
            }
        } else {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if(openTransition) {
        ImGui::OpenPopup("Transition Settings");
    }
    if(frameAll) {
        nodeZoom_ = nodeEditor_.FrameAll(layouts,size,drawZoom);
    } else if(resetZoom) {
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom,1,{size[0]*.5f,size[1]*.5f});
    } else if(zoomIn || zoomOut) {
        const float targetZoom = zoomIn ? drawZoom * 1.15f : drawZoom / 1.15f;
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom, targetZoom, {size[0]*.5f,size[1]*.5f});
    } else if (hovered) {
        nodeZoom_ = nodeEditor_.ZoomFromWheel(drawZoom, {origin.x, origin.y});
    }
    ImGui::EndChild();
}
} // namespace NexusEngine
