#pragma once
#include "Editor/Services/SelectionService.h"
#include "Editor/Services/ContentMetadata.h"
#include "Runtime/Scene/EntityId.h"
#include <filesystem>
#include <span>
#include <vector>

namespace NexusEngine {
struct EditorContext;
class Level;
class Scene;
class PropertyEditService;
class ContentBrowserServices;
enum class ContentInspectorMode;
enum class InspectorPinKind { None, Entities, Assets };

/** Detailsの一時的な編集対象。Workspaceの選択へ書き戻さず、寿命に不整合があれば解除する。 */
class InspectorPinState final {
public:
    InspectorPinState();
    InspectorPinKind Kind() const noexcept;
    bool CanCapture(const EditorContext& context, bool assetDisplayed) const;
    bool Capture(const EditorContext& context, bool assetDisplayed);
    bool Validate(const EditorContext& context);
    void Clear();
    SelectionService& Selection() noexcept;
    std::span<const std::filesystem::path> Files() const noexcept;
    ContentInspectorMode& Mode() noexcept;
    ContentMetadataRequest& Metadata() noexcept;
private:
    struct FileStamp {
        std::string rootId, identity;
        std::filesystem::path root, canonical;
        std::filesystem::file_time_type modified;
        std::uintmax_t bytes = 0;
        size_t revision = 0;
    };
    InspectorPinKind kind_ = InspectorPinKind::None;
    size_t generation_ = 0;
    uint64_t playEpoch_ = 0, typeGeneration_ = 0;
    Level* level_ = nullptr; //< 比較用。所有・dereferenceしない
    Scene* runtimeScene_ = nullptr; //< Play中のScene交換は編集候補cloneと区別して解除
    PropertyEditService* runtimeProperties_ = nullptr;
    ContentBrowserServices* browser_ = nullptr;
    SelectionService selection_;
    std::vector<EntityId> locals_;
    std::vector<std::filesystem::path> files_;
    std::vector<FileStamp> stamps_;
    ContentMetadataRequest metadata_;
    ContentInspectorMode mode_;
};
/** Workspace選択にしか対応していない命令を、固定対象と不一致なら停止する。 */
bool InspectorMatchesWorkspaceSelection(const EditorContext& context);
}
