#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include "Foundation/Error/Result.h"
#include "Graphics/Shadow/ShadowTypes.h"

namespace NexusEngine {

	/*-----------------------------------------------------------------------------------------
	 * RayTracingScene
	 * - DX12 Backend内部でBLASキャッシュとFrame別TLAS/Instance/Scratchを所有する
	 * - 静的BLASをGeometry世代で共有し、変形BLASはFrame slotの各Instanceで再利用する
	 * - Scene、Entity、GameObject、Lighting、Shadow方式選択は管理しない
	 * - Frame再利用前のFence待機と終了時GPU idleは接続元GraphicsSystemの責務
	 *---------------------------------------------------------------------------------------*/
	class RayTracingScene final {
	public:
		/** GPUの完了後、Device接続を維持して旧Geometryの所有権だけを解放する。 */
		void ResetGeometry() noexcept;
		/** GPUの完了後、次snapshotで使うBLASだけを残す。 */
		void RetainGeometry(std::span<const uint64_t> generations);
		/** \brief AS生成Deviceと既存Frame slot数を接続する。GPU命令はまだ発行しない */
		[[nodiscard]] Result<void> Initialize(ID3D12Device* device, uint32_t frameCount);
		/**
		 * \brief GeometryからBLASを取得し、描画InstanceのTLASを記録する
		 * \param commands 現在FrameのDirect Command List4
		 * \param frameIndex Fence待機済みのFrame slot
		 * \param instances Sceneに依存しない描画Instance入力
		 * \param hitGroupOffsets Instance別Material ShaderTable offset。空なら共通HitGroup
         * \param forceNonOpaqueInstances MASK専用。空なら従来の全インスタンスの設定を維持。
		 * \return Geometry検証、Resource確保、AS記録の結果
		 * 同一snapshotは再Buildしない。ResourceはGPUが参照する間保持する。
		 */
		[[nodiscard]] Result<void> Update(ID3D12GraphicsCommandList4* commands, uint32_t frameIndex,
			std::span<const ShadowDrawItem> instances, std::span<const uint32_t> hitGroupOffsets = {},
            std::span<const uint8_t> forceNonOpaqueInstances = {});
        // BLAS の形状とヒットグループの順序を検証済みの光学パス専用。
        struct RigidChange {
            size_t index;
            Matrix4x4 world;
        };
        bool MatchesTransform(uint32_t slot, size_t index, const Matrix4x4& world) const noexcept;
        struct SkinChange {
            size_t index;
            const ShadowDrawItem* draw;
        };
        // 共有中の変形 BLAS は、ポーズ分離で頂点アドレスが変わり得るため通常構築へ送る。
        bool CanUpdateSkin(uint32_t slot, size_t index) const noexcept;
        [[nodiscard]] Result<void> UpdateRigid(ID3D12GraphicsCommandList4* commands,
            uint32_t slot, std::span<const RigidChange> changes, std::span<const SkinChange> skins = {});
        struct StaticHitGeometry {
            uint64_t vertices = 0, indices = 0;
            uint32_t firstIndex = 0, vertexOffset = 0, indexStride = 0, vertexStride = 0;
        };
        // No new descriptors: read the same immutable buffers retained by this instance's BLAS.
        [[nodiscard]] static StaticHitGeometry GetStaticHitGeometry(const ShadowDrawItem&) noexcept;
		/** \brief GPU完了後のみ呼ぶ。BLAS/TLAS/Input/Scratchの全所有権を解放する */
		void Shutdown() noexcept;
		/** \brief 現在slotのTLAS GPU VA。空Sceneなら0。上位Rendererには公開しない */
		[[nodiscard]] D3D12_GPU_VIRTUAL_ADDRESS GetTlasAddress(uint32_t frameIndex) const noexcept;
		/** Updateが成功したスロットの、BLASと同じ頂点のGPU VAを返す。 */
		[[nodiscard]] D3D12_GPU_VIRTUAL_ADDRESS GetVertexAddress(uint32_t frameIndex, size_t instance) const noexcept;
		[[nodiscard]] ShadowStatistics GetStatistics() const noexcept;
		/** \brief 未投入Command Listを破棄した場合、記録したBuildを有効扱いしない */
		void InvalidateRecording(uint32_t frameIndex) noexcept;

	private:
		struct Blas {
			Microsoft::WRL::ComPtr<ID3D12Resource> vertices; //< Mesh解放後もGPU Build入力を保つ
			Microsoft::WRL::ComPtr<ID3D12Resource> indices; //< Input Geometryの共有COM所有権
			Microsoft::WRL::ComPtr<ID3D12Resource> result; //< AS専用状態の永続Buffer
			Microsoft::WRL::ComPtr<ID3D12Resource> scratch; //< Build完了まで保持するUAV
			std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometries; //< Submesh単位triangle入力
			std::vector<Matrix4x4> jointPalette; //< 最後にアップロードしたポーズ
			std::vector<float> morphWeights; //< 最後にアップロードしたモーフのウェイト
			uint64_t generation = 0; //< スロット内で変形用資源を再利用する条件
			bool built = false; //< Direct Queueへ記録済み。破棄記録時は無効化する
		};
		struct Frame {
			Microsoft::WRL::ComPtr<ID3D12Resource> result; //< このslotのTLAS
			Microsoft::WRL::ComPtr<ID3D12Resource> scratch; //< Build/Updateの大きい方を確保
			Microsoft::WRL::ComPtr<ID3D12Resource> instances; //< CPU転送先Upload Buffer
			std::vector<D3D12_RAYTRACING_INSTANCE_DESC> previous; //< GPU完了済みslotの比較snapshot
			std::vector<std::shared_ptr<Blas>> deformed; //< このFrame slotのInstance順の変形用資源
			std::vector<std::shared_ptr<Blas>> references; //< TLASが読むBLASの共有所有権
			std::vector<std::shared_ptr<Blas>> pendingBuilds; //< 記録失敗時にbuiltを戻す対象
			std::vector<D3D12_RAYTRACING_INSTANCE_DESC> current; //< capacity再利用する一時入力
			bool built = false; //< 前回のTLAS有効状態
		};
        [[nodiscard]] Result<void> BuildScene(ID3D12GraphicsCommandList4* commands, Frame& frame, bool geometryChanged);
		/** \brief immutable Mesh世代からAS入力を検証・生成する。まだBuild命令は発行しない */
		[[nodiscard]] Result<std::shared_ptr<Blas>> GetOrCreateBlas(const MeshResource& mesh, bool deformed);
		[[nodiscard]] Result<void> WriteDeformedVertices(Blas& blas, const ShadowDrawItem& draw);
		Microsoft::WRL::ComPtr<ID3D12Device5> device_; //< Backend内だけで保持するDXR Device
		std::unordered_map<uint64_t, std::shared_ptr<Blas>> cache_; //< Geometry世代->BLAS
		std::vector<Frame> frames_; //< GraphicsSystemのFrame slotと一対一
		ShadowStatistics statistics_; //< 診断用累積Build/Update count
	};
}
