#include "OpticalPreparationCache.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace NexusEngine {
    namespace {
        // 浮動小数の NaN や符号付きゼロも描画データと同じビット列として比較する。
        bool EqualFloat(float a, float b) noexcept {
            return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
        }

        template<size_t N>
        bool EqualFloats(const std::array<float, N>& a, const std::array<float, N>& b) noexcept {
            return std::memcmp(a.data(), b.data(), N * sizeof(float)) == 0;
        }

        bool EqualReference(const ShaderResourceRef& a, const ShaderResourceRef& b) noexcept {
            // ヒープの同じ index へ別の Descriptor が割り当てられた場合も一致させない。
            return a.index == b.index && a.generation == b.generation && a.resourceClass == b.resourceClass;
        }

        bool EqualMaterial(const OpticalSurfaceMaterial& a, const OpticalSurfaceMaterial& b) noexcept {
            return EqualFloats(a.color, b.color) && EqualFloats(a.pbr, b.pbr) &&
                EqualFloats(a.emissiveOcclusion, b.emissiveOcclusion) &&
                EqualFloat(a.optics.reflectivity, b.optics.reflectivity) &&
                EqualFloat(a.optics.transmission, b.optics.transmission) &&
                EqualFloat(a.optics.indexOfRefraction, b.optics.indexOfRefraction) &&
                EqualFloats(a.optics.absorption, b.optics.absorption) &&
                EqualReference(a.texture, b.texture) && EqualReference(a.sampler, b.sampler) &&
                EqualReference(a.normalTexture, b.normalTexture) && EqualReference(a.normalSampler, b.normalSampler) &&
                EqualReference(a.metallicRoughnessTexture, b.metallicRoughnessTexture) &&
                EqualReference(a.metallicRoughnessSampler, b.metallicRoughnessSampler) &&
                EqualReference(a.emissiveTexture, b.emissiveTexture) && EqualReference(a.emissiveSampler, b.emissiveSampler) &&
                EqualReference(a.occlusionTexture, b.occlusionTexture) && EqualReference(a.occlusionSampler, b.occlusionSampler);
        }

        bool EqualOverride(const MaterialOverride& a, const MaterialOverride& b) noexcept {
            if (a.enabled != b.enabled) {
                return false;
            }
            return !a.enabled || (a.slot == b.slot && EqualFloats(a.baseColor, b.baseColor) &&
                EqualFloat(a.metallic, b.metallic) && EqualFloat(a.roughness, b.roughness) &&
                EqualFloat(a.normalScale, b.normalScale) && EqualFloats(a.emissive, b.emissive) &&
                EqualFloat(a.occlusionStrength, b.occlusionStrength));
        }

        bool EqualOptional(const std::optional<float>& a, const std::optional<float>& b) noexcept {
            return a.has_value() == b.has_value() && (!a || EqualFloat(*a, *b));
        }

        template<size_t N>
        bool EqualOptional(const std::optional<std::array<float, N>>& a,
            const std::optional<std::array<float, N>>& b) noexcept {
            return a.has_value() == b.has_value() && (!a || EqualFloats(*a, *b));
        }

        bool EqualSlots(const std::map<uint32_t, DynamicMaterialValues>& cached,
            const std::map<uint32_t, DynamicMaterialValues>* current, bool graph) noexcept {
            if (!current) {
                return cached.empty();
            }
            return std::ranges::equal(cached, *current, [graph](const auto& a, const auto& b) {
                return a.first == b.first && (graph || b.second.graphValues.empty()) &&
                    EqualOptional(a.second.baseColor, b.second.baseColor) &&
                    EqualOptional(a.second.metallic, b.second.metallic) &&
                    EqualOptional(a.second.roughness, b.second.roughness) &&
                    EqualOptional(a.second.normalScale, b.second.normalScale) &&
                    EqualOptional(a.second.occlusionStrength, b.second.occlusionStrength) &&
                    EqualOptional(a.second.emissive, b.second.emissive);
            });
        }

        bool EqualSubmesh(const SubmeshRange& a, const SubmeshRange& b) noexcept {
            // Buffer を共有して同じ世代番号の Mesh でも、材質 Slot の割り当ては変わり得る。
            return a.firstIndex == b.firstIndex && a.indexCount == b.indexCount &&
                a.vertexOffset == b.vertexOffset && a.materialSlot == b.materialSlot;
        }

        bool CanRetain(const OpticalPreparationDrawView& input) noexcept {
            const auto& object = input.draw;
            const auto& geom = object.geometry;
            // 純スキンは既存の変形頂点バッファを更新できる。モーフは通常構築へ送る。
            const bool hasSkin = geom.deformation.jointCount || !geom.jointPalette.empty();
            const bool validSkin = geom.deformationSource && geom.deformation.jointCount &&
                geom.jointPalette.size() == geom.deformation.jointCount;
            const auto& dynamic = object.dynamicMaterial;
            // Graph専用値は毎フレームのGraph入力を参照する。PBR上書きは従来の再構築経路へ送る。
            const bool dynamicSurface = dynamic && (!object.graph.program || dynamic->baseColor ||
                dynamic->metallic || dynamic->roughness || dynamic->normalScale || dynamic->occlusionStrength ||
                dynamic->emissive);
            if (!input.geometryGeneration || input.submeshes.empty() ||
                (hasSkin ? !validSkin : geom.deformationSource != nullptr) ||
                geom.deformation.targetCount || geom.deformation.weightCount ||
                !geom.morphWeights.empty() || dynamicSurface) {
                return false;
            }
            return object.graph.program || !object.slotMaterialOverrides || std::ranges::all_of(*object.slotMaterialOverrides,
                [](const auto& entry) { return entry.second.graphValues.empty(); });
        }
    }

    void OpticalPreparationCache::Configure(uint32_t frames) {
        Invalidate();
        ready_.assign(frames, 0u);
        pending_.assign(frames, 0u);
        statistics_ = {};
    }

    void OpticalPreparationCache::Invalidate() noexcept {
        valid_ = false;
        expectedDraws_ = 0;
        slotOverrideCount_ = 0;
        instanceBytes_ = 0;
        hitTableBytes_ = 0;
        hasAlpha_ = false;
        draws_.clear();
        materials_.clear();
        submeshes_.clear();
        std::ranges::fill(ready_, uint8_t{0});
        std::ranges::fill(pending_, uint8_t{0});
    }

    void OpticalPreparationCache::InvalidateSlot(uint32_t frame) noexcept {
        if (frame < ready_.size()) {
            ready_[frame] = pending_[frame] = 0;
        }
    }

    bool OpticalPreparationCache::MatchesMaterials(size_t draws, std::span<const OpticalSurfaceMaterial> mats) const noexcept {
        return valid_ && draws == draws_.size() && std::ranges::equal(materials_, mats, EqualMaterial);
    }

    bool OpticalPreparationCache::MatchesDraw(size_t i, const OpticalPreparationDrawView& input) const noexcept {
        return MatchesSurface(i, input) && EqualFloats(draws_[i].world, input.draw.geometry.world.elements);
    }

    // DXR に渡す 3x4 以外の列は変換の差分更新で再現できないため、ここで照合する。
    bool OpticalPreparationCache::MatchesSurface(size_t i, const OpticalPreparationDrawView& input) const noexcept {
        if (!valid_ || i >= draws_.size() || !CanRetain(input)) {
            return false;
        }
        const auto& a = draws_[i];
        const auto& b = input.draw;
        const auto& geom = b.geometry;
        if (a.geometryGeneration != input.geometryGeneration || a.instanceId != geom.instanceId ||
            a.skinned != !geom.jointPalette.empty() || a.hasGraph != (b.graph.program != nullptr) ||
            a.materialBegin != b.materialBegin || a.alphaMaterialSlot != geom.materialSlot ||
            a.alphaBlend != geom.alphaBlend || a.assetUnlit != b.assetUnlit ||
            a.submeshCount != input.submeshes.size() || !EqualFloat(a.world[3], geom.world.elements[3]) ||
            !EqualFloat(a.world[7], geom.world.elements[7]) || !EqualFloat(a.world[11], geom.world.elements[11]) ||
            !EqualFloat(a.world[15], geom.world.elements[15]) ||
            !EqualFloats(a.tint, b.tint) || !EqualFloats(a.uv, b.uvTransform) ||
            !EqualFloats(a.assetProjection, b.assetProjection) || !EqualFloats(a.projection, b.textureProjection) ||
            !EqualFloat(a.alphaCutoff, geom.alphaCutoff) || !EqualOverride(a.material, b.material) ||
            !EqualOverride(a.asset, b.assetSurface) || !EqualSlots(a.slotOverrides, b.slotMaterialOverrides, a.hasGraph)) {
            return false;
        }
        return std::ranges::equal(std::span<const SubmeshRange>{submeshes_}.subspan(a.firstSubmesh, a.submeshCount),
            input.submeshes, EqualSubmesh);
    }

    bool OpticalPreparationCache::CanCaptureDraw(const OpticalPreparationDrawView& current) noexcept {
        return CanRetain(current);
    }

    size_t OpticalPreparationCache::FirstSubmesh(size_t drawIndex) const noexcept {
        return draws_[drawIndex].firstSubmesh;
    }

    void OpticalPreparationCache::BeginSnapshot(size_t draws, std::span<const OpticalSurfaceMaterial> mats) {
        Invalidate();
        // 診断用の常駐メモリを制限する。超えたときは通常経路を変更しない。
        if (!draws || draws > 65'536 || mats.size() > 16'384) {
            return;
        }
        draws_.reserve(draws);
        materials_.assign(mats.begin(), mats.end());
        expectedDraws_ = draws;
    }

    bool OpticalPreparationCache::AppendDraw(const OpticalPreparationDrawView& input) {
        if (draws_.size() >= expectedDraws_ || !CanRetain(input) || input.submeshes.size() > 262'144 - submeshes_.size()) {
            return false;
        }
        const auto& b = input.draw;
        const auto& geom = b.geometry;
        const size_t slotCount = b.slotMaterialOverrides ? b.slotMaterialOverrides->size() : 0;
        if (slotCount > 64 || slotCount > 131'072 - slotOverrideCount_) {
            return false;
        }
        slotOverrideCount_ += slotCount;
        auto& a = draws_.emplace_back();
        a.geometryGeneration = input.geometryGeneration;
        a.instanceId = geom.instanceId;
        a.firstSubmesh = submeshes_.size();
        a.submeshCount = input.submeshes.size();
        a.world = geom.world.elements;
        a.tint = b.tint;
        a.uv = b.uvTransform;
        a.assetProjection = b.assetProjection;
        a.projection = b.textureProjection;
        a.material = b.material;
        a.asset = b.assetSurface;
        a.materialBegin = b.materialBegin;
        a.alphaMaterialSlot = geom.materialSlot;
        a.alphaCutoff = geom.alphaCutoff;
        a.alphaBlend = geom.alphaBlend;
        a.assetUnlit = b.assetUnlit;
        a.skinned = !geom.jointPalette.empty();
        a.hasGraph = b.graph.program != nullptr;
        if (b.slotMaterialOverrides) {
            for (const auto& [slot, values] : *b.slotMaterialOverrides) {
                a.slotOverrides.emplace(slot, DynamicMaterialValues{values.baseColor, values.metallic,
                    values.roughness, values.normalScale, values.occlusionStrength, values.emissive});
            }
        }
        submeshes_.insert(submeshes_.end(), input.submeshes.begin(), input.submeshes.end());
        return true;
    }

    void OpticalPreparationCache::Seal(bool hasAlpha, size_t instanceBytes, uint64_t hitTableBytes) noexcept {
        valid_ = expectedDraws_ && draws_.size() == expectedDraws_ && instanceBytes && hitTableBytes;
        hasAlpha_ = hasAlpha;
        instanceBytes_ = instanceBytes;
        hitTableBytes_ = hitTableBytes;
    }

    bool OpticalPreparationCache::SlotReady(uint32_t frame) const noexcept {
        return valid_ && frame < ready_.size() && ready_[frame] != 0;
    }

    void OpticalPreparationCache::RecordReady(uint32_t frame) noexcept {
        if (valid_ && frame < pending_.size()) {
            pending_[frame] = 1;
        }
    }

    void OpticalPreparationCache::CompleteRecording(uint32_t frame, bool submitted) noexcept {
        if (frame >= pending_.size()) {
            return;
        }
        if (!submitted) {
            ready_[frame] = 0;
        } else if (pending_[frame] && valid_) {
            ready_[frame] = 1;
        }
        pending_[frame] = 0;
    }

    bool OpticalPreparationCache::HasAlpha() const noexcept {
        return hasAlpha_;
    }

    size_t OpticalPreparationCache::InstanceBytes() const noexcept {
        return instanceBytes_;
    }

    uint64_t OpticalPreparationCache::HitTableBytes() const noexcept {
        return hitTableBytes_;
    }

    void OpticalPreparationCache::RecordStatistics(bool reused, bool rebuilt, double milliseconds) noexcept {
        ++statistics_.checked;
        statistics_.reused += reused ? 1 : 0;
        statistics_.rebuilt += rebuilt ? 1 : 0;
        statistics_.bypassed += !reused && !rebuilt ? 1 : 0;
        statistics_.lastCpuMilliseconds = milliseconds;
    }

    const OpticalPreparationStatistics& OpticalPreparationCache::GetStatistics() const noexcept {
        return statistics_;
    }
}
