#pragma once
#include "ModelAssetData.h"
#include "AnimationAsset.h"
#include "ModelAssetReference.h"
#include "PrimitiveShape.h"
#include "Foundation/Error/Result.h"
#include "Graphics/Material/MaterialAsset.h"
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <functional>
#include <optional>
#include <future>
#include <mutex>
#include <tuple>

namespace NexusEngine {
struct PrimitiveRenderItem;
struct AnimationClipDocument;
/*-----------------------------------------------------------------------------------------
 * ModelAssetLibrary
 * - 相対Asset参照をCPUモデルへ解決し、材質Variantを一つのUpload snapshotへ統合する
 * - GPU資源やEditorの選択・履歴は保持しない
 *---------------------------------------------------------------------------------------*/
class ModelAssetLibrary final {
public:
    /** モデルの描画範囲と、個別アセットからバインド済みクリップへの対応。 */
    struct Range {
        uint32_t begin = 0, end = 0, materialBegin = 0, animationBegin = 0, animationCount = 0;
        std::map<std::string, uint32_t> animationAssets;
        std::vector<std::string> nodePaths; //< maskを当該モデルのnode範囲へ安全に解決する
        uint32_t meshBegin = 0;
        std::shared_ptr<const ResolvedSubmeshMaterials> resolvedSubmeshes;
        void ResolveAnimation(PrimitiveRenderItem& item) const;
    };
    /** 時刻や重みを含めず、実際に準備が必要な資源だけを要求する。 */
    struct Request {
        PrimitiveShape shape;
        std::string mesh, texture;
        std::string animationAsset, blendAnimationAsset;
        std::vector<std::string> layers;
        std::string materialAsset, materialSlotName;
        MaterialTextureMaps textureMaps;
        uint32_t textureMapsSlot = UINT32_MAX;
        uint32_t baseTextureSlot = UINT32_MAX;
        SubmeshMaterials submeshMaterials;
        static Request FromItem(const PrimitiveRenderItem& item);
        bool operator==(const Request&) const = default;
    };
    ModelAssetLibrary(std::filesystem::path root, const ModelAssetData& initial);
    using ReloadStartup = std::function<Result<ModelAssetData>()>;
    ModelAssetLibrary(std::shared_ptr<ModelAssetData> initial, std::filesystem::path root, ReloadStartup reloadStartup = {},
                      std::filesystem::path engineContent = {});
    /** \brief Root内の既存ファイルへ正規化する。外部やsymlink脱出を拒否する */
    Result<std::string> Reference(const std::filesystem::path& path) const;
    /** \brief 対応形式を検証し共有CPU cacheへロードする。未完了なら待つためWorkerから呼ぶ。 */
    Result<const ModelAssetData*> Model(const std::string& reference);
    /** .nxanimまたはmodel#animation/clip名を個別アセットとして取得する。Worker用。 */
    Result<std::shared_ptr<const AnimationAsset>> Animation(const std::string& reference);
    void InvalidateAnimations();
    void InvalidateContent();
    void SetMaterialDrafts(std::shared_ptr<const MaterialDrafts> drafts);
    bool UsesMaterialDrafts(const std::shared_ptr<const MaterialDrafts>& drafts) const;
    Result<void> PreviewAnimation(const std::string& reference, const AnimationClipDocument& definition);
    /** モデルと必要なアニメーションアセットをまとめて準備する。 */
    Result<Range> Resolve(const Request& request);
    /** 読み込みや完了待ちを発生させず、共有CPUキャッシュだけを参照する。 */
    static std::string PrimitiveReference(PrimitiveShape shape);
    const ModelAssetData* FindModel(const std::string& reference) const;
    /** 描画済みsnapshotに存在する範囲だけを返す。未準備のアセットはnullopt。 */
    std::optional<Range> FindRange(PrimitiveShape shape, const std::string& mesh, const std::string& texture, uint32_t textureSlot = UINT32_MAX) const;
    /** \brief 非同期準備済みの値のみを描画項目へ適用し、描画スレッドからのI/Oを防ぐ。 */
    bool ApplyMaterial(PrimitiveRenderItem& item) const;
    std::optional<Range> FindRange(const PrimitiveRenderItem& item) const;
    Result<const std::vector<uint8_t>*> Texture(const std::string& reference);
    /** \brief MeshとBase Color画像の組から統合Node範囲を返す */
    Result<Range> Resolve(const std::string& mesh, const std::string& texture, uint32_t textureSlot = UINT32_MAX);
    /** Built-in shapes share the normal material/upload path and source cache. */
    Result<Range> Resolve(PrimitiveShape shape, const std::string& mesh, const std::string& texture, uint32_t textureSlot = UINT32_MAX);
    /** Call before resolving any frame ranges. Unused upload variants are released.
     * Source models stay cached until the last library copy is destroyed. */
    void Retain(std::span<const Request> requests);
    /** 空の描画Entityを除いた要求集合が、現在のGPUアセット集合と同じか確認する。 */
    bool MatchesRequests(std::span<const Request> requests) const;
    bool PollMaterialSources();
    void ReloadMaterialSources();
    const ModelAssetData& Snapshot() const { return *aggregate_; }
    std::shared_ptr<const ModelAssetData> SharedSnapshot() const { return aggregate_; }
    size_t Revision() const { return revision_; }
    /** \brief Engine Contentは配布済みIDを使い、Install先の絶対パスを保存しない。 */
    Result<std::string> TextureReference(const std::filesystem::path& path) const;
    const auto& Root() const { return root_; }
private:
    std::filesystem::path root_; //< 正規化Assetルート
    std::filesystem::path engineContent_; //< 実行環境から渡される読み取り専用ルート
    std::shared_ptr<ModelAssetData> aggregate_; //< Published snapshots share storage; changes use copy-on-write
    using ModelResult = Result<std::shared_ptr<const ModelAssetData>>;
    struct SourceCache {
        std::mutex mutex;
        std::map<std::string, std::shared_future<ModelResult>> models;
    };
    // Main view, thumbnails and cancelled preparations share completed and in-flight loads.
    std::shared_ptr<SourceCache> sources_ = std::make_shared<SourceCache>();
    Result<const ModelAssetData*> CachedModel(const std::string& key, const ReloadStartup& load);
    std::map<std::string, std::vector<uint8_t>> textures_; //< Decode検証済み画像
    const std::string& EffectiveTexture(const Request& request) const;
    std::optional<uint32_t> MaterialSlot(PrimitiveShape shape, const std::string& mesh, const std::string& name) const;
    uint32_t TextureSlot(const Request& request) const;
    const MaterialTextureMaps& EffectiveTextureMaps(const Request& request) const;
    uint32_t TextureMapsSlot(const Request& request) const;
    std::shared_ptr<const MaterialDrafts> materialDrafts_;
    std::map<std::string, ResolvedMaterialAsset> materials_; //< 準備済み共有パラメータ。GPU世代の公開と同時に切り替える
    std::map<std::filesystem::path, std::filesystem::file_time_type> materialSources_;
    std::map<std::string, uint64_t> textureIds_; //< 同じ画像を複数材質へ割り当てる際の共有識別子
    using RangeKey = std::tuple<std::string, std::string, uint32_t, MaterialTextureMaps, uint32_t, SubmeshMaterials>;
    Result<Range> ResolveVariant(const RangeKey& key);
    std::map<RangeKey, Range> ranges_; //< 永続参照から実行時範囲への対応
    size_t revision_ = 1; //< Monotonic even when a replacement has the same number of variants
    std::map<std::string, std::shared_ptr<const AnimationAsset>> animations_;
    std::map<std::string, std::shared_ptr<const AnimationAsset>> animationOverrides_;
    ReloadStartup reloadStartup_; //< Allows the synthetic startup source to be evicted too
};
}
