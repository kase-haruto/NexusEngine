#include "EditorApplicationParts.h"
#include "Foundation/Logging/Logger.h"
#include "ThirdParty/imgui/imgui.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Foundation/Reflection/ReinstancingService.h"
#include <cmath>

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorApplication::CreateScene(const std::filesystem::path &assetDirectory,
                                                    const std::filesystem::path &startupLevel) {
        return EditorStartup::CreateScene(*this, assetDirectory, startupLevel);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::ShowGui() {
        if (workspace_) {
            workspace_->Draw(&frameInput_);
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorApplication::Initialize(const GraphicsRenderExtensionContext &context) {
        return EditorStartup::Initialize(*this, context);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorApplication::CreateWorkspace(float dpiScale) {
        return EditorStartup::BuildWorkspace(*this, dpiScale);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorApplication::Update(const float deltaTime) {
        if(workspace_) {
            auto& documents = workspace_->Documents();
            projectThumbnail_.ObserveSave(documents.SaveRevision());
            if(documents.SavePreviewPending() && projectThumbnail_.ReadyToSwitchScene()) {
                documents.CompleteSavePreview();
            }
            if(projectThumbnail_.ReadyToExit(documents.ExitRequested())) {
                PostQuitMessage(0);
            }
        }
        // Platform入力は編集Worldへ渡さない。Game View外では保持キーも解除する。
        auto input = frameInput_;
        const auto previous = session_.GetPlayLevel() ? session_.GetPlayLevel()->Input() : InputFrame{};
        const bool accepts = workspace_ && !workspace_->ViewportEditor().IsObservingPlay() &&
                             workspace_->Viewport().AcceptsGameInput(input) &&
                             ImGui::GetCurrentContext() && !ImGui::GetIO().WantTextInput;
        if (!accepts) {
            input = previous;
            input.ClearTransitions();
            input.LoseFocus();
            // 非focus時もhot-plugは追跡し、Editor操作中のbutton/analogだけを遮断する。
            input.gamepads = frameInput_.gamepads;
        } else
            input = workspace_->Viewport().GameInput(input);
        for (size_t slot = 0; slot < input.gamepads.size(); ++slot)
            input.gamepads[slot].Gate(previous.gamepads[slot], accepts);
        input.deltaSeconds = deltaTime;
        session_.SetFrameInput(input);
        if (session_.IsPlaying() && !editPose_)
            editPose_ = modelPose_;
        if (!session_.IsPlaying() && editPose_) {
            modelPose_ = std::move(*editPose_);
            editPose_.reset();
        }
        auto *preview = session_.GetPreviewLevel();
        if (preview == nullptr)
            return {};
        // Transform解決より前にSceneの動きを適用する。同じframeを複数回描画しても時刻は進まない。
        if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
            return session_.UpdatePreview(deltaTime);
        return session_.UpdatePreview(deltaTime);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::SetFrameTiming(float frame, float update, float render) noexcept {
        if (workspace_) workspace_->ViewportEditor().RecordFrameTiming(frame, update, render);
    }

    Result<void> EditorApplication::PrepareRender(const uint32_t width, const uint32_t height) {
        auto prepared = EditorRenderPreparation::Prepare(*this, width, height);
        if (!prepared || !workspace_) return prepared;

        const auto& settings = workspace_->EditorPreferences();
        const auto applyCpuOptimizations = [&](PrimitiveRenderer* renderer) {
            if (!renderer) return;
            auto options = renderer->GetCpuOptimizationSettings();
            if (options.cacheShadowCbvAddresses == settings.experimentalShadowDrawConstantVaReuse &&
                options.reuseOpaqueMeshBindings == settings.experimentalMeshletBindingReuse) return;
            options.cacheShadowCbvAddresses = settings.experimentalShadowDrawConstantVaReuse;
            options.reuseOpaqueMeshBindings = settings.experimentalMeshletBindingReuse;
            renderer->SetCpuOptimizationSettings(options);
        };
        applyCpuOptimizations(materialRenderer_);
        // Preparation can adopt a new preview renderer. Apply the preferences to it before Graphics renders.
        applyCpuOptimizations(cameraPreviewRenderer_.get());
        return prepared;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::BeginFrame() {
        // フォントサイズと共通StyleはImGuiがframeの寸法を計算する前に反映する。
        if(workspace_) workspace_->PrepareFrame();
        guiContext_.SetTheme(UI::CurrentEditorTheme());
        imguiRenderer_.BeginFrame();
        guiContext_.BeginFrame();
        if(!projectThumbnail_.WaitingForInitialFrame() &&
            (!workspace_ || (!workspace_->Documents().ExitRequested() && !workspace_->Documents().SavePreviewPending()))) {
            ShowGui();
        }
        if(showDemoWindow_) ImGui::ShowDemoWindow(&showDemoWindow_);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::Record(GraphicsContext& context) {
        guiContext_.EndFrame();
        imguiRenderer_.Record(context);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::AfterSubmit() {
        imguiRenderer_.AfterSubmit();
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorApplication::Shutdown() noexcept {
        FinishAssetPreparation();
        ReinstancingService::Get().Unregister(this);
        editPose_.reset();
        if(workspace_) {
            try { workspace_->Shutdown(); }
            catch(...) { NEXUS_LOG_WARNING("Editor", "Failed to persist workspace during shutdown."); }
            workspace_.reset();
        }
        graphicsSystem_ = nullptr;
        guiContext_.Shutdown();
        imguiRenderer_.Shutdown();
        modelPose_.Shutdown();
        renderScene_ = {};
        session_.Close();
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    bool EditorApplication::HandleWindowMessage(
        void* const		window,
        const uint32_t	message,
        const uintptr_t wParam,
        const intptr_t	lParam) noexcept {
        if(message == WM_DPICHANGED && workspace_) workspace_->SetDpiScale(static_cast<float>(HIWORD(wParam)) / 96.0f);
        // Platformの既存購読口でWM_CLOSEを保留し、Menuと同じ保存確認を通す。
        if(message == WM_CLOSE && workspace_) {
            try { workspace_->RequestExit(); }
            catch(...) { NEXUS_LOG_ERROR("Editor", "Failed to prepare editor close request."); }
            return true;
        }
        return imguiRenderer_.HandleWindowMessage(window, message, wParam, lParam);
    }
} // namespace NexusEngine
