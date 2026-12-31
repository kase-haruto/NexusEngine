#include "ImGuiStyle.h"
#include "ThirdParty/imgui/imgui.h"

namespace NexusEngine::UI {
namespace {
    ImVec4 ToImGui(const Color& color) noexcept {
        return {color.red, color.green, color.blue, color.alpha};
    }

    Color FromRgb(uint32_t rgb, float alpha = 1.f) noexcept {
        return {static_cast<float>((rgb >> 16) & 255u) / 255.f,
                static_cast<float>((rgb >> 8) & 255u) / 255.f,
                static_cast<float>(rgb & 255u) / 255.f, alpha};
    }

    // 明色は暗色の単純反転ではなく、入力・選択・読み取りテキストの
    // コントラストを保つよう同じ意味色へ明示的に割り当てる。
    Theme EditorPalette(bool light) noexcept {
        Theme theme;
        if (light) {
            theme.text = FromRgb(0x202630);
            theme.textDisabled = FromRgb(0x596575);
            theme.background = FromRgb(0xedf0f4);
            theme.panel = FromRgb(0xf8f9fb);
            theme.panelRaised = FromRgb(0xe1e6ee);
            theme.border = FromRgb(0xc3cbd6);
            theme.surface = FromRgb(0xffffff);
            theme.surfaceHovered = FromRgb(0xf0f4f9);
            theme.surfaceActive = FromRgb(0xe4edf8);
            theme.selection = FromRgb(0xc4daf5);
            theme.accent = FromRgb(0x255fa7);
            theme.accentHovered = FromRgb(0x174a8b);
            theme.accentActive = FromRgb(0x1a4378);
            theme.accentSelection = FromRgb(0x326eba, .30f);
            theme.rowAlternate = FromRgb(0xdce3ec, .48f);
        }
        return theme;
    }

    ImVec2 ScaleDimensions(const Vector2& value, float scale) noexcept {
        return {value.x * scale, value.y * scale};
    }
}

void ApplyEditorStyle(const EditorStyleOptions& options) noexcept {
    // Launcherと共通の基準Styleはそのままにする。ApplyStyleが設定の正規化と
    // フォント倍率、基準寸法のリセットを済ませた後、Editor専用の意味色を適用する。
    ApplyStyle(options);
    auto& style = ImGui::GetStyle();
    const auto theme = EditorPalette(options.light);
    const float scale = style.FontScaleMain;
    style.WindowPadding = ScaleDimensions(theme.panelPadding, scale);
    style.FramePadding = ScaleDimensions(theme.framePadding, scale);
    style.ItemSpacing = ScaleDimensions(theme.itemSpacing, scale);
    style.CellPadding = ScaleDimensions(theme.cellPadding, scale);
    style.ItemInnerSpacing = {4.f * scale, 3.f * scale};
    style.IndentSpacing = theme.indentSpacing * scale;
    style.ScrollbarSize = theme.scrollbarSize * scale;
    style.FrameRounding = theme.controlRounding * scale;
    style.GrabRounding = theme.controlRounding * scale;
    style.TabRounding = theme.controlRounding * scale;
    style.PopupRounding = 4.f * scale;
    style.ScrollbarRounding = 5.f * scale;
    style.DockingSeparatorSize = 3.f * scale;
    style.SeparatorTextBorderSize = theme.dividerWidth * scale;
    style.SeparatorTextPadding = {6.f * scale, 3.f * scale};
    style.TabBarBorderSize = theme.dividerWidth * scale;
    style.TabBarOverlineSize = 2.f * scale;
    style.TreeLinesSize = std::max(1.f, scale);
    // この後ScaleAllSizesを呼ばない。Preferencesからの反復適用・DPI変更で
    // 全て同じ論理寸法を出発点にする。
    auto* colors = style.Colors;
    const auto apply = [&](ImGuiCol slot, const Color& color) {
        colors[slot] = ToImGui(color);
    };
    apply(ImGuiCol_Text, theme.text);
    apply(ImGuiCol_TextDisabled, theme.textDisabled);
    apply(ImGuiCol_WindowBg, theme.background);
    apply(ImGuiCol_ChildBg, theme.background);
    apply(ImGuiCol_PopupBg, theme.panel);
    apply(ImGuiCol_Border, theme.border);
    apply(ImGuiCol_FrameBg, theme.surface);
    apply(ImGuiCol_FrameBgHovered, theme.surfaceHovered);
    apply(ImGuiCol_FrameBgActive, theme.surfaceActive);
    apply(ImGuiCol_TitleBg, theme.panel);
    apply(ImGuiCol_TitleBgActive, theme.panelRaised);
    apply(ImGuiCol_TitleBgCollapsed, theme.panel);
    apply(ImGuiCol_MenuBarBg, theme.panel);
    apply(ImGuiCol_ScrollbarBg, theme.panel);
    apply(ImGuiCol_ScrollbarGrab, theme.border);
    apply(ImGuiCol_ScrollbarGrabHovered, theme.surfaceActive);
    apply(ImGuiCol_ScrollbarGrabActive, theme.textDisabled);
    apply(ImGuiCol_CheckMark, theme.accent);
    apply(ImGuiCol_CheckboxSelectedBg, theme.selection);
    apply(ImGuiCol_SliderGrab, theme.accent);
    apply(ImGuiCol_SliderGrabActive, theme.accentActive);
    apply(ImGuiCol_Button, theme.panelRaised);
    apply(ImGuiCol_ButtonHovered, theme.surfaceHovered);
    apply(ImGuiCol_ButtonActive, theme.selection);
    // Headerは通常の見出しに使われるため、静的見出しを一律青にしない。
    // 選択項目は共通WidgetでHeaderActiveを使用する。
    apply(ImGuiCol_Header, theme.panelRaised);
    apply(ImGuiCol_HeaderHovered, theme.surfaceHovered);
    apply(ImGuiCol_HeaderActive, theme.selection);
    apply(ImGuiCol_Separator, theme.border);
    apply(ImGuiCol_SeparatorHovered, theme.accentHovered);
    apply(ImGuiCol_SeparatorActive, theme.accentActive);
    apply(ImGuiCol_ResizeGrip, theme.selection);
    apply(ImGuiCol_ResizeGripHovered, theme.accentHovered);
    apply(ImGuiCol_ResizeGripActive, theme.accentActive);
    apply(ImGuiCol_InputTextCursor, theme.text);
    apply(ImGuiCol_Tab, theme.panel);
    apply(ImGuiCol_TabHovered, theme.surfaceHovered);
    apply(ImGuiCol_TabSelected, theme.panelRaised);
    apply(ImGuiCol_TabSelectedOverline, theme.accent);
    apply(ImGuiCol_TabDimmed, theme.background);
    apply(ImGuiCol_TabDimmedSelected, theme.panel);
    apply(ImGuiCol_TabDimmedSelectedOverline, theme.border);
    auto docking = theme.accent;
    docking.alpha = .48f;
    apply(ImGuiCol_DockingPreview, docking);
    apply(ImGuiCol_DockingEmptyBg, theme.panel);
    apply(ImGuiCol_TableHeaderBg, theme.panelRaised);
    apply(ImGuiCol_TableBorderStrong, theme.border);
    apply(ImGuiCol_TableBorderLight, theme.surfaceHovered);
    apply(ImGuiCol_TableRowBgAlt, theme.rowAlternate);
    apply(ImGuiCol_TextLink, theme.accent);
    apply(ImGuiCol_TextSelectedBg, theme.accentSelection);
    auto hierarchyLines = theme.textDisabled;
    hierarchyLines.alpha = .72f;
    apply(ImGuiCol_TreeLines, hierarchyLines);
    apply(ImGuiCol_DragDropTarget, theme.accent);
    auto dragTarget = theme.accent;
    dragTarget.alpha = .14f;
    apply(ImGuiCol_DragDropTargetBg, dragTarget);
    apply(ImGuiCol_UnsavedMarker, theme.text);
    apply(ImGuiCol_NavCursor, theme.accent);
}

Theme CurrentEditorTheme() noexcept {
    const auto& style = ImGui::GetStyle();
    const auto color = [&](ImGuiCol index) {
        const auto& c = style.Colors[index];
        return Color{c.x, c.y, c.z, c.w};
    };
    Theme result;
    result.text = color(ImGuiCol_Text);
    result.textDisabled = color(ImGuiCol_TextDisabled);
    result.background = color(ImGuiCol_WindowBg);
    result.panel = color(ImGuiCol_PopupBg);
    result.panelRaised = color(ImGuiCol_Header);
    result.border = color(ImGuiCol_Border);
    result.surface = color(ImGuiCol_FrameBg);
    result.surfaceHovered = color(ImGuiCol_FrameBgHovered);
    result.surfaceActive = color(ImGuiCol_FrameBgActive);
    result.selection = color(ImGuiCol_HeaderActive);
    result.accent = color(ImGuiCol_CheckMark);
    result.accentHovered = color(ImGuiCol_SeparatorHovered);
    result.accentActive = color(ImGuiCol_SeparatorActive);
    result.accentSelection = color(ImGuiCol_TextSelectedBg);
    result.rowAlternate = color(ImGuiCol_TableRowBgAlt);
    result.panelPadding = {style.WindowPadding.x, style.WindowPadding.y};
    result.itemSpacing = {style.ItemSpacing.x, style.ItemSpacing.y};
    result.framePadding = {style.FramePadding.x, style.FramePadding.y};
    result.cellPadding = {style.CellPadding.x, style.CellPadding.y};
    result.controlRounding = style.FrameRounding;
    result.dividerWidth = style.SeparatorTextBorderSize;
    result.indentSpacing = style.IndentSpacing;
    result.scrollbarSize = style.ScrollbarSize;
    result.disabledOpacity = style.DisabledAlpha;
    return result;
}
}
