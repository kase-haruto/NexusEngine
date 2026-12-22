#pragma once
#include "MaterialOverride.h"
#include "Foundation/Error/Result.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>
#include <variant>
#include <string>
#include <string_view>
#include <span>

namespace NexusEngine {
struct MaterialTextureMaps {
    std::array<std::string, 4> references;
    uint8_t channels = 6; //< Metallic=B、Roughness=G、AO=R。2bitずつ保持する
    auto operator<=>(const MaterialTextureMaps&) const = default;
};
extern const std::array<const char*, 4> kMaterialTextureKeys;
struct MaterialGraphOperation {
    std::string_view name;
    unsigned pinCount;
};
std::span<const MaterialGraphOperation> MaterialGraphOperations();
enum class GraphResourceKind { None, Texture, Sampler };
bool IsGraphSamplerPreset(std::string_view preset);

struct MaterialGraphProgram {
    std::string assetReference;
    std::vector<std::pair<std::filesystem::path, std::filesystem::file_time_type>> externalSources;
    std::string pixelSource;
    std::string dynamicSwitchSource;
    std::vector<uint8_t> cookedPixel;
    std::vector<uint8_t> cookedDynamicSwitch;
    std::vector<std::array<float, 4>> parameters;
    std::vector<std::string> parameterIds;
    std::vector<size_t> parameterTypes;
    struct ResourceParameter {
        size_t index;
        GraphResourceKind kind;
        std::string reference;
    };
    std::vector<ResourceParameter> resourceParameters;
    std::filesystem::path projectContent, engineContent;
    MaterialOverride inputs;
    uint8_t outputMask = 31;
};
/** GPU資源から独立した、継承を解決した材質パラメータ。 */
struct PublicMaterialValue {
    std::string id, label;
    DynamicGraphValue value;
    GraphResourceKind resourceKind = GraphResourceKind::None;
    std::string referenceName, type, group, unit, description;
    std::optional<float> minimum, maximum; //< 既定値やスクリプト値を制限しない推奨編集範囲。
    int order = 0;
    bool exposeToParameters = true;
    bool exposeToInstance = true;
    bool accessibleFromScript = true;
};
struct ResolvedMaterialAsset {
    std::vector<PublicMaterialValue> publicValues;
    MaterialOverride surface;
    std::shared_ptr<const MaterialGraphProgram> graphProgram;
    bool unlit = false;
    bool alphaBlend = false;
    float alphaCutoff = -1; //< 負値はAlpha Clipを無効にする。
    std::string baseColorTexture;
    MaterialTextureMaps textureMaps;
    float worldTileSize = 0;
    float projectionSharpness = 4;
    bool objectAligned = false;
    std::vector<std::filesystem::path> draftSources; //< 継承元を含むドラフト依存
};
// キーはモデル内の追加Slot。描画フレームの寿命までGraphを保持する。
using ResolvedSubmeshMaterials = std::map<uint32_t, ResolvedMaterialAsset>;
/** Material AssetとInstanceをCPUデータとして読み、親をルート規則に従って解決する。 */
/** 値グラフを型付きのHLSL library exportへ変換する。 */
// Bounded, deterministic UV preview for selected value nodes. Scene and shader-only inputs are rejected.
Result<std::vector<std::array<float, 4>>> PreviewMaterialGraphNode(std::string_view contents,
    int id, unsigned size, const MaterialOverride& inputs = {});
Result<std::string> GenerateMaterialGraphHlsl(std::string_view contents,
    const std::filesystem::path& project = {}, const std::filesystem::path& engine = {}, bool engineScope = false);
Result<std::string> GenerateMaterialGraphPixelHlsl(std::string_view contents,
    const std::filesystem::path& project = {}, const std::filesystem::path& engine = {}, bool engineScope = false,
    bool dynamicSwitches = false);
using MaterialDrafts = std::map<std::filesystem::path, std::string>;
Result<ResolvedMaterialAsset> LoadMaterialAsset(const std::filesystem::path& project,
    const std::filesystem::path& engine, const std::string& reference, const MaterialDrafts* drafts = nullptr);
/** 編集中の内容を同じ解決規則で検証する。元ファイルは書き換えない。 */
Result<ResolvedMaterialAsset> EvaluateMaterialDraft(const std::filesystem::path& project,
    const std::filesystem::path& engine, const std::string& reference, std::string_view contents);
/** Project内に限定し、スキーマ・継承・編集開始時の内容を確認してから原子的に保存する。 */
Result<void> SaveMaterialAsset(const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::filesystem::path& file, std::string_view contents, const std::string* original = nullptr);
}
