#include "AnimationStudioView.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Services/LocalizationService.h"
#include <algorithm>

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioPreview::Draw(const EditorContext& context, AnimationStudioDocument& document, AnimationStudioWidgets& widgets) {
    ImGui::SeparatorText("Preview");
    const bool visible = document.preview && !context.session.IsPlaying();
    document.previewImageVisible = visible;
    const auto image = visible && context.viewport && context.viewport->IsStudioPreviewRendering()
        ? context.viewport->CameraPreviewImage() : std::nullopt;
    const float width = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 imageSize{width, width * 9 / 16};
    // この領域だけホイールを止める。カメラドラッグは押下した画像がボタンを離すまで所有する。
    constexpr auto canvasFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if(ImGui::BeginChild("PreviewCanvas", imageSize, ImGuiChildFlags_None, canvasFlags)) {
        ImGui::InvisibleButton("Camera", imageSize, ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        if(image && image->IsValid()) {
            draw->AddImage(static_cast<ImTextureID>(image->nativeId), min, max);
            AnimationStudioInput::HandleCamera(document);
        } else {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg));
            const auto hint = visible ? context.text.Text("viewport.previewPending") : context.text.Text("animation.studio.previewHint");
            draw->AddText({min.x + 8, min.y + 8}, ImGui::GetColorU32(ImGuiCol_TextDisabled), hint.c_str());
        }
    }
    ImGui::EndChild();
    if(visible) {
        AnimationStudioDiagnostics::DrawPreview(context);
    }
    if(ImGui::Checkbox("プレビュー", &document.preview)) {
        if(!document.preview) {
            document.StopPreview(context.session);
        }
    }
    ImGui::SameLine();
    const auto play = document.playing ? "play.pause" : "play.start";
    if(UI::EditorIconButton(play, context.text.Label(play, "StudioTransport").c_str())) {
        document.preview = true;
        document.playing = !document.playing;
    }
    ImGui::SameLine();
    if(UI::EditorIconButton("play.stop", context.text.Label("play.stop", "StudioStop").c_str())) {
        document.time = 0;
        document.StopPreview(context.session);
    }
    if(document.value.index() != 1) {
        const auto* clip = std::get_if<AnimationClipDocument>(&document.value);
        const float duration = clip ? clip->duration : std::get<TimelineDocument>(document.value).duration;
        ImGui::Checkbox("Loop", &document.previewLoop);
        ImGui::SameLine();
        if(ImGui::Button("-1f")) {
            document.time = (std::max)(0.0f, document.time - 1.0f / 60.0f);
            document.preview = true;
            document.playing = false;
        }
        ImGui::SetItemTooltip("1/60 秒");
        ImGui::SameLine();
        if(ImGui::Button("+1f")) {
            document.time = (std::min)(duration, document.time + 1.0f / 60.0f);
            document.preview = true;
            document.playing = false;
        }
        ImGui::SetItemTooltip("1/60 秒");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .58f);
        if(ImGui::SliderFloat("##PreviewTime", &document.time, 0.0f, duration, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
            document.preview = true;
            document.playing = false;
        }
        ImGui::SameLine();
        ImGui::Text("/ %.3f s", duration);
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .55f);
    ImGui::SliderFloat("Speed", &document.previewSpeed, 0.1f, 3.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
    if(const auto* controller = std::get_if<AnimatorDocument>(&document.value)) {
        DrawParameters(document, *controller);
    }
    if(visible && ImGui::CollapsingHeader("Preview Settings")) {
        {
            UI::PropertyTable table("PreviewAssetRows");
            if(table.Row("Mesh", "空欄の場合はソース Mesh または球体を使用します")) {
                widgets.AssetField(context, document, "Preview Mesh", document.previewMesh, "model");
            }
            if(table.Row("Speed Curve")) {
                widgets.AssetField(context, document, "Preview Speed Curve", document.previewSpeedCurve, ".curve");
            }
        }
        if(const auto* timeline = std::get_if<TimelineDocument>(&document.value)) {
            const auto label = document.previewTimelineTarget.empty() ? "Root" : document.previewTimelineTarget.c_str();
            if(ImGui::BeginCombo("Preview Track Target", label)) {
                if(ImGui::Selectable("Root", document.previewTimelineTarget.empty())) {
                    document.previewTimelineTarget.clear();
                }
                std::set<std::string> targets;
                for(const auto& track : timeline->tracks) {
                    if(!track.target.empty() && targets.insert(track.target).second &&
                        ImGui::Selectable(track.target.c_str(), track.target == document.previewTimelineTarget)) {
                        document.previewTimelineTarget = track.target;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::Checkbox("Grid", &document.previewGrid);
        ImGui::SameLine();
        ImGui::Checkbox("Bones", &document.previewBones);
        ImGui::SameLine();
        if(ImGui::Button("Focus Model")) {
            document.previewPan = {};
            document.previewDistance = 4;
        }
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioPreview::DrawParameters(AnimationStudioDocument& document, const AnimatorDocument& controller) {
    if(document.preview && ImGui::CollapsingHeader("Preview Parameters", ImGuiTreeNodeFlags_DefaultOpen)) {
        // プレビュー入力を保存値と Undo 履歴から分離する。
        for(const auto& parameter : controller.parameters) {
            ImGui::PushID(parameter.name.c_str());
            auto entry = previewInputs_.try_emplace(parameter.name, parameter.value).first;
            auto& value = entry->second;
            bool edited = false;
            if(parameter.type == "Trigger") {
                edited = ImGui::Button(parameter.name.c_str());
                value = 1;
            } else if(parameter.type == "Bool") {
                bool enabled = value != 0;
                edited = ImGui::Checkbox(parameter.name.c_str(), &enabled);
                value = enabled ? 1.0f : 0.0f;
            } else if(parameter.type == "Int") {
                int integer = static_cast<int>(std::clamp(value, -2147483648.0f, 2147483520.0f));
                edited = ImGui::DragInt(parameter.name.c_str(), &integer);
                value = static_cast<float>(integer);
            } else {
                edited = ImGui::DragFloat(parameter.name.c_str(), &value, .01f);
            }
            if(edited) {
                document.previewParameterChanges.insert_or_assign(parameter.name, value);
            }
            ImGui::PopID();
        }
    } else if(!document.preview) {
        previewInputs_.clear();
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioPreview::ClearParameter(AnimationStudioDocument& document, const std::string& name) {
    previewInputs_.erase(name);
    document.previewParameterChanges.erase(name);
}
} // namespace NexusEngine
