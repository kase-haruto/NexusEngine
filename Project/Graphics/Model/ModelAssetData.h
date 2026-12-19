#pragma once

// c++
#include <cstdint>
#include <array>
#include <string>
#include <vector>
#include <atomic>

// engine
#include "Foundation/Math/Matrix4x4.h"
#include "Graphics/Model/ModelAnimation.h"
#include "Graphics/Resource/IndexBuffer.h"
#include "Graphics/Resource/MeshResource.h"
#include "Graphics/Resource/SamplerDesc.h"
#include "Graphics/Material/OpticalMaterial.h"

namespace NexusEngine {
	/** 不変なCPUアセットの世代識別子。ペイロードを書き換える際は対応するIDも更新する。 */
	inline uint64_t NextModelResourceIdentity() noexcept {
		static std::atomic<uint64_t> next{1};
		return next.fetch_add(1, std::memory_order_relaxed);
	}
	/** Static model pipelineへ渡す共通頂点形式。Loaderごとの差をGPU境界へ持ち込まない。 */
	struct ModelVertex {
		float position[3] = {};
		float normal[3] = { 0.0f, 1.0f, 0.0f };
		float texcoord[2] = {};
		float color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		float jointIndices[4] = {};
		float jointWeights[4] = {};
		float tangent[4] = {}; // xyz tangent, w handedness; zero means derive from UVs.
        float lightmapUV[2] = {}; //< 自動生成する専用UV。材質UVとは独立
	};

	/** Loaderが生成するGPU upload前の1 Mesh分CPU data。 */
    struct MorphVertexDelta {
        float position[3]{}, normal[3]{}, tangent[3]{};
    };
	struct MeshAssetData {
		static constexpr uint32_t kNoSkin = UINT32_MAX;

		std::vector<uint8_t> vertexData;
		uint32_t vertexStride = 0;
		std::vector<uint8_t> indexData;
		IndexFormat indexFormat = IndexFormat::UInt16;
		std::vector<SubmeshRange> submeshes;
		uint32_t skinIndex = kNoSkin;
        uint32_t morphTargetCount = 0;
        std::vector<MorphVertexDelta> morphDeltas; //< target順、各target内は元のvertex順。Z反転済み
		uint64_t resourceId = NextModelResourceIdentity(); //< 統合時の参照番号変更では維持し、頂点・Index・描画範囲の変更時は再採番する
	};

	/** glTF等のLoaderが生成するCPU側Material。画像はGPU upload前のencoded byte列で保持する。 */
	struct ModelMaterialAssetData {
		std::string name;
		std::array<float, 4> baseColorFactor = { 1.0f, 1.0f, 1.0f, 1.0f };
		std::vector<uint8_t> baseColorImageData;
		SamplerDesc sampler;
		OpticalMaterial optics; //< Raster/RTで共有する鏡面と透過の値
		float metallicFactor = 0.0f;
		float roughnessFactor = 1.0f;
		float normalScale = 1.0f;
		std::vector<uint8_t> metallicRoughnessImageData, normalImageData;
		SamplerDesc metallicRoughnessSampler, normalSampler;
		std::array<float, 3> emissiveFactor {}; //< Linear HDR emission
		float occlusionStrength = 1;
		std::vector<uint8_t> emissiveImageData, occlusionImageData;
		SamplerDesc emissiveSampler, occlusionSampler;
        uint8_t textureChannels = 6; //< Metallic/Roughness/OcclusionのRGBA選択
		// 画像ペイロードを書き換える際は対応するIDを更新する。材質係数の変更では維持する。
		uint64_t baseColorImageId = NextModelResourceIdentity(), normalImageId = NextModelResourceIdentity();
		uint64_t metallicRoughnessImageId = NextModelResourceIdentity(), emissiveImageId = NextModelResourceIdentity();
		uint64_t occlusionImageId = NextModelResourceIdentity();
		float alphaCutoff = -1.0f; //< glTF MASK のみ有効。負値なら既存の不透明描画を維持する。
	};

	/** Model hierarchy上のNode。Meshを持たないTransform Nodeも許可する。 */
	struct ModelNodeAssetData {
		static constexpr uint32_t kNoParent = UINT32_MAX;

		std::string name;
		uint32_t parentIndex = kNoParent;
		ModelNodeTransform localTransform;
		std::vector<uint32_t> meshIndices;
        std::vector<float> morphWeights; //< node指定優先、なければmesh既定値、未指定は0
	};

	/*-----------------------------------------------------------------------------------------
	 * ModelAssetData
	 * - File LoaderとGPU Resource生成を分離するCPU側中間表現
	 * - 1 Model内の複数MeshとNode hierarchyを保持する
	 *---------------------------------------------------------------------------------------*/
	struct ModelAssetData {
		std::vector<MeshAssetData> meshes;
		std::vector<ModelNodeAssetData> nodes;
		std::vector<AnimationClip> animations;
		std::vector<ModelSkin> skins;
		std::vector<ModelMaterialAssetData> materials;
	};
} // namespace NexusEngine
