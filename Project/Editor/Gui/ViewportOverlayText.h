#pragma once
#include "ThirdParty/imgui/imgui.h"

namespace NexusEngine::UI {
// Diagnostics and debug text share the same shadow and font without an opaque background.
inline void DrawViewportOverlayText(ImDrawList& draw, ImVec2 position, ImU32 color,
    const char* begin, const char* end = nullptr, float wrapWidth = 0.f) {
    const auto alpha = (color >> IM_COL32_A_SHIFT) & 0xffu;
    draw.AddText(ImGui::GetFont(), ImGui::GetFontSize(), {position.x + 1.f, position.y + 1.f},
        IM_COL32(0, 0, 0, (210u * alpha) / 255u), begin, end, wrapWidth);
    draw.AddText(ImGui::GetFont(), ImGui::GetFontSize(), position, color, begin, end, wrapWidth);
}
}
