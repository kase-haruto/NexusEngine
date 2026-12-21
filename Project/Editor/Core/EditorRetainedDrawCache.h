#pragma once

#include "Graphics/Renderer/RenderScene.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace NexusEngine {
    // Keeps only ApplyMaterial/FindRange output. Frame transforms, UVs, selection, lights and
    // renderer visibility (including light-space casters) remain authoritative every frame.
    class EditorRetainedDrawCache final {
        struct Entry;

    public:
        class HitToken final {
        public:
            [[nodiscard]] explicit operator bool() const noexcept;

        private:
            friend class EditorRetainedDrawCache;
            const Entry* entry_ = nullptr;
        };

        struct Input {
            PrimitiveShape shape;
            uint32_t nodeIndex, textureSlot, mapsSlot;
            float projectionSize;
            std::string mesh, texture, material, materialSlot;
            MaterialTextureMaps maps;
            SubmeshMaterials submeshes;
            MaterialSlotValues named;
        };

        struct Statistics {
            size_t examined = 0, dirty = 0, reused = 0, resolved = 0, bypassed = 0, skipped = 0, fallback = 0;
            double priorItemsMs = 0, extractionMs = 0, requestsMs = 0, prepareAssetsMs = 0;
            double selectionMs = 0, resolveMs = 0, totalMs = 0;
        };

        [[nodiscard]] static bool Eligible(const PrimitiveRenderItem& item, bool runtimeSource,
            bool resolvedOutput = false) noexcept {
            return item.sourceObject.IsValid() && !runtimeSource && !item.animation && !item.dynamicMaterial &&
                (resolvedOutput || !item.graphProgram) && std::isfinite(item.textureProjection[0]);
        }

        [[nodiscard]] static Input Capture(const PrimitiveRenderItem& item) {
            return {item.shape, item.nodeIndex, item.assetTextureSlot, item.assetTextureMapsSlot, item.textureProjection[0],
                item.meshAsset, item.baseColorTexture, item.materialAsset, item.materialSlotName, item.assetTextureMaps,
                item.submeshMaterials, item.namedMaterialOverrides};
        }

        void Begin(uint64_t publication) {
            if (publication_ != publication || frame_ == UINT64_MAX) {
                Clear();
                publication_ = publication;
            }
            ++frame_;
        }

        void Clear() noexcept {
            entries_.clear();
            frame_ = 0;
            publication_ = 0;
        }

        [[nodiscard]] bool TryApply(PrimitiveRenderItem& item, bool runtimeSource) {
            if (!Eligible(item, runtimeSource)) return false;
            const auto found = entries_.find(item.sourceObject.value);
            if (found == entries_.end() || !Matches(found->second.input, item)) return false;
            found->second.payload.Apply(item);
            found->second.lastSeen = frame_;
            return true;
        }

        // トークンはキャッシュを変更する前に、取得元のキャッシュでのみ消費する。
        [[nodiscard]] HitToken TryApplyReadOnly(PrimitiveRenderItem& item, bool runtimeSource) const;
        void MarkHit(HitToken hit) noexcept;

        void Remember(Input input, const PrimitiveRenderItem& resolved, bool runtimeSource) {
            // グラフは公開済みの不変CPUデータを保持する。コンパイル完了やPSO選択は毎フレーム描画側が扱う。
            // 範囲や材質ソースは同じ公開世代に限って有効で、未解決・失敗結果は登録しない。
            if (frame_ == 0 || !Eligible(resolved, runtimeSource, true) || resolved.nodeEnd <= resolved.nodeBegin) return;
            entries_.insert_or_assign(resolved.sourceObject.value,
                Entry{std::move(input), Payload::Capture(resolved), frame_});
        }

        void End() {
            std::erase_if(entries_, [&](const auto& row) { return row.second.lastSeen != frame_; });
        }

    private:
        [[nodiscard]] static bool Matches(const Input& key, const PrimitiveRenderItem& item) {
            if (!(key.shape == item.shape && key.nodeIndex == item.nodeIndex && key.textureSlot == item.assetTextureSlot &&
                key.mapsSlot == item.assetTextureMapsSlot && key.projectionSize == item.textureProjection[0] &&
                key.mesh == item.meshAsset && key.texture == item.baseColorTexture && key.material == item.materialAsset &&
                key.materialSlot == item.materialSlotName && key.maps == item.assetTextureMaps &&
                key.submeshes == item.submeshMaterials && key.named == item.namedMaterialOverrides)) {
                return false;
            }
            // GPUには符号付きゼロを含む保存パラメータを渡す。通常の値比較後に浮動小数点の表現も照合する。
            for (size_t slot = 0; slot < key.named.size(); ++slot) {
                const auto& saved = key.named[slot].second.graphValues;
                const auto& current = item.namedMaterialOverrides[slot].second.graphValues;
                for (size_t index = 0; index < saved.size(); ++index) {
                    const auto sameBits = std::visit([&](const auto& previous) {
                        using Value = std::decay_t<decltype(previous)>;
                        const auto& next = std::get<Value>(current[index].second);
                        if constexpr (std::is_same_v<Value, float>) {
                            return std::bit_cast<uint32_t>(previous) == std::bit_cast<uint32_t>(next);
                        } else if constexpr (std::is_same_v<Value, bool> || std::is_same_v<Value, std::string>) {
                            return true;
                        } else {
                            return std::memcmp(previous.data(), next.data(), previous.size() * sizeof(float)) == 0;
                        }
                    }, saved[index].second);
                    if (!sameBits) {
                        return false;
                    }
                }
            }
            return true;
        }

        struct Payload {
            uint32_t begin, end, node, meshBegin, materialBegin, textureSlot, mapsSlot;
            std::shared_ptr<const ResolvedSubmeshMaterials> submeshes;
            std::shared_ptr<const MaterialGraphProgram> graphProgram;
            std::string texture;
            MaterialTextureMaps maps;
            MaterialOverride surface;
            std::array<float, 4> projection;
            float alphaCutoff;
            bool unlit, alphaBlend;
            std::map<uint32_t, DynamicMaterialValues> overrides;

            [[nodiscard]] static Payload Capture(const PrimitiveRenderItem& item) {
                return {item.nodeBegin, item.nodeEnd, item.nodeIndex, item.meshBegin, item.materialBegin,
                    item.assetTextureSlot, item.assetTextureMapsSlot, item.resolvedSubmeshes, item.graphProgram,
                    item.baseColorTexture, item.assetTextureMaps, item.assetSurface, item.assetProjection,
                    item.assetAlphaCutoff, item.assetUnlit, item.assetAlphaBlend, item.slotMaterialOverrides};
            }

            void Apply(PrimitiveRenderItem& item) const {
                item.nodeBegin = begin;
                item.nodeEnd = end;
                item.nodeIndex = node;
                item.meshBegin = meshBegin;
                item.materialBegin = materialBegin;
                item.assetTextureSlot = textureSlot;
                item.assetTextureMapsSlot = mapsSlot;
                item.resolvedSubmeshes = submeshes;
                item.graphProgram = graphProgram;
                if (item.baseColorTexture != texture) item.baseColorTexture = texture;
                if (item.assetTextureMaps != maps) item.assetTextureMaps = maps;
                item.assetSurface = surface;
                item.assetProjection = projection;
                item.assetAlphaCutoff = alphaCutoff;
                item.assetUnlit = unlit;
                item.assetAlphaBlend = alphaBlend;
                item.slotMaterialOverrides = overrides;
            }
        };

        struct Entry { Input input; Payload payload; uint64_t lastSeen; };
        std::unordered_map<uint64_t, Entry> entries_;
        uint64_t frame_ = 0;
        uint64_t publication_ = 0;
    };
}
