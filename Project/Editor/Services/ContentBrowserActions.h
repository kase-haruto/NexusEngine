#pragma once
#include "AssetCatalog.h"

namespace NexusEngine {
/*-----------------------------------------------------------------------------------------
 * ContentBrowserActions
 * - UIにOS APIを露出せず、範囲検証したフォルダ作成・Explorer起動を提供する
 * - Asset移動はUUIDを維持する既存AssetCatalog::Renameへ委譲する
 *---------------------------------------------------------------------------------------*/
class ContentBrowserActions final {
  public:
    static Result<void> CreateFolder(AssetCatalog &catalog, const std::filesystem::path &parent, std::string_view name);
    static Result<std::vector<std::filesystem::path>> ChooseImportFiles();
    static Result<void> ShowInExplorer(const std::filesystem::path &file);
    /** Levels内の通常・旧形式ファイルのみ、実際に開く正規pathを返す。他形式はfallbackへ委ねる。 */
    static std::optional<std::filesystem::path> ResolveLevelForOpen(const std::filesystem::path &levelsRoot,
        const std::filesystem::path &file);
};
} // namespace NexusEngine
