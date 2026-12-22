#pragma once
#include "Graphics/Model/DeformationData.h"
#include "Foundation/Reflection/ReflectionMarkers.h"
NEXUS_REFLECT_VALUE(DirectionalLightData, "DirectionalLightData", direction, angularRadius, color, intensity)

#include <array>
#include <cstdint>
#include <span>

#include "Foundation/Math/Matrix4x4.h"
#include "Graphics/Descriptor/ShaderResourceRef.h"
#include "Graphics/Renderer/RenderVisibility.h"

namespace NexusEngine {
	class MeshResource;
	struct MeshAssetData;

	enum class ShadowMode : uint8_t { Auto, RayTracing, ShadowMap };
	enum class ShadowTechnique : uint8_t { Disabled, RayTracing, ShadowMap };
    enum class ShadowFallbackReason : uint8_t {
        None, UnsupportedDevice, RayTracingFailure, AutoAlphaMaterials, UnsupportedAlphaMaterials, NoOpaqueCasters
    };

	/*-----------------------------------------------------------------------------------------
	 * ShadowSettings
	 * - 描画方式と品質のAPI非依存設定を保持する
	 * - GPU Capability判定、Resource所有、Editor表示は担当しない
	 *---------------------------------------------------------------------------------------*/
	struct ShadowSettings {
		ShadowMode mode = ShadowMode::Auto; //< 対応GPUではRT、非対応ではMap
		bool enabled = true; //< falseでは影PassとAS更新を省く
		bool softShadow = false; //< Angular radiusを使った複数Rayを許可する
		uint32_t sampleCount = 1; //< Ray数。高負荷を既定値にしない
		float rayOriginBias = 0.002f; //< World単位の自己交差対策
		float rayTMin = 0.001f; //< Ray開始距離
		float rayTMax = 10000.0f; //< 最大遮蔽検索距離
		float shadowMapBias = 0.001f; //< 正規化Depth比較のBias
		uint32_t shadowMapResolution = 2048; //< Directional Light用Depth解像度
		float shadowMapExtent = 50.0f; //< Light中心からの正射影半幅、World単位
	};

	/** 方向はSurfaceからLightへの単位方向。Scene/Backendいずれの型も保持しない。 */
	struct DirectionalLightData {
		std::array<float, 3> direction { 0.0f, 1.0f, 0.0f }; //< Shadow Ray方向
		float angularRadius = 0.00465f; //< Soft Shadowの円錐半角、radian
		std::array<float, 3> color { 1.0f, 1.0f, 1.0f }; //< 線形RGB
		float intensity = 0.75f; //< 直接光強度
	};

	/*-----------------------------------------------------------------------------------------
	 * ShadowDrawItem
	 * - Raster影とASへ同じGeometry/Transformを渡す描画snapshot
	 * - Meshとpaletteは記録終了まで有効な非所有参照。Scene/Entityは保持しない
	 * - Geometry lifetimeのGPU保証はBackendがResource参照を取得して担当する
	 *---------------------------------------------------------------------------------------*/
	struct ShadowDrawItem {
		const MeshResource* mesh = nullptr; //< 共有Mesh Geometry
		Matrix4x4 world; //< InstanceのLocal->World変換
		std::span<const Matrix4x4> jointPalette; //< 空ならスキン変形なし
		uint64_t instanceId = 0; //< 上位識別方式を公開しない描画Instance識別値
        DeformationData deformation; //< Forwardと同じpose/morph snapshot
        const MeshAssetData* deformationSource = nullptr; //< 記録中だけ参照する元頂点とモーフ差分
        uint32_t materialSlot = UINT32_MAX; //< 変更対象の統合Slot。その他は不透明として描く
        uint32_t alphaTexture = 0, alphaSampler = 0;
        float alphaCutoff = -1, alphaFactor = 1;
        bool alphaBlend = false;
        std::array<float, 4> uvTransform {1, 1, 0, 0};
        std::array<float, 4> projection {};
        std::span<const float> morphWeights; //< Forwardと同じノードのウェイト
        const class GraphicsPipeline* graphPipeline = nullptr;
        const struct PrimitiveDrawData* graphConstants = nullptr;
        bool cameraVisible = true; // Receiver surface only; never exclude a caster because of this flag.
        RenderBounds casterBounds; // Valid only when conservative light-space culling is allowed.
	};

    struct ShadowVisibilityStatistics {
        uint64_t meshCandidates = 0, meshesRejected = 0, drawCommands = 0, submittedTriangles = 0;
    };

	struct ShadowStatistics {
		ShadowTechnique technique = ShadowTechnique::Disabled; //< 現在記録に使用する方式
		uint32_t blasCount = 0; //< キャッシュ中のBLAS数
		uint32_t tlasInstanceCount = 0; //< 今回のTLAS Instance数
		uint64_t blasBuildCount = 0; //< 累積Build数。静的再利用の確認用
		uint64_t tlasBuildCount = 0; //< 累積TLAS再構築数
		uint64_t tlasUpdateCount = 0; //< 累積Transform update数
		bool fallback = false; //< 指定RTを利用できずMapへ切替えた場合true
        ShadowVisibilityStatistics receivers, casters;
        ShadowFallbackReason fallbackReason = ShadowFallbackReason::None;
        bool rayTracingWithMaskedShadowMap = false; //< DXR for opaque; raster cutout contribution preserved.
        bool rayTracingWithNativeAlpha = false; //< MASK visibility evaluated in DXR Any-Hit.
	};
}
