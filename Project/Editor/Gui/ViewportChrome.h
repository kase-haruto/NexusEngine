#pragma once
#include "Editor/Services/ViewportToolRegistry.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <algorithm>
#include <cmath>

namespace NexusEngine {
/** \brief PNG未配置時も文字幅でShelfを広げず、Themeの文字色で図形を描く */
inline void DrawViewportGlyph(ImDrawList& draw, ImVec2 p, float side, ViewportToolGlyph glyph) {
    const auto color = ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec2 c{p.x + side * .5f, p.y + side * .5f};
    const float r = side * .27f;
    if(glyph == ViewportToolGlyph::Select) {
        draw.AddTriangle({c.x-r,c.y-r}, {c.x+r,c.y}, {c.x,c.y+r}, color, 1.5f);
        draw.AddLine(c, {c.x+r,c.y+r}, color, 1.5f);
    } else if(glyph == ViewportToolGlyph::Translate) {
        draw.AddLine({c.x-r,c.y}, {c.x+r,c.y}, color, 1.5f);
        draw.AddLine({c.x,c.y-r}, {c.x,c.y+r}, color, 1.5f);
        for(float sign : {-1.f, 1.f}) {
            draw.AddTriangleFilled({c.x+sign*r,c.y}, {c.x+sign*r*.5f,c.y-r*.3f}, {c.x+sign*r*.5f,c.y+r*.3f}, color);
            draw.AddTriangleFilled({c.x,c.y+sign*r}, {c.x-r*.3f,c.y+sign*r*.5f}, {c.x+r*.3f,c.y+sign*r*.5f}, color);
        }
    } else if(glyph == ViewportToolGlyph::Rotate) {
        draw.PathArcTo(c, r, .4f, 5.6f, 24); draw.PathStroke(color, 0, 1.5f);
        draw.AddTriangleFilled({c.x+r,c.y-r*.8f}, {c.x+r,c.y+r*.05f}, {c.x+r*.2f,c.y-r*.5f}, color);
    } else if(glyph == ViewportToolGlyph::Scale) {
        draw.AddRect({c.x-r,c.y+r*.1f}, {c.x-r*.1f,c.y+r}, color);
        draw.AddLine({c.x-r*.2f,c.y+r*.2f}, {c.x+r,c.y-r}, color, 1.5f);
        draw.AddRect({c.x+r*.4f,c.y-r}, {c.x+r,c.y-r*.4f}, color);
    } else if(glyph == ViewportToolGlyph::Coordinate) {
        draw.AddLine({c.x-r,c.y+r},{c.x+r,c.y+r},color,1.5f);
        draw.AddLine({c.x-r,c.y+r},{c.x-r,c.y-r},color,1.5f);
        draw.AddLine({c.x-r,c.y+r},{c.x+r*.5f,c.y-r*.5f},color,1.5f);
        draw.AddCircleFilled({c.x+r,c.y+r},2,color);
    } else if(glyph == ViewportToolGlyph::Snap) {
        draw.PathArcTo(c,r,0,3.14159f,16); draw.PathStroke(color,ImDrawFlags_None,2.0f);
        draw.AddLine({c.x-r,c.y},{c.x-r,c.y-r},color,2);
        draw.AddLine({c.x+r,c.y},{c.x+r,c.y-r},color,2);
        draw.AddLine({c.x-r-r*.2f,c.y-r*.5f},{c.x-r+r*.2f,c.y-r*.5f},color,1);
        draw.AddLine({c.x+r-r*.2f,c.y-r*.5f},{c.x+r+r*.2f,c.y-r*.5f},color,1);
    } else if(glyph == ViewportToolGlyph::View) {
        draw.AddRect({c.x-r,c.y-r*.6f},{c.x+r*.5f,c.y+r*.6f},color,2,0,1.5f);
        draw.AddTriangle({c.x+r*.5f,c.y},{c.x+r*1.2f,c.y-r*.7f},{c.x+r*1.2f,c.y+r*.7f},color,1.5f);
    } else if(glyph == ViewportToolGlyph::Display) {
        draw.AddEllipse(c,{r,r*.65f},color,0,24,1.5f); draw.AddCircleFilled(c,r*.25f,color);
    } else draw.AddCircle(c, r*.7f, color, 16, 1.5f);
}
/** \brief 同じItem IDと固定サイズのまま、PNGまたは図形アイコンを描画する */
inline bool ViewportGlyphButton(const std::string& icon, const char* id, ImVec2 size, ViewportToolGlyph glyph,
                                const char* expandedLabel = nullptr, bool active = false) {
    const auto p = ImGui::GetCursorScreenPos();
    // 状態色はエンジンのAccentへ追従し、Hover/押下中も選択状態が分かるようにする。
    if(active) {
        const auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        const auto base = ImGui::GetStyleColorVec4(ImGuiCol_Button);
        const auto blend = [&](float strength) { return ImVec4(base.x+(accent.x-base.x)*strength,
            base.y+(accent.y-base.y)*strength,base.z+(accent.z-base.z)*strength,1); };
        ImGui::PushStyleColor(ImGuiCol_Button,blend(.65f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,blend(.8f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,blend(.95f));
    }
    const bool clicked = ImGui::Button(id, size);
    if(active) {
        ImGui::PopStyleColor(3);
        ImGui::GetWindowDrawList()->AddRect(p,{p.x+size.x,p.y+size.y},ImGui::GetColorU32(ImGuiCol_CheckMark),
            ImGui::GetStyle().FrameRounding,0,std::max(1.f,ImGui::GetFontSize()/18*1.5f));
    }
    const float side = size.y;
    const auto* texture = UI::FindEditorIcon(icon + (active ? ".active" : ".inactive"));
    if(!texture) texture = UI::FindEditorIcon(icon);
    if(texture) {
        const float inset = side * .5f * (1-.6f*UI::CurrentEditorTheme().viewportTools.iconScale);
        const auto region = UI::ResolveEditorIconRegion(*texture, side - 2 * inset);
        ImGui::GetWindowDrawList()->AddImage(*texture, {p.x+inset,p.y+inset}, {p.x+side-inset,p.y+side-inset},
            region.uv0, region.uv1, ImGui::GetColorU32(region.tint));
    } else {
        const float iconSide = side*UI::CurrentEditorTheme().viewportTools.iconScale;
        const float inset = (side-iconSide)*.5f;
        DrawViewportGlyph(*ImGui::GetWindowDrawList(),{p.x+inset,p.y+inset},iconSide,glyph);
    }
    if(expandedLabel) ImGui::GetWindowDrawList()->AddText({p.x+side+3,p.y+(side-ImGui::GetFontSize())*.5f},
        ImGui::GetColorU32(ImGuiCol_Text), expandedLabel);
    return clicked;
}
/** \brief アイコンから分離した矢印で詳細Popupを開閉する。Popup表示中の同じ矢印も閉じ操作として受け取る */
inline void ViewportDetailArrow(const char* id,const char* popup,float height) {
    const bool open = ImGui::IsPopupOpen(popup);
    const float width = UI::CurrentEditorTheme().viewportTools.detailArrowWidth*ImGui::GetFontSize()/18;
    const auto p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Button(id,{width,height});
    const ImVec2 c{p.x+width*.5f,p.y+height*.5f};
    const float r = std::min(width*.28f,ImGui::GetFontSize()*.18f), sign = open ? -1.f : 1.f;
    ImGui::GetWindowDrawList()->AddTriangleFilled({c.x-r,c.y-sign*r*.5f},{c.x+r,c.y-sign*r*.5f},{c.x,c.y+sign*r*.6f},ImGui::GetColorU32(ImGuiCol_Text));
    if(clicked || (open && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
        if(open) ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->BeginPopupStack.Size,true);
        else ImGui::OpenPopup(popup);
    }
    if(ImGui::IsPopupOpen(popup)) {
        // 自動Popup配置は開いた位置や画面端でアイコン側へ戻るため、Header全体の下へ明示的に固定する。
        const float gap = UI::CurrentEditorTheme().viewportTools.detailPopupGap*ImGui::GetFontSize()/18;
        const auto* viewport = ImGui::GetWindowViewport();
        // Global toolbar buttons may be near either edge. Give details usable width
        // and open below the entire toolbar rather than the retired viewport header.
        const float leftLimit = viewport->WorkPos.x + gap;
        const float maxWidth = std::max(1.f, std::min(ImGui::GetFontSize() * 34.f, viewport->WorkSize.x - gap * 2));
        const float left = std::clamp(p.x, leftLimit,
            std::max(leftLimit, viewport->WorkPos.x + viewport->WorkSize.x - gap - maxWidth));
        const float top = std::max(p.y + height, ImGui::GetWindowPos().y + ImGui::GetWindowSize().y) + gap;
        ImGui::SetNextWindowSizeConstraints({0, 0}, {maxWidth,
            std::max(1.f, viewport->WorkPos.y + viewport->WorkSize.y - top - gap)});
        ImGui::SetNextWindowPos({left, top}, ImGuiCond_Always);
    }
}
}
