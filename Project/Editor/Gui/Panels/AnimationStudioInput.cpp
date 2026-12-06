#include "AnimationStudioView.h"
#include <algorithm>
#include <cmath>

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioInput::HandleShortcuts(AnimationStudioDocument& document) {
    if(document.focused && ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput) {
        if(ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            document.Report(document.Save());
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
            document.Undo();
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
            document.Redo();
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioInput::HandleCamera(AnimationStudioDocument& document) {
    const auto& io = ImGui::GetIO();
    if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
        document.previewYaw += io.MouseDelta.x * .012f;
        document.previewPitch = std::clamp(document.previewPitch + io.MouseDelta.y * .012f, -1.45f, 1.45f);
    }
    if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
        const auto scale = document.previewDistance * .002f;
        document.previewPan = document.previewPan + Vector3{-std::cos(document.previewYaw) * io.MouseDelta.x * scale,
            io.MouseDelta.y * scale, std::sin(document.previewYaw) * io.MouseDelta.x * scale};
    }
    if(ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        document.previewDistance = std::clamp(document.previewDistance * std::pow(.85f, io.MouseWheel), .15f, 1000.0f);
    }
}
} // namespace NexusEngine
