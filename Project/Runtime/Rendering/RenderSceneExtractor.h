#pragma once

// engine
#include "Foundation/Error/Result.h"
#include "Graphics/Renderer/RenderScene.h"

namespace NexusEngine {
	class Scene;

	/*-----------------------------------------------------------------------------------------
	 * RenderSceneExtractor
	 * - Runtime ECSからRenderer向けの値スナップショットを構築する
	 * - Transform更新、Scene所有、GPU Resource生成、描画実行は担当しない
	 *---------------------------------------------------------------------------------------*/
	class RenderSceneExtractor final {
	public:
		/**
		 * \brief 更新済みSceneから1 frame分の描画入力を抽出する
		 * \param scene 抽出元Scene。Componentの値は変更しない
		 * \param aspectRatio 描画Viewportの幅÷高さ
		 * \return 描画スナップショット。不正なCamera設定の場合はエラー
		 * \note 呼び出し前にTransformSystem::Updateを完了しておく必要がある
		 */
		[[nodiscard]] Result<RenderScene> Extract(Scene& scene, float aspectRatio) const;
        // ゲームと同じ規則で主カメラを解決する。描画物やカメラ効果は抽出しない。
        [[nodiscard]] Result<std::optional<RenderCamera>> ExtractPrimaryCamera(Scene& scene, float aspectRatio) const;
		/** \brief 呼出側のsnapshot容量を再利用して抽出する。失敗時は結果を描画しないこと */
		// 編集用の視点を使う場合はゲーム用カメラの選定を省略できる。
		[[nodiscard]] Result<void> ExtractInto(Scene& scene, float aspectRatio, RenderScene& output, bool includePrimaryCamera = true) const;
        // Optional per-primitive runtime provenance for Editor-only retained material resolution.
        [[nodiscard]] Result<void> ExtractInto(Scene& scene, float aspectRatio, RenderScene& output,
            bool includePrimaryCamera, std::vector<uint8_t>* primitiveRuntimeSources) const;
        // Optional allocation reuse for both editor frame buffers; all logical output is regenerated.
        [[nodiscard]] Result<void> ExtractInto(Scene& scene, float aspectRatio, RenderScene& output,
            bool includePrimaryCamera, std::vector<uint8_t>* primitiveRuntimeSources, bool reusePrimitiveStorage) const;
        // Candidate for explicit, same-binary differential measurement. Existing entry points retain their behavior.
        [[nodiscard]] Result<void> ExtractInto(Scene& scene, float aspectRatio, RenderScene& output,
            bool includePrimaryCamera, std::vector<uint8_t>* primitiveRuntimeSources, bool reusePrimitiveStorage,
            bool hoistOptionalReads) const;
	};

} // namespace NexusEngine
