#include "PreviewOrbit.h"
#include <algorithm>
#include <cmath>

namespace NexusEngine::UI {
bool DrawPreviewOrbitSurface(ImTextureID texture, ImVec2 size, std::string_view hint,
    float& yaw, float& pitch, float& distance, Vector3& pan, float minDistance, float maxDistance) {
    constexpr auto flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    bool focus = false;
    if (ImGui::BeginChild("PreviewCanvas", size, ImGuiChildFlags_None, flags)) {
        // ボタンを離すまで、画像の外に出ても開始したドラッグをカメラが所有する。
        ImGui::InvisibleButton("Camera", size, ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        if (texture) {
            draw->AddImage(texture, min, max);
            const auto& io = ImGui::GetIO();
            const bool active = ImGui::IsItemActive();
            if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                yaw = std::remainder(yaw + io.MouseDelta.x * .012f, 6.2831853f);
                pitch = std::clamp(pitch + io.MouseDelta.y * .012f, -1.45f, 1.45f);
            }
            if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                const float scale = distance * .002f;
                pan = pan + Vector3{-std::cos(yaw) * io.MouseDelta.x * scale,
                    io.MouseDelta.y * scale, std::sin(yaw) * io.MouseDelta.x * scale};
            }
            if (ImGui::IsItemHovered() || active) {
                distance = std::clamp(distance * std::pow(.85f, io.MouseWheel), minDistance, maxDistance);
                focus = !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_F, false);
            }
        } else {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg));
            draw->AddText({min.x + 8, min.y + 8}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                hint.data(), hint.data() + hint.size());
        }
    }
    ImGui::EndChild();
    return focus;
}

void FocusPreviewOrbit(float& distance, Vector3& pan, float homeDistance) {
    distance = homeDistance;
    pan = {};
}

Vector3 PreviewOrbitForward(float yaw, float pitch) {
    return {std::cos(pitch) * std::sin(yaw), -std::sin(pitch), std::cos(pitch) * std::cos(yaw)};
}
}
