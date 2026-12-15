#pragma once
#include <variant>
#include "Foundation/Reflection/ReflectionMarkers.h"
NEXUS_REFLECT_VALUE(MaterialOverride, "MaterialOverride", enabled, slot, baseColor, metallic, roughness, normalScale, emissive, occlusionStrength)
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>
#include <utility>
#include <string>
#include <string_view>

namespace NexusEngine {
/*-----------------------------------------------------------------------------------------
 * MaterialOverride
 * - 共有モデルを変更せず、描画Instanceの一つの材質Slotへ適用するCPU設定
 * - Runtime保存とRaster/DXRが同じ値を共有し、GPU資源は所有しない
 *---------------------------------------------------------------------------------------*/
struct MaterialOverride {
    bool enabled = false; //< falseではインポートした全パラメータを維持する
    int slot = 0; //< Sourceモデル内の材質Slot。統合モデルのindexとは独立
    std::array<float, 4> baseColor {1, 1, 1, 1}; //< 線形RGBA
    float metallic = 0; //< 金属率、0〜1
    float roughness = 1; //< 粗さ、0〜1
    float normalScale = 1; //< 継承する法線Mapの強度
    std::array<float, 3> emissive {}; //< 線形HDR発光色
    float occlusionStrength = 1; //< 継承するAO Mapの強度、0〜1
    /** \brief Reflectionおよび保存時に同じ有限値・範囲検証を使う */
    bool IsValid() const {
        if(slot < 0 || !std::isfinite(metallic) || metallic < 0 || metallic > 1 ||
            !std::isfinite(roughness) || roughness < 0 || roughness > 1 ||
            !std::isfinite(normalScale) ||
            !std::isfinite(occlusionStrength) || occlusionStrength < 0 || occlusionStrength > 1) return false;
        for(float f : baseColor) if(!std::isfinite(f) || f < 0 || f > 1) return false;
        for(float f : emissive) if(!std::isfinite(f) || f < 0) return false;
        return true;
    }
    /** \brief Source Slotと統合描画Slotをoffsetで対応付ける */
    bool AppliesTo(uint32_t resolvedSlot, uint32_t materialBegin) const {
        return enabled && resolvedSlot >= materialBegin && resolvedSlot - materialBegin == static_cast<uint32_t>(slot);
    }
    /** \brief RasterとDXRのCPU描画値へ同じOverrideを適用する */
    void Apply(std::array<float, 4>& color, std::array<float, 4>& pbr, std::array<float, 4>& emission) const {
        color = baseColor; pbr = {metallic, roughness, normalScale, 0};
        emission = {emissive[0], emissive[1], emissive[2], occlusionStrength};
    }
};
// Runtimeと保存済みSlotで共有する。各値は下位マテリアルの対応パラメータだけを上書きする。
using DynamicGraphValue = std::variant<float, std::array<float, 4>, bool, std::array<float, 2>, std::array<float, 3>, std::string>;
struct DynamicMaterialValues {
    std::optional<std::array<float, 4>> baseColor;
    std::optional<float> metallic, roughness, normalScale, occlusionStrength;
    std::optional<std::array<float, 3>> emissive;
    std::vector<std::pair<std::string, DynamicGraphValue>> graphValues;
    bool operator==(const DynamicMaterialValues&) const = default;
    bool IsValid() const;
    void Apply(std::array<float, 4>& color, std::array<float, 4>& pbr, std::array<float, 4>& emission) const;
};
// 統合時の配置に依存しない元モデルのMesh番号と描画範囲番号。
using SubmeshKey = std::pair<uint32_t, uint32_t>;
// ECSの再配置時に例外を発生させず、キー順に保つことで同じ組合せをGPU側で共有する。
using SubmeshMaterials = std::vector<std::pair<SubmeshKey, std::string>>;
std::string SerializeSubmeshMaterials(const SubmeshMaterials& materials);
std::optional<SubmeshMaterials> ParseSubmeshMaterials(std::string_view source);

using MaterialSlotValues = std::vector<std::pair<std::string, DynamicMaterialValues>>;
void MergeMaterialValues(DynamicMaterialValues& target, const DynamicMaterialValues& source);
std::string SerializeMaterialSlots(const MaterialSlotValues& slots);
std::optional<MaterialSlotValues> ParseMaterialSlots(std::string_view source);
}
