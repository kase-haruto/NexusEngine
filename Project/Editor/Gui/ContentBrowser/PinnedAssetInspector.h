#pragma once
#include <filesystem>
#include <span>

namespace NexusEngine {
struct EditorContext;
class ContentMetadataRequest;
enum class ContentInspectorMode;
namespace UI {
/** 固定Assetを通常のInspector描画へ渡す。Browser選択/metadata/モードは変更しない。 */
bool DrawPinnedContentAssetInspector(const EditorContext& context, std::span<const std::filesystem::path> files,
    ContentInspectorMode& mode, ContentMetadataRequest& metadata);
}
}
