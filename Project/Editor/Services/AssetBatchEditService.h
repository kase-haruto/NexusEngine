#pragma once
#include "Foundation/Error/Result.h"
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace NexusEngine {
class ContentBrowserServices;
class EditorHistory;

enum class AssetBatchMode { Rename, AddTag, RemoveTag, ReimportDependencies };
struct AssetBatchOptions {
    AssetBatchMode mode = AssetBatchMode::Rename;
    std::string prefix, suffix, find, replace, tag;
    bool number = false;
    bool dependencies = true;
};
struct AssetBatchRow {
    std::filesystem::path file, root, target, sidecar;
    std::string identity, rootId, before, after, settingKey, beforeLabel, afterLabel, statusKey;
    uintmax_t bytes = 0;
    std::filesystem::file_time_type stamp{};
    bool changed = false;
    bool conflict = false;
};
struct AssetBatchPlan {
    AssetBatchMode mode = AssetBatchMode::Rename;
    std::vector<AssetBatchRow> rows;
    std::filesystem::path settingsUserDirectory, settingsProjectDirectory;
    size_t ChangedCount() const;
    bool HasConflicts() const;
};

/** 一括操作を準備するだけではGUID/ファイル/設定に一切書き込まない。 */
class AssetBatchEditService final {
public:
    static Result<AssetBatchPlan> Prepare(const ContentBrowserServices& services,
        std::span<const std::filesystem::path> files, const AssetBatchOptions& options);
    // 既存ContentMutationServiceに渡す前にpreview対象と衝突を再確認する。
    static Result<std::vector<std::pair<std::filesystem::path, std::filesystem::path>>> RenameMoves(
        const ContentBrowserServices& services, const AssetBatchPlan& plan);
    // タグと実在する再Import設定だけを変更し、各操作を単一Undo/Redoへ記録する。
    static Result<void> Publish(std::shared_ptr<ContentBrowserServices> services,
        const AssetBatchPlan& plan, EditorHistory& history);
};
}
