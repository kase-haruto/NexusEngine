#include "LevelDocument.h"
#include "Prefab.h"

namespace NexusEngine {
Result<void> LevelDocument::Create(std::optional<std::string> name) {
    auto level = std::make_unique<Level>(name.value_or("New Level"), reflection_);
    auto result = level->LoadEmpty();
    if(!result) return result;
    level_ = std::move(level); filePath_.reset(); return {};
}
Result<void> LevelDocument::Open(const std::filesystem::path& path, const std::filesystem::path& assets) {
    auto level = std::make_unique<Level>("Level", reflection_);
    auto result = path.extension() == ".nxprefab"
        ? (assets.empty() ? PrefabSerializer::Load(path, *level) : PrefabSerializer::LoadResolved(path, *level, assets))
        : level->Load(path);
    if(!result) return result;
    level_ = std::move(level); filePath_ = path; return {};
}
Result<void> LevelDocument::Save() {
    // 名前から保存先を再生成するとSaveAs後も別ファイルへ保存されるため禁止する。
    if(!filePath_) return std::unexpected(Error(ErrorCategory::Scene, 90, "Save As is required."));
    return SaveAs(*filePath_);
}
Result<void> LevelDocument::SaveAs(const std::filesystem::path& path) {
    if(!level_ || path.empty()) return std::unexpected(Error(ErrorCategory::Scene, 91, "No level or empty save path."));
    const bool prefab = path.extension() == ".nxprefab";
    const bool sourcePrefab = filePath_ && filePath_->extension() == ".nxprefab";
    if(prefab != sourcePrefab) {
        return std::unexpected(Error(ErrorCategory::Scene, 91, "Save As requires the current document type."));
    }
    auto result = prefab ? PrefabSerializer::SaveDocument(path, *level_, filePath_ == path) : level_->Save(path);
    if(result) filePath_ = path;
    return result;
}
}
