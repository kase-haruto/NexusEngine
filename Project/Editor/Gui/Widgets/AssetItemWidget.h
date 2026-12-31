#pragma once
#include "ThirdParty/imgui/imgui.h"
#include <string_view>

namespace NexusEngine::UI {
/** サムネイルの大きさと列数を、DPI適用済みの実際のパネル幅から算出する。 */
struct AssetTileLayout {
    int columns = 1;
    float previewSide = 0.f;
    float itemHeight = 0.f;
};
AssetTileLayout MeasureAssetTiles(float availableWidth, float preferredSide);

/** 現在の行に次の操作が収まる時だけSameLineを呼ぶ。次の項目のIDは変えない。 */
void ContinueToolbarRow(float nextWidth);
/** Selectable一つを入力・選択・D&D領域とし、その上へクリップ済みの表示だけを描く。 */
void DrawAssetItemVisual(ImVec2 origin, float width, float height, float previewSide, std::string_view icon,
                         std::string_view name, std::string_view kind, ImTextureRef image,
                         bool selected, bool hovered, bool missing, bool dirty, bool readOnly);
}
