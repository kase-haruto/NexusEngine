#pragma once
#include "ThirdParty/imgui/imgui.h"
#include <span>
#include <cstdint>
#include <string_view>
#include <string>

namespace NexusEngine::UI {
/*-----------------------------------------------------------------------------------------
 * EditorIconDefinition
 * - 論理IDと起動時に登録される画像名の対応。GPU資源はImGuiRendererが所有する
 * - 暫定画像の参照は共有し、Panelごとのdecode / uploadを行わない
 *---------------------------------------------------------------------------------------*/
struct EditorIconDefinition {
    std::string_view id, file, registered, substitute;
};
void SetEditorIconMonochrome(std::string_view key, bool enabled);
void ClearEditorIconTheme();
void SetEditorIconTint(std::string_view key, uint32_t rgb);
void BindEditorIconTint(const std::string& key);
std::span<const EditorIconDefinition> EditorIconDefinitions();
const ImTextureRef *ResolveEditorIcon(std::string_view id);
void DrawEditorIcon(std::string_view id, ImVec2 position, float side, bool selected = false);
void EditorIcon(std::string_view id, float side = 0);
bool IconButton(std::string_view id, const char *label, bool enabled = true, bool selected = false);
bool IconTextButton(std::string_view id, const char* label);
/** 標準Buttonの入力を使う表示/選択制限用Glyph。state: 0解除、1制限、2混在。 */
bool RestrictionButton(const char* id, const char* tooltip, bool visibility, int state, bool enabled);
bool IconMenuItem(std::string_view id, const char *label, bool selected = false, bool enabled = true,
                  const char *shortcut = nullptr);
// 選択されている標準TreeNode / Selectableに意味色を局所適用する。
// Scope内に標準描画だけを置くため、ID・ナビゲーション・ポップアップは変更しない。
class SelectedItemStyleScope final {
public:
    explicit SelectedItemStyleScope(bool selected) noexcept;
    ~SelectedItemStyleScope();
    SelectedItemStyleScope(const SelectedItemStyleScope&) = delete;
    SelectedItemStyleScope& operator=(const SelectedItemStyleScope&) = delete;
private:
    bool selected_;
};

/** \brief 最後の標準Itemに非対話の選択マーカーを描く。trueなら下側、falseなら左側。 */
void DrawSelectionIndicator(bool bottom = false);
/** \brief アイコン・文字・区切りを共有する非対話セクション見出し。空iconも指定可能。 */
void IconSectionHeading(std::string_view icon, std::string_view title);

// TableのTreeNodeにはRowBg1で全列のハイライトを描く。標準Itemの
// 背景だけを停止し、入力範囲・矢印・NavCursor・LastItemをそのままにする。
class TableTreeRowStyleScope final {
public:
    TableTreeRowStyleScope() noexcept;
    ~TableTreeRowStyleScope();
    TableTreeRowStyleScope(const TableTreeRowStyleScope&) = delete;
    TableTreeRowStyleScope& operator=(const TableTreeRowStyleScope&) = delete;
};
/** \brief 現在のTable行の全列へ選択・hover/focusの意味色を適用する。 */
void HighlightTableTreeRow(bool selected, bool hovered, bool focused);
/** \brief 選択縁線をindentより前の列原点に合わせる。最後のItemのIDは変更しない。 */
void DrawTableTreeRowSelectionIndicator(float columnStartX);

} // namespace NexusEngine::UI
