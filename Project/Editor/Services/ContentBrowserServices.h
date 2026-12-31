#pragma once
#include "ContentLibrary.h"
#include "ContentIndex.h"
#include "ContentDependencyGraph.h"
#include "AssetDocumentRegistry.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Foundation/Math/Vector3.h"
#include <map>
#include "ThirdParty/imgui/imgui.h"

namespace NexusEngine {
class TypeRegistry;
struct MaterialInspectorDocument;
// 作成時は確定したファイルパスを渡し、作成可否は親フォルダで判定する。
struct ContentAssetCreator {
    std::string labelKey, icon, extension;
    std::function<Result<void>(const std::filesystem::path&)> execute;
    std::function<bool(const std::filesystem::path&)> enabled;
};
struct ContentBrowserRoot {
    std::string id, label, icon;
    AssetCatalog *catalog = nullptr;
    bool readOnly = false, source = false, engine = false, plugin = false;
    std::shared_ptr<AssetCatalog> owner;
    std::shared_ptr<ContentIndex> index;
    size_t observedRevision = 0;
};
struct ContentImportOrigin {
    std::filesystem::path source;
    std::string hash;
    bool dependencies = true;
};
enum class ContentInspectorMode { Metadata, Dependencies, References };
/*-----------------------------------------------------------------------------------------
 * ContentBrowserServices
 * - Workspace共有のRoot / Library / Document / Metadataを保持する
 * - 移動先・検索・選択範囲はBrowser側に置き、複数windowの状態を混ぜない
 *---------------------------------------------------------------------------------------*/
    // カメラと形状は文書ごとに保持し、GPUへの要求は表示中の一件だけに限定する。
struct MaterialPreviewState {
    int materialPreviewShape = 0;
    std::string materialPreviewModel;
    int materialPreviewChannel = 0;
    float materialPreviewDistance = 1.f; //< モデルのフレーミング距離に対する倍率
    float materialPreviewYaw = 0.f, materialPreviewPitch = 0.f;
    Vector3 materialPreviewPan{}; //< モデル径を単位とする注視点オフセット
    float materialPreviewScale = 1.f;
    std::array<float, 3> materialPreviewPosition {}, materialPreviewRotation {};
    std::array<float, 3> materialPreviewCameraPosition {}, materialPreviewCameraRotation {};
    std::array<float, 3> materialPreviewLight {-.4f, .65f, -.8f};
    float materialPreviewLightIntensity = 3.f, materialPreviewExposure = 0.f, materialPreviewAmbient = 1.f;
    float materialPreviewTime = 0.f, materialPreviewSpeed = 1.f;
    bool materialPreviewPlaying = false;
};
class ContentBrowserServices final : public MaterialPreviewState {
  public:
    std::map<std::string, std::vector<ContentAssetCreator>> assetCreators; //< 翻訳キーのカテゴリごとに作成callbackを保持する。
    EditorSettingsStore *settings = nullptr; //< Workspaceより短い借用。OriginはUser設定だけへ保存
    std::optional<ContentImportOrigin> Origin(const ContentReference &reference) const;
    Result<void> RememberOrigins(std::span<const std::pair<ContentReference, ContentImportOrigin>> origins);
    std::shared_ptr<size_t> fileRevision = std::make_shared<size_t>(0); //< 全Browser共通のfile Undo/Redo通知
    ContentLibrary library;
    AssetDocumentRegistry documents;
    ContentDependencyGraph dependencies;
    ContentMetadataRequest metadata;
    std::function<void()> showInspector, contentChanged, materialSaved;
    std::map<std::filesystem::path, std::shared_ptr<MaterialInspectorDocument>> materialDocuments;
    std::function<void(const std::filesystem::path&)> openPrefab; //< Workspaceへ独立したPrefab文書のOpenを要求する
    std::function<void()> showBrowser; //< 外部のAsset参照から主Browserを開く
    std::filesystem::path materialEditorFile;
    std::shared_ptr<const MaterialDrafts> appliedMaterialDrafts; //< Workerと共有する変更不能な編集用スナップショット
    void ApplyMaterialDraft(const std::filesystem::path& file, std::optional<std::string> draft);
    // Only the selected inspector may request a one-shot GPU capture. Empty means use the CPU tile.
    enum class SelectedModelPreviewStatus { Pending, Ready, Busy, Failed };
    std::function<ImTextureRef(const std::filesystem::path&)> renderSelectedModelPreview;
    std::filesystem::path selectedModelPreviewTarget;
    SelectedModelPreviewStatus selectedModelPreviewStatus = SelectedModelPreviewStatus::Pending;
    std::string materialPreviewRequest, materialPreviewRendered;
    std::optional<ResolvedMaterialAsset> materialPreviewDraft, materialPreviewBaseline;
    bool retryPreview = false;
    std::string previewFailure;
    std::filesystem::path saveAndClose;
    bool MaterialDirty(const std::filesystem::path& file) const;
    std::map<std::filesystem::path, MaterialPreviewState> previewStates;
    std::optional<std::filesystem::path> revealAsset; //< 主Browserが次の描画で消費する
    std::vector<ContentBrowserRoot> roots;
    std::vector<std::filesystem::path> fileClipboard; //< Browser間で共有するAsset fileの値。Sourceの複製は専用生成器を使う
    bool clipboardCut = false;
    std::string fileClipboardText; //< OS clipboardが別の内容へ変わったら古い切り取りを貼り付けない
    void AddRoot(std::string id, std::string label, std::string icon, AssetCatalog &catalog, bool readOnly = false,
                 bool source = false);
    void AddOwnedRoot(std::string id, std::string label, std::string icon, std::filesystem::path path, bool readOnly,
                      bool source, bool engine, bool plugin);
    std::optional<size_t> RootFor(const std::filesystem::path &file) const;
    Result<ContentReference> Reference(const std::filesystem::path &file);
    Result<std::filesystem::path> Resolve(const ContentReference &reference) const;
    std::vector<ContentGraphRoot> GraphRoots() const;
    void UpdateSourceTypes(const TypeRegistry &types, const std::filesystem::path &sourceRoot);
    /** \brief 登録済みの書込み可能なProjectルートへ材質文書と新IDを作成する。 */
    Result<std::filesystem::path> CreateMaterial(const std::filesystem::path& folder, std::string_view name,
        const std::string& materialTemplate, const std::string& parent = {}, bool exactName = false);
    void Poll();
    void Select(std::vector<std::filesystem::path> files, size_t sceneRevision,
                ContentInspectorMode mode = ContentInspectorMode::Metadata);
    void ClearSelection();
    bool SelectionActive(size_t sceneRevision) const;
    std::span<const std::filesystem::path> Selected() const;
    ContentInspectorMode InspectorMode() const;

  private:
    mutable std::map<std::string, std::pair<std::string, std::optional<ContentImportOrigin>>> origins_;
    std::vector<std::filesystem::path> selection_;
    size_t sceneRevision_ = 0, observedFileRevision_ = 0;
    uint64_t typeGeneration_ = UINT64_MAX;
    ContentInspectorMode mode_ = ContentInspectorMode::Metadata;
};
} // namespace NexusEngine
