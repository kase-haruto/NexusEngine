#pragma once

#include "Graphics/RayTracing/OpticalSystem.h"
#include "Graphics/Resource/MeshResource.h"
#include <cstddef>
#include <vector>

namespace NexusEngine {
    struct OpticalPreparationDrawView {
        const OpticalDrawItem& draw;
        uint64_t geometryGeneration;
        std::span<const SubmeshRange> submeshes;
    };

    struct OpticalPreparationStatistics {
        uint64_t checked = 0;
        uint64_t reused = 0;
        uint64_t rebuilt = 0;
        uint64_t bypassed = 0;
        double lastCpuMilliseconds = 0;
    };

    // 一つの静的入力スナップショットと、提出済みの各フレームスロットだけを追跡する。
    // 参照先の Scene／Material を保持しないため、再配置や別 View の寿命には依存しない。
    class OpticalPreparationCache final {
    public:
        void Configure(uint32_t frames);
        void Invalidate() noexcept;
        void InvalidateSlot(uint32_t frame) noexcept;
        bool MatchesMaterials(size_t draws, std::span<const OpticalSurfaceMaterial> current) const noexcept;
        bool MatchesDraw(size_t index, const OpticalPreparationDrawView& current) const noexcept;

        // 材質・形状が一致しても、各スロットの TLAS と姿勢の照合は別途必要。
        bool MatchesSurface(size_t index, const OpticalPreparationDrawView& current) const noexcept;
        static bool CanCaptureDraw(const OpticalPreparationDrawView& current) noexcept;
        size_t FirstSubmesh(size_t drawIndex) const noexcept;
        void BeginSnapshot(size_t draws, std::span<const OpticalSurfaceMaterial> materials);
        bool AppendDraw(const OpticalPreparationDrawView& current);
        void Seal(bool hasAlpha, size_t instanceBytes, uint64_t hitTableBytes) noexcept;

        bool SlotReady(uint32_t frame) const noexcept;
        void RecordReady(uint32_t frame) noexcept;
        void CompleteRecording(uint32_t frame, bool submitted) noexcept;
        bool HasAlpha() const noexcept;
        size_t InstanceBytes() const noexcept;
        uint64_t HitTableBytes() const noexcept;
        void RecordStatistics(bool reused, bool rebuilt, double milliseconds) noexcept;
        const OpticalPreparationStatistics& GetStatistics() const noexcept;

    private:
        struct DrawKey {
            uint64_t geometryGeneration = 0;
            uint64_t instanceId = 0;
            size_t firstSubmesh = 0, submeshCount = 0;
            std::array<float, 16> world{};
            std::array<float, 4> tint{}, uv{}, assetProjection{}, projection{};
            MaterialOverride material, asset;
            std::map<uint32_t, DynamicMaterialValues> slotOverrides;
            uint32_t materialBegin = 0, alphaMaterialSlot = 0;
            float alphaCutoff = 0;
            bool alphaBlend = false, assetUnlit = false;
            bool skinned = false; //< 既存の末尾パディング内に保持
            bool hasGraph = false;
        };

        static_assert(sizeof(DrawKey) ==
            (offsetof(DrawKey, assetUnlit) + sizeof(bool) + alignof(DrawKey) - 1) /
            alignof(DrawKey) * alignof(DrawKey));

        std::vector<OpticalSurfaceMaterial> materials_;
        std::vector<DrawKey> draws_;
        std::vector<SubmeshRange> submeshes_;
        std::vector<uint8_t> ready_, pending_;
        size_t expectedDraws_ = 0;
        size_t slotOverrideCount_ = 0;
        size_t instanceBytes_ = 0;
        uint64_t hitTableBytes_ = 0;
        bool valid_ = false;
        bool hasAlpha_ = false;
        OpticalPreparationStatistics statistics_;
    };
}
