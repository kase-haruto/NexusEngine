#pragma once
#include "Editor/Gui/Core/GuiTheme.h"
#include "Tools/UI/ImGuiStyle.h"

namespace NexusEngine::UI {
/*-----------------------------------------------------------------------------------------
 * EditorStyleOptions
 * - EditorとLauncherが共有する設定値。適用先によって配色を分離する。
 * - ImGui固有型と設定ファイルの永続化は公開しない
 *---------------------------------------------------------------------------------------*/
using EditorStyleOptions = StyleOptions;
/**
 * \brief Editor専用の意味色（低彩度・青Accent）と論理寸法を適用する
 * \param options 設定から読み込んだ表示オプション
 * \note Context生成後、Widget描画前に呼ぶ。再適用しても寸法を重複拡大しない
 */
void ApplyEditorStyle(const EditorStyleOptions& options = {}) noexcept;
/** \brief 適用済みStyleを独自Widget用の意味ベースThemeへ変換する */
Theme CurrentEditorTheme() noexcept;
}
