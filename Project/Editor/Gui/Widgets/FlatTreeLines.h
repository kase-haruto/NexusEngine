#pragma once
#include <cstddef>
#include <span>

namespace NexusEngine::UI {
/*-----------------------------------------------------------------------------------------
 * FlatTreeLineRow
 * - ListClipperで描画する展開済みpreorder行の視覚用情報。Scene / Entityとは独立。
 * - 親indexと後続兄弟は全visibleから算出し、画面外の親が描かれなくても幹を継続する。
 *---------------------------------------------------------------------------------------*/
struct FlatTreeLineRow {
    static constexpr size_t NoParent = static_cast<size_t>(-1);
    size_t depth = 0;
    size_t parent = NoParent;
    bool hasNextSibling = false;
    bool hasVisibleChildren = false;
};

/** \brief 展開済みの全行から親と後続兄弟を1回の走査で求める。 */
void PrepareFlatTreeLines(std::span<FlatTreeLineRow> rows);
/** \brief 直前のTreeNodeExの行範囲にTreeLines色の線を描画する。ID/Item/入力は変更しない。 */
void DrawFlatTreeNodeLines(std::span<const FlatTreeLineRow> rows, size_t index, float columnStartX);
}
