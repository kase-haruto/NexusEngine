#pragma once
#include "Editor/Services/AssetBatchEditService.h"
#include <array>
#include <functional>
#include <optional>

namespace NexusEngine {
struct EditorContext;
/** 一つのBrowserの選択snapshotだけを編集するModal。ファイル変更はServiceへ委譲する。 */
class AssetBatchEditDialog final {
public:
    using RenameRequest = std::function<void(std::vector<std::pair<std::filesystem::path, std::filesystem::path>>)>;
    void Open(std::span<const std::filesystem::path> selection, size_t generation);
    void Draw(const EditorContext& context, std::shared_ptr<ContentBrowserServices> services,
        std::span<const std::filesystem::path> currentSelection, const RenameRequest& rename);
private:
    std::vector<std::filesystem::path> selection_;
    std::optional<AssetBatchPlan> plan_;
    size_t generation_ = 0;
    int mode_ = 0;
    std::array<char, 181> prefix_{}, suffix_{}, find_{}, replace_{};
    std::array<char, 129> tag_{};
    bool newPopup_ = false, number_ = false, dependencies_ = true;
    std::string error_;
};
}
