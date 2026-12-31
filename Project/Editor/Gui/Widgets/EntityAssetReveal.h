#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace NexusEngine {
class ContentBrowserServices;
struct PrimitiveRenderComponent;
struct ModelAssetData;
struct EditorContext;

namespace UI {
/** Entityの現在の割当から解決する保存先。既存GUIDを読むだけで発行しない。 */
struct EntityAssetLocation {
    std::string labelKey, reference, slot;
    std::filesystem::path file;
    bool verifiedUsage = true;
};
std::vector<EntityAssetLocation> EntityAssetLocations(const ContentBrowserServices& browser,
    const PrimitiveRenderComponent& render, const ModelAssetData* source);
bool RequestAssetReveal(ContentBrowserServices& browser, const std::filesystem::path& file);
/** Detailsの現在の表示対象だけを使い、選択や履歴に書き込まない。 */
void DrawEntityAssetReveal(const EditorContext& context, const PrimitiveRenderComponent& render);
}
}
