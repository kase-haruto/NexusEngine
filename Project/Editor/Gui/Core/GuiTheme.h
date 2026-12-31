#pragma once

#include "GuiTypes.h"

namespace NexusEngine::UI {
    struct ViewportToolShelfStyle {
        float button = 28, padding = 4, spacing = 3, margin = 6;
        float detailArrowWidth = 12, iconScale = .8f;
        float detailPopupGap = 6; //< Headerの下端と詳細Popupの間の論理ピクセル
        float groupSpacing = 6, toggleHeight = 18, expandedWidth = 150;
    };

    /*-----------------------------------------------------------------------------------------
     * Theme
     * - Editorの意味色と描画時寸法を共有する。各Widgetは個別に配色を固定しない。
     * - Launcher、Game UIのStyleは管理しない。BackendのImGuiCol等も公開しない。
     *---------------------------------------------------------------------------------------*/
    struct Theme {
        Color text { .875f, .886f, .914f, 1.f };
        Color textDisabled { .588f, .616f, .667f, 1.f };
        Color background { .114f, .118f, .137f, 1.f };
        Color panel { .094f, .098f, .114f, 1.f };
        Color panelRaised { .157f, .165f, .192f, 1.f };
        Color border { .227f, .239f, .275f, 1.f };
        Color surface { .141f, .149f, .176f, 1.f };
        Color surfaceHovered { .188f, .204f, .239f, 1.f };
        Color surfaceActive { .204f, .227f, .275f, 1.f };
        Color selection { .208f, .322f, .478f, 1.f };
        Color accent { .541f, .725f, .976f, 1.f };
        Color accentHovered { .674f, .804f, .992f, 1.f };
        Color accentActive { .384f, .588f, .875f, 1.f };
        Color accentSelection { .541f, .725f, .976f, .30f };
        Color rowAlternate { .141f, .149f, .176f, .70f };
        Color error { .90f, .20f, .20f, 1.f };
        // Transform/vector fields share the same axis identity throughout the editor.
        Color axisX { .88f, .32f, .36f, 1.f };
        Color axisY { .48f, .72f, .28f, 1.f };
        Color axisZ { .30f, .56f, .90f, 1.f };
        Color axisW { .68f, .48f, .82f, 1.f };
        // 基準値は論理px。CurrentEditorThemeは適用後の寸法を返すため、
        // WidgetからさらにDPI倍率を乗算しない。
        Vector2 panelPadding { 6.f, 6.f };
        Vector2 itemSpacing { 6.f, 3.f };
        Vector2 framePadding { 5.f, 3.f };
        Vector2 cellPadding { 4.f, 2.f };
        float controlRounding = 3.f;
        float dividerWidth = 1.f;
        float indentSpacing = 18.f;
        float scrollbarSize = 10.f;
        float disabledOpacity = .45f;
        ViewportToolShelfStyle viewportTools; //< 18pxフォントを基準に描画時にUI倍率へ変換する
    };
} // namespace NexusEngine::UI
