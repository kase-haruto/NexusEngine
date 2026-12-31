#pragma once

#include "EditorWorkspace.h"
#include "Editor/Services/ProjectThumbnailService.h"
#include "Editor/Services/SelectedModelPreviewFreshness.h"
#include "Core/Framework/FrameworkUpdateClient.h"
#include "Editor/Gui/Core/GuiContext.h"
#include "Editor/ImGui/ImGuiRenderer.h"
#include "EditorSession.h"
#include "EditorRetainedDrawCache.h"
#include "EditorRetainedAssetRequests.h"
#include "Runtime/Application/ApplicationPaths.h"
#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Model/ModelInstance.h"
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Renderer/PrimitiveRenderer.h"
#include "Runtime/Rendering/RenderSceneExtractor.h"
#include <set>
#include <chrono>
#include <future>
#include <vector>
#include "Graphics/Resource/WicImageDecoder.h"

namespace NexusEngine {
	class ShadowSystem;
	class OpticalSystem;
	class PrimitiveRenderer;
	/*-----------------------------------------------------------------------------------------
	 * EditorApplication
	 * - Editor UIの構築とImGui描画基盤の接続を担当する
	 * - Win32/DX12固有処理はImGuiRendererへ委譲する
	 *---------------------------------------------------------------------------------------*/
	class EditorApplication final : public IGraphicsRenderExtension, public IFrameworkUpdateClient {

	public:
		/** \brief 現在のProject情報。所有する不変snapshotへの非所有参照 */
		const ProjectContext* Project() const noexcept { return paths_.project.get(); }
		/** \brief ホストが選択したGame型を編集・Playへ接続する */
		explicit EditorApplication(ReflectionRegistration reflection = {}, ApplicationPaths paths = {},
		                           ModelAssetLibrary::ReloadStartup startup = {})
		    : paths_(std::move(paths)), startupLoader_(std::move(startup)), session_(reflection) {}
		/** \brief GPU初期化前に指定LevelとCPUアセットを準備する。旧参照のLoaderはホストが提供する */
		[[nodiscard]] Result<void> CreateScene(const std::filesystem::path& assetDirectory,
		                                      const std::filesystem::path& startupLevel = {});
		[[nodiscard]] const ModelAssetData& GetModelAsset() const noexcept { return *modelAsset_; }
		[[nodiscard]] const ModelInstance&	GetModelPose() const noexcept { return modelPose_; }

		void ShowGui();
		/** \brief 初期化前に追加Panel/Commandの登録処理を接続する */
		void AddEditorExtension(std::function<void(EditorWorkspace&)> extension) { editorExtensions_.push_back(std::move(extension)); }
		/** \brief Play開始時にGame側の共通System構成を生成する。再生中の変更は拒否する */
		[[nodiscard]] bool SetGameLevelSetup(GameLevelSetup setup) { return session_.SetGameLevelSetup(std::move(setup)); }
        /** \brief Native ModuleのlifecycleはPlayのGameRuntimeへ委譲する */
        [[nodiscard]] bool SetNativeGameModule(NativeGameModuleSettings settings) { return session_.SetNativeGameModule(std::move(settings)); }
        /** \brief DLLはPlayのGameRuntimeが所有し、Editorは設定だけを渡す */
        [[nodiscard]] bool SetNativeGameModules(std::vector<NativeGameModuleSettings> settings) { return session_.SetNativeGameModules(std::move(settings)); }
        void SetFrameInput(const InputFrame& input) override { frameInput_ = input; }
        /** \brief Managed bootstrapの起動・停止はPlay用GameRuntimeへ委譲する */
        [[nodiscard]] bool SetCSharpRuntime(CSharpRuntimeSettings settings) { return session_.SetCSharpRuntime(std::move(settings)); }
		/** \brief 既存Renderer診断画面を必要時だけ描く */
		/** \brief Application所有Rendererの設定窓口を非所有接続する */
		void SetShadowSystem(ShadowSystem* shadows) noexcept {
			shadows_ = shadows;
		}
		void SetOpticalSystem(OpticalSystem* optics) noexcept {
			optics_ = optics;
		}
		void SetMaterialRenderer(PrimitiveRenderer* renderer) noexcept {
			materialRenderer_ = renderer;
		}

		/**
		 * @brief 初期化
		 * @param context
		 * @return 失敗した場合の原因
		 */
		[[nodiscard]] Result<void> Initialize(const GraphicsRenderExtensionContext& context) override;
		/**
		 * @brief 開始フレーム
		 */
		void BeginFrame() override;
		/** \brief Editorが所有するRuntime Levelを更新する */
		[[nodiscard]] Result<void>		 Update(float deltaTime) override;
        void SetFrameTiming(float frame, float update, float render) noexcept override;
		[[nodiscard]] Result<void>		 PrepareRender(uint32_t width, uint32_t height) override;
		[[nodiscard]] const RenderScene& GetRenderScene() const noexcept { return renderScene_; }
		/**
		 * @brief commandListに記録する
		 * @param context
		 */
		void Record(GraphicsContext& context) override;
        void AfterSubmit() override;
		/**
		 * @brief 停止
		 */
		void Shutdown() noexcept override;
		/**
		 * @brief  Win32 Window MessageをImGuiへ転送する
		 * @param window
		 * @param message
		 * @param wParam
		 * @param lParam
		 * @return
		 */
		[[nodiscard]] bool HandleWindowMessage(
			void*	  window,
			uint32_t  message,
			uintptr_t wParam,
			intptr_t  lParam) noexcept;

	private:
		friend class EditorStartup;
		friend class EditorRenderPreparation;
		friend class EditorPreviewExtraction;
		friend class EditorRendererDiagnostics;

        ProjectThumbnailService projectThumbnail_; //< 保存と終了に連動するPreview処理
		ApplicationPaths paths_; //< ホストが選択したGame / Engineのルート
        InputFrame frameInput_; //< Platform値の借用コピー。Editorのfocus判定後だけPlayへ渡す
		ModelAssetLibrary::ReloadStartup startupLoader_; //< 旧Level互換用。具体的なSample処理はホストから注入する
		struct PreparedAssets {
			std::unique_ptr<ModelAssetLibrary> library;
			std::shared_ptr<const ModelAssetData> asset;
			ModelInstance pose;
			std::unique_ptr<PrimitiveRenderer> renderer, preview;
            std::string previewError; //< 専用プレビューだけに影響する読み込みエラー
			double loadMilliseconds = 0, rendererMilliseconds = 0;
			~PreparedAssets() {
				if(preview) preview->Shutdown();
				if(renderer) renderer->Shutdown();
			}
		};
		Result<void> PrepareAssets(std::vector<ModelAssetLibrary::Request> required,
            std::vector<ModelAssetLibrary::Request> previewRequests, EditorRetainedAssetRequests::Snapshot canonicalRequired = {});
		Result<void> PrepareCameraPreview(bool requested);
		void FinishAssetPreparation() noexcept;
		ImTextureRef RequestAssetPreview(const std::string& key, const std::string& reference, bool texture, int node,
            const std::filesystem::path& prefab = {});
		std::future<Result<std::unique_ptr<PreparedAssets>>> assetBuild_; //< 同時実行は1件。旧資源を描画しながら準備する
		std::stop_source assetBuildCancellation_;
		std::future<Result<std::unique_ptr<PreparedAssets>>> previewBuild_; //< カメラ表示の開始時も同期ロードしない
		size_t buildingPreviewAssetRevision_ = 0;
		std::vector<ModelAssetLibrary::Request> requestedAssets_;
        std::shared_ptr<const MaterialDrafts> requestedMaterialDrafts_;
		size_t assetRequestRevision_ = 0, buildingAssetRevision_ = 0, resolvedAssetRequestRevision_ = 0, failedAssetRequestRevision_ = 0;
        std::chrono::steady_clock::time_point nextMaterialSourcePoll_;
        bool reloadMaterialSources_ = false;
        struct MaterialThumbnailJob {
            std::string key, reference;
            std::chrono::steady_clock::time_point started;
            size_t slot;
            size_t generation;
            bool capturePending = false;
            std::filesystem::path selectedModel; //< Non-empty only for an explicit selected-model capture.
            uint64_t token = 0;
            bool graphCapture = false;
            bool captureTimedOut = false;
            std::chrono::steady_clock::time_point nextGraphWarmup;
        };
        struct MaterialThumbnailSlot {
            std::string key;
            std::chrono::steady_clock::time_point lastUse;
        };
        std::array<MaterialThumbnailSlot, 64> materialThumbnailSlots_;
        size_t materialThumbnailGeneration_ = 0;
        uint64_t nextMaterialThumbnailToken_ = 0;
        bool materialThumbnailNeedsRefresh_ = false;
        bool previewGraphTexturesNeedRetire_ = false;
        SelectedModelPreviewFreshness selectedModelPreviewFreshness_;
        std::optional<ModelAssetLibrary::Request> retainedThumbnailRequest_;
        ImTextureRef RequestMaterialThumbnail(const std::string& key, const std::string& reference,
            const std::filesystem::path& selectedModel = {});
        std::optional<MaterialThumbnailJob> materialThumbnailJob_;
        std::chrono::steady_clock::time_point nextMaterialThumbnail_;
		std::future<Result<DecodedImage>> thumbnailBuild_; //< サムネイルの生成もUIスレッドを使わない
		std::string thumbnailBuildKey_;
        size_t thumbnailGeneration_ = 0, thumbnailBuildGeneration_ = 0;
        std::chrono::steady_clock::time_point nextAssetThumbnail_;
		std::set<std::string> failedThumbnails_;
		/** \brief 起動と再構成で共通のWorkspaceを組み立てる。
		 * \param dpiScale 初期のDPI倍率。
		 * \return Workspaceの構築結果。
		 */
		[[nodiscard]] Result<void> CreateWorkspace(float dpiScale);
		ReflectionValue CaptureReinstancing();
		void ReleaseReinstancing() noexcept;
		void RestoreReinstancing(const ReflectionValue& snapshot);
		size_t sceneGeneration_ = 0;
                std::unique_ptr<ModelAssetLibrary> modelLibrary_;   //< CPU Sourceと材質Variantの所有者
                std::unique_ptr<PrimitiveRenderer>
                    cameraPreviewRenderer_; //< プレビュー専用GPU資源。GraphicsSystem停止まで保持する
                RenderScene cameraPreviewScene_;
                struct PreviewState {
                    size_t previewAssetRevision_ = 0;
                    size_t animationStudioRevision_ = 0, animationSavedRevision_ = 0;
                    size_t rigSavedRevision_ = 0;
                    bool animationPreviewWasActive_ = false;
                    bool previewInitializationFailed_ = false;
                } previewState_;
                uint64_t renderAssetPublication_ = 1; //< Incremented only when a prepared library is installed.
                EditorRetainedPreparationMode retainedPreparationMode_;
                EditorRetainedDrawCache retainedDrawCache_;
                EditorRetainedAssetRequests retainedAssetRequests_;
                EditorAssetRequestUnion retainedAssetUnion_;
                std::vector<PrimitiveRenderItem> retainedPriorPrimitives_;
                std::vector<uint64_t> retainedSelectionIds_;
                std::vector<uint8_t> retainedRuntimeSources_;
                const void* retainedEditorScene_ = nullptr; //< Identity guard only; never dereferenced.
                size_t retainedSessionGeneration_ = 0;
                uint64_t retainedPlayEpoch_ = 0;
                uint64_t renderPreparationObservation_ = 0;
                size_t uploadedAssetRevision_ = 1;              //< GPUへ反映済みsnapshot
                std::set<std::string> reportedAssetErrors_;     //< 同じ欠損参照による毎Frameのログ連打を防ぐ
                std::array<char, 1024> environmentPath_{};      //< Editor入力。RendererはScene設定だけを参照する
                std::array<char, 1024> bakedPath_{};            //< ベイク成果物の入力パス。GPU参照は保持しない
                GraphicsSystem *graphicsSystem_ = nullptr;      //< Non-owning post-process controls.
                ShadowSystem *shadows_ = nullptr;               //< Runtime設定/診断のみ参照する。ImGuiはEditor内に限定
                OpticalSystem *optics_ = nullptr;               //< Optical Passの設定のみを編集する非所有参照
                PrimitiveRenderer *materialRenderer_ = nullptr; //< 光学Materialの設定窓口、非所有

                ImGuiRenderer imguiRenderer_;		   //< imgui描画
		UI::Context	  guiContext_;			   //< gui
		bool		  showDemoWindow_ = false; //< ImGui Demo Windowの表示フラグ

		EditorSession		 session_;	   //< 編集Worldと選択状態を所有する
		RenderSceneExtractor extractor_;   //< Runtimeから描画snapshotへの境界
		RenderScene			 renderScene_; //< Rendererへの値snapshot。EditorApplicationと同寿命

		// panels
		std::unique_ptr<EditorWorkspace> workspace_; //< PanelとEditorサービスの組立
		std::vector<std::function<void(EditorWorkspace&)>> editorExtensions_; //< Workspace初期化時に一度呼ぶ機能登録
		std::optional<ModelInstance> editPose_; //< 再生中だけ保持する編集時のAnimation状態

		// demo用モデル描画
		std::shared_ptr<const ModelAssetData> modelAsset_; //< Libraryと共有するCPU snapshot。modelPose_より長く生存する
		ModelInstance  modelPose_;									  //< GPUを参照しないScene固有のAnimation再生状態
	};
} // namespace NexusEngine
