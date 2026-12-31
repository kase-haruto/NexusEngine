#include "AssetItemWidget.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include <algorithm>
#include <cmath>

namespace NexusEngine::UI {
namespace {
/** UTF-8の文字境界で切り、描画範囲内に収まる省略表記を追加する。 */
void DrawClippedLabel(ImDrawList& draw, ImVec2 position, float width, ImU32 color, std::string_view label) {
    if (width <= 0.f || label.empty()) {
        return;
    }
    const char* begin = label.data();
    const char* end = begin + label.size();
    const float fullWidth = ImGui::CalcTextSize(begin, end).x;
    if (fullWidth <= width) {
        draw.AddText(position, color, begin, end);
        return;
    }
    const float suffix = ImGui::CalcTextSize("...").x;
    if (suffix >= width) {
        return;
    }
    // CalcTextSizeAは描画幅を超える最初のUTF-8文字をremainingに返す。
    const char* remaining = begin;
    const auto size = ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), width - suffix,
        0.f, begin, end, &remaining);
    draw.AddText(position, color, begin, remaining);
    draw.AddText({position.x + size.x, position.y}, color, "...");
}
}

AssetTileLayout MeasureAssetTiles(float availableWidth, float preferredSide) {
    const auto& style = ImGui::GetStyle();
    const float inset = std::max(2.f, style.ItemInnerSpacing.x);
    const float spacing = style.CellPadding.x * 2.f + inset * 2.f;
    const float width = std::max(1.f, availableWidth);
    const float preferred = std::max(1.f, preferredSide);
    // ImGuiのtable最大列数を超えない。狭幅ではカード数より表示可能な画像幅を優先する。
    const int count = std::clamp(static_cast<int>(std::floor(width / (preferred + spacing))), 1, 64);
    const float side = std::min(preferred, std::max(1.f, width / count - spacing));
    return {count, side, side + ImGui::GetTextLineHeightWithSpacing() * 2.f + inset * 3.f};
}

void ContinueToolbarRow(float nextWidth) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + nextWidth <= right) {
        ImGui::SameLine();
    }
}

void DrawAssetItemVisual(ImVec2 origin, float width, float height, float previewSide, std::string_view icon,
                         std::string_view name, std::string_view kind, ImTextureRef image,
                         bool selected, bool hovered, bool missing, bool dirty, bool readOnly) {
    if (!ImGui::IsItemVisible() || width <= 0.f || height <= 0.f) {
        return;
    }
    const auto& style = ImGui::GetStyle();
    const float font = ImGui::GetFontSize();
    const float inset = std::max(2.f, style.ItemInnerSpacing.x);
    const ImVec2 limit{origin.x + width, origin.y + height};
    auto& draw = *ImGui::GetWindowDrawList();
    // Window/Tableのclipと交差させる。別のセル・行・入力範囲を上書きしない。
    draw.PushClipRect(origin, limit, true);
    if (previewSide > 0.f) {
        const float side = std::min(previewSide, std::max(1.f, width - inset * 2.f));
        const ImVec2 top{origin.x + (width - side) * .5f, origin.y + inset};
        const ImVec2 bottom{top.x + side, top.y + side};
        draw.AddRectFilled(top, bottom, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
        if (image._TexData || image._TexID != ImTextureID_Invalid) {
            draw.AddImageRounded(image, top, bottom, {0, 0}, {1, 1}, IM_COL32_WHITE, style.FrameRounding);
        } else {
            // 実画像がない場合は同じカードで登録済み種別アイコンを使う。
            const auto scale = ImGui::GetWindowViewport()->FramebufferScale;
            const float density = std::max({1.f, scale.x, scale.y});
            const float iconSide = std::floor(std::min(side * .64f * density, 256.f)) / density;
            const float offset = (side - iconSide) * .5f;
            DrawEditorIcon(icon, {top.x + offset, top.y + offset}, iconSide, selected);
        }
        draw.AddRect(top, bottom, ImGui::GetColorU32(selected ? ImGuiCol_CheckMark :
            hovered ? ImGuiCol_HeaderHovered : ImGuiCol_Border), style.FrameRounding);
        const float badge = std::min(font * .72f, side * .4f);
        if (missing || dirty) {
            DrawEditorIcon(missing ? "missing" : "dirty", {bottom.x - badge, top.y}, badge);
        }
        if (readOnly) {
            DrawEditorIcon("lock", {bottom.x - badge, bottom.y - badge}, badge);
        }
        const float labelWidth = std::max(0.f, width - inset * 2.f);
        const ImVec2 label{origin.x + inset, bottom.y + inset};
        DrawClippedLabel(draw, label, labelWidth, ImGui::GetColorU32(ImGuiCol_Text), name);
        DrawClippedLabel(draw, {label.x, label.y + ImGui::GetTextLineHeightWithSpacing()},
            labelWidth, ImGui::GetColorU32(ImGuiCol_TextDisabled), kind);
    } else {
        const float y = origin.y + (height - font) * .5f;
        DrawEditorIcon(icon, {origin.x + inset, y}, font, selected);
        const float nameX = origin.x + inset * 2.f + font;
        float nameEnd = limit.x - inset;
        if (readOnly) {
            nameEnd -= font;
            DrawEditorIcon("lock", {nameEnd, y}, font);
        }
        if (missing || dirty) {
            nameEnd -= font;
            DrawEditorIcon(missing ? "missing" : "dirty", {nameEnd, y}, font);
        }
        DrawClippedLabel(draw, {nameX, y}, nameEnd - nameX, ImGui::GetColorU32(ImGuiCol_Text), name);
    }
    draw.PopClipRect();
}
}
