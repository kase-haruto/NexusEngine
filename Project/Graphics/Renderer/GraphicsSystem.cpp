#include "GraphicsSystem.h"

// c++
#include <string>
#include <utility>

// directx
#include <d3d12.h>
#include <wrl/client.h>

// engine
#include "Foundation/Logging/Logger.h"
#include "Graphics/Core/CommandQueue.h"
#include "Graphics/Descriptor/BindlessDescriptorTable.h"
#include "Graphics/Descriptor/DescriptorManager.h"
#include "Graphics/Descriptor/TransientDescriptorArena.h"
#include "Graphics/Device/GraphicsDevice.h"
#include "Graphics/Presentation/SwapChain.h"
#include "Graphics/Resource/Depthstencil/DepthstencilBuffer.h"
#include "GraphicsContext.h"
#include "GraphicsRenderer.h"
#include "PrimitiveRenderer.h"
#include "Graphics/Sky/SkyRenderer.h"
#include "GraphicsResourceFactory.h"
#include "GraphicsRenderExtension.h"
#include "Graphics/Backend/DirectX12/PostProcess/PostProcessBackend.h"
#include "Graphics/Backend/DirectX12/Viewport/ViewportTarget.h"
#include "Graphics/Backend/DirectX12/Viewport/RenderCaptureService.h"

namespace NexusEngine {
	namespace {
		constexpr int32_t kAlreadyInitialized = 1;
		constexpr int32_t kNotInitialized = 2;
		constexpr int32_t kAllocatorCreationFailed = 3;
		constexpr int32_t kCommandListCreationFailed = 4;
		constexpr int32_t kCommandListCloseFailed = 5;
		constexpr int32_t kAllocatorResetFailed = 6;
		constexpr int32_t kCommandListResetFailed = 7;
	}

	class GraphicsSystem::Impl final {
	public:
		struct FrameContext {
			Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator; //< このBackBuffer用Allocator
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList; //< 描画命令記録先
			uint64_t fenceValue = 0; //< 前回このContextを投入したFence値
		};

		GraphicsDevice device;
		CommandQueue commandQueue;
		DescriptorManager descriptors;
		SwapChain swapChain;
		DepthStencilBuffer depthStencilBuffer;
		BindlessDescriptorTable bindlessDescriptors;
		TransientDescriptorArena transientDescriptors;
		TransientDescriptorArena cameraPreviewDescriptors;
		uint32_t transientDescriptorsPerFrame = 0;
		bool cameraPreviewDescriptorsInitialized = false;
		GraphicsResourceFactory resourceFactory;
		PostProcessBackend postProcess;
        SkyRenderer sky, cameraPreviewSky;
        bool skyInitialized = false, cameraPreviewSkyInitialized = false;
		ViewportTarget viewportTarget; //< GPU idle後にdescriptor allocatorより先に破棄する
        RenderCaptureService capture; //< Queue idle後までReadbackを所有する
        RenderCaptureService cameraPreviewCapture;
        bool cameraPreviewCaptureRequested = false;
        bool cameraPreviewCaptureFailed = false;
        bool captureRequested = false; //< 次のViewport resolveで消費する
        bool captureFailed = false; //< Editorへの完了通知を保持する
		ViewportTarget cameraPreviewTarget;
		DepthStencilBuffer cameraPreviewDepth;
		PostProcessBackend cameraPreviewPost;
		IGraphicsRenderer* cameraPreviewRenderer = nullptr;
		bool cameraPreviewActive = false;
        std::optional<float> cameraPreviewExposure;
		bool viewportEnabled = false; //< ローカルEditorの専用出力経路
		uint32_t viewportWidth = 0, viewportHeight = 0; //< 次frameへ集約するResize要求
		PostProcessSettings postProcessSettings;
        std::vector<ScreenEffect> engineEffects, activeEffects;
		std::vector<FrameContext> frames;
		std::array<float, 4> clearColor = {};
		std::filesystem::path shaderDirectory;
		std::filesystem::path assetDirectory;
		bool enableVSync = true;
		void* nativeWindow = nullptr;
		IGraphicsRenderer* renderer = nullptr;
		IGraphicsRenderExtension* renderExtension = nullptr;
	};

	GraphicsSystem::GraphicsSystem() noexcept = default;
	GraphicsSystem::~GraphicsSystem() noexcept { Shutdown(); }

	void GraphicsSystem::SetVSyncEnabled(const bool enabled) noexcept {
        if (impl_) impl_->enableVSync = enabled;
    }

    bool GraphicsSystem::IsVSyncEnabled() const noexcept {
        return !impl_ || impl_->enableVSync;
    }

    Result<void> GraphicsSystem::WaitForIdle() {
		if(!impl_) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
		return impl_->commandQueue.WaitForIdle();
	}

	GraphicsCapabilities GraphicsSystem::GetCapabilities() const noexcept {
		return impl_ ? impl_->device.GetCapabilities() : GraphicsCapabilities {};
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// Graphicsサブシステムを依存順に初期化する
	/////////////////////////////////////////////////////////////////////////////////////////
	Result<void> GraphicsSystem::Initialize(const WindowSurfaceDesc& surface, const GraphicsSystemDesc& desc) {
		if(!desc.postProcess.IsValid())
			return std::unexpected(Error(ErrorCategory::Graphics, 88, "Invalid post-process settings."));
		// PImplの存在を初期化済み状態として扱い、COMオブジェクトの二重生成を防ぐ。
		if(impl_) {
			return std::unexpected(Error(ErrorCategory::Graphics, kAlreadyInitialized, "GraphicsSystem is already initialized."));
		}

		// 初期化完了まではローカル所有とし、途中失敗時はImplのRAIIで部分初期化状態を破棄する。
		auto implementation = std::make_unique<Impl>();

		// 上位公開設定をDevice専用設定へ変換し、SwapChainやFrame設定をDeviceへ渡さない。
		GraphicsDeviceDesc deviceDesc;
		deviceDesc.enableDebugLayer = desc.enableDebugLayer;
		deviceDesc.enableGpuBasedValidation = desc.enableGpuBasedValidation;
		deviceDesc.enableDred = desc.enableDred;
		deviceDesc.useWarpAdapter = desc.useWarpAdapter;

		// FactoryとDeviceを最初に生成し、後続要素は非所有Device参照だけを受け取る。
		auto result = implementation->device.Initialize(deviceDesc);
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}
		// SwapChain生成にはQueueが必要なので、Deviceの次にDirect QueueとFenceを確立する。
		result = implementation->commandQueue.Initialize(implementation->device.GetDevice());
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}
		result = implementation->descriptors.Initialize(
			implementation->device.GetDevice(), desc.bindlessResourceCapacity,
			desc.rtvDescriptorCapacity, desc.dsvDescriptorCapacity, desc.bindlessSamplerCapacity);
		if(!result) return std::unexpected(std::move(result.error()));

		// ProjectWindowそのものではなく、Frameworkが抽出したSurface情報だけで表示経路を生成する。
		result = implementation->swapChain.Initialize(
			implementation->device.GetFactory(), implementation->device.GetDevice(),
			implementation->commandQueue.GetNativeQueue(), surface.nativeHandle, surface.width, surface.height,
			&implementation->descriptors.RenderTargets(), desc.backBufferCount);
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}

		// BackBufferごとにAllocatorとCommand Listを分離し、別フレームのGPU実行中でも
		// CPUが次の利用可能なFrameContextへ命令を記録できる構造にする。
		// Main Depth BufferはSwapChainと同じ描画サイズで作成し、全BackBufferから共有する。
		// Direct QueueでClear/Drawが順序実行されるため、BackBuffer別のDepth Resourceは必要ない。
		result = implementation->depthStencilBuffer.Initialize(
			implementation->device.GetDevice(),
			&implementation->descriptors.DepthStencils(),
			DepthStencilBufferDesc { surface.width, surface.height, DepthStencilFormat::D32Float });
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}

        const uint32_t backBufferCount = implementation->swapChain.GetBufferCount();
        implementation->frames.resize(backBufferCount);
		for(auto& frame : implementation->frames) {
			HRESULT nativeResult = implementation->device.GetDevice()->CreateCommandAllocator(
				D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&frame.allocator));
			if(FAILED(nativeResult)) {
				return std::unexpected(MakeDirectXError(kAllocatorCreationFailed, nativeResult, "Failed to create frame command allocator."));
			}
			// Command Listは対応Allocatorを初期状態として生成し、フレームごとに同じ組を再利用する。
			nativeResult = implementation->device.GetDevice()->CreateCommandList(
				0, D3D12_COMMAND_LIST_TYPE_DIRECT, frame.allocator.Get(), nullptr, IID_PPV_ARGS(&frame.commandList));
			if(FAILED(nativeResult)) {
				return std::unexpected(MakeDirectXError(kCommandListCreationFailed, nativeResult, "Failed to create frame command list."));
			}
			// CreateCommandList直後は記録状態なので、最初のRenderFrameでReset可能な閉状態へ移す。
			nativeResult = frame.commandList->Close();
			if(FAILED(nativeResult)) {
				return std::unexpected(MakeDirectXError(kCommandListCloseFailed, nativeResult, "Failed to close initial command list."));
			}
		}

		// Bindless TableがResource/Sampler Heap、null slot、generationを一体で管理する。
		result = implementation->bindlessDescriptors.Initialize(
			implementation->device.GetDevice(), &implementation->descriptors);
		if(!result) return std::unexpected(std::move(result.error()));

		// null slotを含む永続Bindless領域の確立後に、残りの同一HeapからFrame専用領域を予約する。
		// 容量不足を起動時に検出することで、描画途中の部分的な初期化を避ける。
		result = implementation->transientDescriptors.Initialize(
			implementation->device.GetDevice(), &implementation->descriptors.Resources(),
			backBufferCount, desc.transientResourceDescriptorsPerFrame);
		implementation->transientDescriptorsPerFrame = desc.transientResourceDescriptorsPerFrame;
		if(!result) return std::unexpected(std::move(result.error()));

		// RendererへNative Deviceを公開せずResourceを生成できるよう、Device寿命に従うFactoryを用意する。
		// Factory自体はResourceを所有せず、生成物は接続されたRendererが明示的に破棄する。
		implementation->resourceFactory.ConnectBackend(
			implementation->device.GetDevice(), &implementation->commandQueue,
			&implementation->bindlessDescriptors, backBufferCount,
			&implementation->descriptors, implementation->device.GetCapabilities());

		result = implementation->postProcess.Initialize(implementation->device.GetDevice(), desc.shaderDirectory, surface.width, surface.height);
		if(!result) return std::unexpected(std::move(result.error()));
		implementation->postProcessSettings = desc.postProcess;
        auto effects = implementation->postProcess.PrepareEffects(implementation->device.GetDevice(), desc.shaderDirectory, desc.screenEffects);
        if(!effects) return std::unexpected(std::move(effects.error()));
        implementation->postProcess.CommitEffects(std::move(*effects));
        implementation->engineEffects = implementation->activeEffects = desc.screenEffects;
		// 全必須リソースが完成してから実行時設定とPImplを公開する。
		implementation->clearColor = desc.clearColor;
		implementation->shaderDirectory = desc.shaderDirectory;
		implementation->assetDirectory = desc.assetDirectory;
		implementation->enableVSync = desc.enableVSync;
		implementation->nativeWindow = surface.nativeHandle;
		impl_ = std::move(implementation);
		NEXUS_LOG_SUCCESS("Graphics", "GraphicsSystem initialized with " + std::to_string(backBufferCount) + " back buffers.");
		return {};
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// GPU完了後に依存側からGraphicsリソースを破棄する
	/////////////////////////////////////////////////////////////////////////////////////////
	void GraphicsSystem::Shutdown() noexcept {
		// 未初期化または二重Shutdownでは何も行わず、デストラクタからも安全に呼べるようにする。
		if(!impl_) {
			return;
		}
		// GPUがBackBufferやCommand資源を参照し終えるまで待ってからCOM参照を解放する。
		auto waitResult = impl_->commandQueue.WaitForIdle();
		if(!waitResult) {
			NEXUS_LOG_ERROR("Graphics", waitResult.error().GetMessageText());
		}
		if(impl_->renderExtension != nullptr) {
			impl_->renderExtension->Shutdown();
			impl_->renderExtension = nullptr;
		}
		if(impl_->renderer != nullptr) {
			impl_->renderer->Shutdown();
			impl_->renderer = nullptr;
		}
		if(impl_->cameraPreviewRenderer) {
			impl_->cameraPreviewRenderer->Shutdown(); impl_->cameraPreviewRenderer = nullptr;
		}
		impl_->cameraPreviewPost.Shutdown();
        impl_->sky.Shutdown();
        impl_->cameraPreviewSky.Shutdown();
		impl_->cameraPreviewTarget.Shutdown();
		impl_->cameraPreviewDepth.Shutdown();
		// Command ListはAllocatorを参照して生成されるため、Listから先に解放する。
		for(auto& frame : impl_->frames) {
			frame.commandList.Reset();
			frame.allocator.Reset();
			frame.fenceValue = 0;
		}
		// Renderer Resourceの破棄完了後に、非所有Device参照だけを持つFactoryを破棄する。
		impl_->resourceFactory.ConnectBackend(nullptr, nullptr, nullptr, 0);
		impl_->transientDescriptors.Shutdown();
		impl_->cameraPreviewDescriptors.Shutdown();
		impl_->postProcess.Shutdown();
        impl_->capture.ReleaseAfterIdle();
        impl_->cameraPreviewCapture.ReleaseAfterIdle();
		impl_->viewportTarget.Shutdown();
		impl_->bindlessDescriptors.Shutdown();
		// 表示資源からDeviceへ向かって初期化と逆順に破棄する。
		// DSV allocatorの所有者であるDescriptorManagerより先にDepth Bufferを破棄する。
		impl_->depthStencilBuffer.Shutdown();
		impl_->swapChain.Shutdown();
		impl_->descriptors.Shutdown();
		impl_->commandQueue.Shutdown();
		impl_->device.Shutdown();
		impl_.reset();
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// 現在のBackBufferをClearしてPresentする
	/////////////////////////////////////////////////////////////////////////////////////////
    ////////////////////////////////////////////////////////////////////////////////
    // Editor等の呼出元から次のSDR Viewport出力を予約する
    ////////////////////////////////////////////////////////////////////////////////
    bool GraphicsSystem::RequestViewportCapture() noexcept {
        if(!impl_ || !impl_->viewportEnabled || impl_->captureRequested || impl_->capture.Busy()) {
            return false;
        }
        impl_->captureRequested = true;
        return true;
    }

    ////////////////////////////////////////////////////////////////////////////////
    // 通常描画ではFence完了を待たず、回収可能な画像だけを返す
    ////////////////////////////////////////////////////////////////////////////////
    std::optional<DecodedImage> GraphicsSystem::CollectViewportCapture() {
        if(!impl_) {
            return {};
        }
        if(std::exchange(impl_->captureFailed, false)) {
            return DecodedImage{};
        }
        return impl_->capture.Collect(impl_->commandQueue.GetCompletedFenceValue());
    }

	bool GraphicsSystem::RequestCameraPreviewCapture() noexcept {
        if (!impl_ || !impl_->cameraPreviewActive || impl_->cameraPreviewCaptureRequested ||
            impl_->cameraPreviewCapture.Busy()) return false;
        impl_->cameraPreviewCaptureRequested = true;
        return true;
    }

    std::optional<DecodedImage> GraphicsSystem::CollectCameraPreviewCapture() {
        if (!impl_) return {};
        if (std::exchange(impl_->cameraPreviewCaptureFailed, false)) return DecodedImage{};
        return impl_->cameraPreviewCapture.Collect(impl_->commandQueue.GetCompletedFenceValue());
    }

    Result<void> GraphicsSystem::WaitForFrameStart() {
        if (!impl_) {
            return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
        }
        if (impl_->swapChain.GetBufferCount() != SwapChain::kDefaultBufferCount ||
            IsIconic(static_cast<HWND>(impl_->nativeWindow))) {
            return {};
        }

        // 最新の Present が選んだ次の描画スロットだけを待つ。RenderFrame でも現在のスロットを再確認する。
        const auto frameIndex = impl_->swapChain.GetCurrentFrameIndex();
        return impl_->commandQueue.Wait(impl_->frames[frameIndex].fenceValue);
    }

    Result<void> GraphicsSystem::RenderFrame() {
        if(impl_) {
            auto effects = SynchronizeScreenEffects(impl_->engineEffects);
            if(!effects) return effects;
        }
		// 公開API境界で未初期化利用を検出し、nullptrアクセスを防止する。
		if(!impl_) {
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
		}

		// DXGIが示す現在のBackBuffer indexと同じFrameContextを選択する。
        // Scene passes are peers of the mesh renderer. Prepare before command recording.
        auto prepareSky = [&](IGraphicsRenderer* renderer, SkyRenderer& sky, bool& initialized) -> Result<void> {
            const auto* scene = renderer ? renderer->GetRenderScene() : nullptr;
            if(!scene || !scene->skyIntensity || !scene->camera) return {};
            if(!initialized) {
                auto result = sky.Initialize({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory});
                if(!result) { sky.Shutdown(); return result; }
                initialized = true;
            }
            return sky.Prepare(*scene);
        };
        auto skyStatus = prepareSky(impl_->renderer, impl_->sky, impl_->skyInitialized);
        if(!skyStatus) return skyStatus;
        if(impl_->cameraPreviewActive) {
            skyStatus = prepareSky(impl_->cameraPreviewRenderer, impl_->cameraPreviewSky, impl_->cameraPreviewSkyInitialized);
            if(!skyStatus) return skyStatus;
        }
		const uint32_t frameIndex = impl_->swapChain.GetCurrentFrameIndex();
		auto& frame = impl_->frames[frameIndex];
		// 完了Fenceへ到達したBindless slotだけを回収し、GPU参照中のindex再利用を防ぐ。
		impl_->bindlessDescriptors.CollectGarbage(impl_->commandQueue.GetCompletedFenceValue());
		// 同じBackBuffer用AllocatorをGPUが使用中の場合だけ待つ。毎フレームの全面同期は行わない。
		auto waitResult = impl_->commandQueue.Wait(frame.fenceValue);
		if(!waitResult) {
			return waitResult;
		}
		// このFrameが以前発行したDrawは完了済みなので、一時Descriptor領域を安全に再利用できる。
		// ResetをFence待機より前に移動するとGPUが参照中のDescriptorを書き換えるため順序を維持する。
		impl_->transientDescriptors.ResetFrame(frameIndex);
		impl_->cameraPreviewDescriptors.ResetFrame(frameIndex);

		// 対応Fenceの完了後なので、このAllocatorが保持していた前回の記録領域を再利用できる。
		HRESULT result = frame.allocator->Reset();
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kAllocatorResetFailed, result, "Failed to reset frame command allocator."));
		}
		// Clear段階ではPipeline Stateを使用しないため、初期PSOにはnullptrを指定する。
		result = frame.commandList->Reset(frame.allocator.Get(), nullptr);
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kCommandListResetFailed, result, "Failed to reset frame command list."));
		}

		// Present状態のBackBufferへRTV操作を行えるよう、Render Target状態へ遷移させる。
		// State管理はDirectX Backend内部に留め、Frameworkや将来のSceneへ公開しない。
		ID3D12Resource* const backBuffer = impl_->swapChain.GetCurrentBackBuffer();
		D3D12_RESOURCE_BARRIER barrier = {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = backBuffer;
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
		frame.commandList->ResourceBarrier(1, &barrier);

		// 現在Bufferに対応するRTVだけをOutput Mergerへ設定し、設定色で全面Clearする。
		const D3D12_CPU_DESCRIPTOR_HANDLE rtv = impl_->swapChain.GetCurrentRtv();
		if(impl_->viewportEnabled) {
			// Editor背景にはSceneを描かず、Panel内の専用画像だけに表示する。
			const float background[] = {0.055f, 0.055f, 0.055f, 1.0f};
			frame.commandList->ClearRenderTargetView(rtv, background, 0, nullptr);
		}
		const auto sceneImage = GetSceneViewportImage();
		const uint32_t sceneWidth = impl_->viewportEnabled ? sceneImage.width : impl_->swapChain.GetWidth();
		const uint32_t sceneHeight = impl_->viewportEnabled ? sceneImage.height : impl_->swapChain.GetHeight();
		// ColorとDepthを同一PassのOutput Mergerへ設定し、3D描画前に両方を初期化する。
		const D3D12_CPU_DESCRIPTOR_HANDLE dsv { impl_->depthStencilBuffer.GetNativeDsvHandle() };
		impl_->postProcess.BeginScene(frame.commandList.Get(), dsv, impl_->clearColor.data());
		frame.commandList->ClearDepthStencilView(
			dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

		// SM 6.6 ShaderがDirect Heap Indexingで参照するResource/Sampler Heapを設定する。
		impl_->bindlessDescriptors.Bind(frame.commandList.Get());

		// Scene用Viewport/Scissorを設定する。Editorの場合はSwapChainと独立したPanel寸法。
		const D3D12_VIEWPORT viewport {
			0.0f, 0.0f, static_cast<float>(sceneWidth),
			static_cast<float>(sceneHeight), 0.0f, 1.0f
		};
		const D3D12_RECT scissor {
			0, 0, static_cast<LONG>(sceneWidth), static_cast<LONG>(sceneHeight)
		};
		frame.commandList->RSSetViewports(1, &viewport);
		frame.commandList->RSSetScissorRects(1, &scissor);
		// Frame中だけ有効なContextへCommand Listを隠し、上位RendererにはBackend非依存命令だけを公開する。
		GraphicsContext graphicsContext(
			frame.commandList.Get(), &impl_->bindlessDescriptors,
			&impl_->transientDescriptors, frameIndex,
			sceneWidth, sceneHeight);
		graphicsContext.nativeRtv_ = impl_->postProcess.GetSceneRtv().ptr;
		graphicsContext.nativeDsv_ = dsv.ptr;
		if(impl_->renderer != nullptr) {
            if(const auto* scene = impl_->renderer->GetRenderScene(); scene && impl_->skyInitialized) {
                auto sky = impl_->sky.Render(graphicsContext, *scene);
                if(!sky) return sky;
            }
			impl_->renderer->Render(graphicsContext);
		}
		if(impl_->viewportEnabled) impl_->viewportTarget.BeginWrite(frame.commandList.Get());
		impl_->postProcess.Resolve(frame.commandList.Get(), impl_->viewportEnabled ? impl_->viewportTarget.Rtv() : rtv, impl_->postProcessSettings);
        bool captureRecorded = false;
        bool cameraCaptureRecorded = false;
        if(impl_->viewportEnabled) {
            // Resolve後のUNORM出力はtone mappingとsRGB変換済み。ImGuiはこの後に別RTへ描く。
            if(std::exchange(impl_->captureRequested, false)) {
                captureRecorded = impl_->capture.Record(*impl_->device.GetDevice(), *frame.commandList.Get(),
                    *impl_->viewportTarget.Resource(), D3D12_RESOURCE_STATE_RENDER_TARGET);
                impl_->captureFailed = !captureRecorded;
            }
            impl_->viewportTarget.EndWrite(frame.commandList.Get());
        }
		GraphicsContext previewContext(frame.commandList.Get(), &impl_->bindlessDescriptors,
			&impl_->cameraPreviewDescriptors, frameIndex, 640, 360);
		if(impl_->cameraPreviewActive && impl_->cameraPreviewRenderer) {
			// 視点ごとにHDR・深度・定数バッファ・時間履歴を分離する。
			const auto image = impl_->cameraPreviewTarget.Image();
			const D3D12_CPU_DESCRIPTOR_HANDLE previewDsv{impl_->cameraPreviewDepth.GetNativeDsvHandle()};
            const auto* previewScene = impl_->cameraPreviewRenderer->GetRenderScene();
            const std::array<float, 4> studioBackground{.045f, .05f, .06f, 1.0f};
            const auto& previewBackground = previewScene && previewScene->grid.previewFloor
                ? studioBackground : impl_->clearColor;
			impl_->cameraPreviewPost.BeginScene(frame.commandList.Get(), previewDsv, previewBackground.data());
			frame.commandList->ClearDepthStencilView(previewDsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
			impl_->bindlessDescriptors.Bind(frame.commandList.Get());
			const D3D12_VIEWPORT previewViewport{0, 0, static_cast<float>(image.width), static_cast<float>(image.height), 0, 1};
			const D3D12_RECT previewScissor{0, 0, static_cast<LONG>(image.width), static_cast<LONG>(image.height)};
			frame.commandList->RSSetViewports(1, &previewViewport);
			frame.commandList->RSSetScissorRects(1, &previewScissor);
			previewContext.nativeRtv_ = impl_->cameraPreviewPost.GetSceneRtv().ptr;
			previewContext.nativeDsv_ = previewDsv.ptr;
            if(previewScene && impl_->cameraPreviewSkyInitialized) {
                auto sky = impl_->cameraPreviewSky.Render(previewContext, *previewScene);
                if(!sky) return sky;
            }
			impl_->cameraPreviewRenderer->Render(previewContext);
			impl_->cameraPreviewTarget.BeginWrite(frame.commandList.Get());
            auto previewSettings = impl_->postProcessSettings;
            if (impl_->cameraPreviewExposure) previewSettings.exposureEV = *impl_->cameraPreviewExposure;
			impl_->cameraPreviewPost.Resolve(frame.commandList.Get(), impl_->cameraPreviewTarget.Rtv(), previewSettings);
			if (std::exchange(impl_->cameraPreviewCaptureRequested, false)) {
                cameraCaptureRecorded = impl_->cameraPreviewCapture.Record(*impl_->device.GetDevice(),
                    *frame.commandList.Get(), *impl_->cameraPreviewTarget.Resource(), D3D12_RESOURCE_STATE_RENDER_TARGET);
                impl_->cameraPreviewCaptureFailed = !cameraCaptureRecorded;
            }
            impl_->cameraPreviewTarget.EndWrite(frame.commandList.Get());
		}
		// UI/extensions draw in display space after scene post processing.
		impl_->bindlessDescriptors.Bind(frame.commandList.Get());
		graphicsContext.nativeRtv_ = rtv.ptr;
		graphicsContext.renderWidth_ = impl_->swapChain.GetWidth();
		graphicsContext.renderHeight_ = impl_->swapChain.GetHeight();
		// SceneとEditorの解像度は独立。UI描画時にはScene用Depthを接続しない。
		graphicsContext.nativeDsv_ = impl_->viewportEnabled ? 0 : dsv.ptr;
		graphicsContext.RestoreMainRenderTargets();
		if(impl_->renderExtension != nullptr) {
			impl_->renderExtension->BeginFrame();
			impl_->renderExtension->Record(graphicsContext);
		}

		// Present可能な状態へ戻してからCommand Listを閉じ、Queueへ投入する。
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
		frame.commandList->ResourceBarrier(1, &barrier);
		result = frame.commandList->Close();
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kCommandListCloseFailed, result, "Failed to close frame command list."));
		}
		// Close成功後のListだけをQueueへ投入し、記録資源はFrameContextが所有し続ける。
		impl_->commandQueue.Execute(frame.commandList.Get());
		graphicsContext.CompleteRecording(true);
		previewContext.CompleteRecording(true);
        // Platform windows sample the scene images written by the submitted main list.
        // Include their submissions in this frame's fence and resource lifetime.
        if(impl_->renderExtension) impl_->renderExtension->AfterSubmit();
		// Queue投入済みCommandの完了位置は、後続のPresent成否にかかわらず先に保存する。
		auto signalResult = impl_->commandQueue.Signal();
		if(!signalResult) {
			return std::unexpected(std::move(signalResult.error()));
		}
		frame.fenceValue = *signalResult;
        if(captureRecorded) {
            impl_->capture.Submitted(*signalResult);
        }
        if (cameraCaptureRecorded) impl_->cameraPreviewCapture.Submitted(*signalResult);

		// 描画CommandのFence値を確定した後に、DXGIへ表示を要求する。
		auto presentResult = impl_->swapChain.Present(impl_->enableVSync);
		if(!presentResult) {
			return presentResult;
		}
		return {};
	}

	Result<void> GraphicsSystem::Resize(const uint32_t width, const uint32_t height) {
		// WindowイベントはGraphics初期化後にだけ処理されるが、API境界でも状態を検証する。
		if(!impl_) {
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
		}
		// ResizeBuffers前に全BackBuffer参照がGPUから解放済みであることを保証する。
		auto waitResult = impl_->commandQueue.WaitForIdle();
		if(!waitResult) {
			return waitResult;
		}
		// Queue全体の完了後は過去のFrame Fence値を再待機する必要がないため初期値へ戻す。
		for(auto& frame : impl_->frames) {
			frame.fenceValue = 0;
		}
		// DeviceはRTV再生成にだけ非所有参照として渡し、SwapChainがDeviceを所有しない構造を保つ。
		// GPU idle保証後にColorとDepthを同じサイズへ再生成する。
		auto resizeResult = impl_->swapChain.Resize(impl_->device.GetDevice(), width, height);
		if(!resizeResult) return resizeResult;
		if(impl_->viewportEnabled) return {}; // Sceneの解像度はPanel要求で独立して更新する。
		resizeResult = impl_->depthStencilBuffer.Resize(impl_->device.GetDevice(), width, height);
		if(!resizeResult) return resizeResult;
		return impl_->postProcess.Resize(impl_->device.GetDevice(), width, height);
	}

	Result<void> GraphicsSystem::EnableSceneViewport() {
		if(!impl_) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
		if(impl_->viewportEnabled) return {};
		auto idle = impl_->commandQueue.WaitForIdle();
		if(!idle) return idle;
		auto result = impl_->viewportTarget.Resize(impl_->device.GetDevice(), impl_->descriptors.Resources(), impl_->descriptors.RenderTargets(),
			impl_->swapChain.GetWidth(), impl_->swapChain.GetHeight());
		if(!result) return result;
		impl_->viewportWidth = impl_->swapChain.GetWidth(); impl_->viewportHeight = impl_->swapChain.GetHeight();
		impl_->viewportEnabled = true;
		return {};
	}
	bool GraphicsSystem::RequestSceneViewportSize(uint32_t width, uint32_t height) noexcept {
		if(!impl_ || !impl_->viewportEnabled || width > 16384 || height > 16384) return false;
		// 非表示時は最後の画像を維持する。0サイズのGPU Resourceは作らない。
		if(width == 0 || height == 0) return width == 0 && height == 0;
		impl_->viewportWidth = width; impl_->viewportHeight = height; return true;
	}
	Result<void> GraphicsSystem::PrepareSceneViewport() {
		if(!impl_ || !impl_->viewportEnabled) return {};
		const auto image = impl_->viewportTarget.Image();
		if(image.width == impl_->viewportWidth && image.height == impl_->viewportHeight) return {};
		// 前frameのUI sampling完了後にのみ画像・HDR・Depthを同じ寸法へ置き換える。
		auto result = impl_->commandQueue.WaitForIdle();
		if(!result) return result;
		result = impl_->viewportTarget.Resize(impl_->device.GetDevice(), impl_->descriptors.Resources(), impl_->descriptors.RenderTargets(),
			impl_->viewportWidth, impl_->viewportHeight);
		if(!result) return result;
		result = impl_->depthStencilBuffer.Resize(impl_->device.GetDevice(), impl_->viewportWidth, impl_->viewportHeight);
		if(!result) return result;
		return impl_->postProcess.Resize(impl_->device.GetDevice(), impl_->viewportWidth, impl_->viewportHeight);
	}
	ViewportImage GraphicsSystem::GetSceneViewportImage() const noexcept {
		return impl_ && impl_->viewportEnabled ? impl_->viewportTarget.Image() : ViewportImage{};
	}

	Result<void> GraphicsSystem::ReplaceCameraPreviewRenderer(IGraphicsRenderer* renderer) {
		return SetCameraPreviewRenderer(renderer, false);
	}
	Result<void> GraphicsSystem::AdoptPreparedCameraPreviewRenderer(IGraphicsRenderer* renderer) {
		return SetCameraPreviewRenderer(renderer, true);
	}
	Result<void> GraphicsSystem::SetCameraPreviewRenderer(IGraphicsRenderer* renderer, bool prepared) {
		if(!impl_ || !renderer || renderer == impl_->cameraPreviewRenderer || renderer == impl_->renderer)
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid camera preview renderer."));
		auto result = impl_->commandQueue.WaitForIdle();
		if(!result) return result;
		// 固定解像度で構図を維持し、UIのサイズ変更によるGPU資源の再生成を避ける。
		constexpr uint32_t width = 640, height = 360;
		if(!impl_->cameraPreviewDescriptorsInitialized) {
			// 主ビューの一時領域を消費せず、両方のビューに同じ描画上限を確保する。
			result = impl_->cameraPreviewDescriptors.Initialize(impl_->device.GetDevice(), &impl_->descriptors.Resources(),
				impl_->swapChain.GetBufferCount(), impl_->transientDescriptorsPerFrame);
			if(!result) return result;
			impl_->cameraPreviewDescriptorsInitialized = true;
		}
		if(!impl_->cameraPreviewDepth.IsInitialized()) {
			result = impl_->cameraPreviewDepth.Initialize(impl_->device.GetDevice(), &impl_->descriptors.DepthStencils(),
				DepthStencilBufferDesc{width, height, DepthStencilFormat::D32Float});
			if(!result) return result;
		}
		if(!impl_->cameraPreviewTarget.Image().width) {
			result = impl_->cameraPreviewTarget.Resize(impl_->device.GetDevice(), impl_->descriptors.Resources(),
				impl_->descriptors.RenderTargets(), width, height);
			if(!result) return result;
		}
		if(!impl_->cameraPreviewRenderer) {
			// 初期化失敗後の再試行でも、GPUの完了待機後にのみ資源を解放する。
			impl_->cameraPreviewPost.Shutdown();
			result = impl_->cameraPreviewPost.Initialize(impl_->device.GetDevice(), impl_->shaderDirectory, width, height);
			if(!result) return result;
            impl_->cameraPreviewPost.CommitEffects(impl_->postProcess.GetEffects());
		}
		result = prepared ? Result<void>{} : renderer->Initialize({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory});
		if(!result) {
			auto idle = impl_->commandQueue.WaitForIdle();
			if(!idle) return idle;
			renderer->Shutdown(); return result;
		}
		if(impl_->cameraPreviewRenderer) impl_->cameraPreviewRenderer->Shutdown();
		impl_->cameraPreviewRenderer = renderer;
		return {};
	}
	Result<void> GraphicsSystem::ReleaseCameraPreviewRenderer() {
		if(!impl_ || !impl_->cameraPreviewRenderer) return {};
		auto idle = impl_->commandQueue.WaitForIdle();
		if(!idle) return idle;
		impl_->cameraPreviewActive = false;
		impl_->cameraPreviewRenderer->Shutdown();
		impl_->cameraPreviewRenderer = nullptr;
		impl_->cameraPreviewPost.Shutdown();
        impl_->cameraPreviewSky.Shutdown();
        impl_->cameraPreviewSkyInitialized = false;
		impl_->cameraPreviewTarget.Shutdown();
		impl_->cameraPreviewDepth.Shutdown();
		impl_->cameraPreviewDescriptors.Shutdown();
		impl_->cameraPreviewDescriptorsInitialized = false;
		return {};
	}
	void GraphicsSystem::SetCameraPreviewActive(bool active) noexcept {
		if(impl_) impl_->cameraPreviewActive = active && impl_->cameraPreviewRenderer;
	}
    void GraphicsSystem::SetCameraPreviewExposure(std::optional<float> exposure) noexcept {
        if (impl_) impl_->cameraPreviewExposure = exposure;
    }
	ViewportImage GraphicsSystem::GetCameraPreviewImage() const noexcept {
		return impl_ && impl_->cameraPreviewActive ? impl_->cameraPreviewTarget.Image() : ViewportImage{};
	}

	void GraphicsSystem::SetClearColor(const std::array<float, 4>& color) noexcept {
		// 初期化前の設定はDesc経由とし、実行中のPImplがある場合だけ即時反映する。
		if(impl_) {
			impl_->clearColor = color;
		}
	}

    Result<void> GraphicsSystem::SynchronizeScreenEffects(std::span<const ScreenEffect> engineEffects) {
        std::vector<ScreenEffect> combined(engineEffects.begin(), engineEffects.end());
        if(impl_->renderer) {
            auto gameEffects = impl_->renderer->GetScreenEffects();
            combined.insert(combined.end(), gameEffects.begin(), gameEffects.end());
        }
        if(combined == impl_->activeEffects) return {};
        for(const auto& effect : combined) if(!effect.IsValid())
            return std::unexpected(Error(ErrorCategory::Graphics, 91, "Invalid screen effect."));
        bool sameShaders = combined.size() == impl_->activeEffects.size();
        for(size_t i = 0; sameShaders && i < combined.size(); ++i)
            sameShaders = combined[i].shaderPath == impl_->activeEffects[i].shaderPath && combined[i].entryPoint == impl_->activeEffects[i].entryPoint;
        if(sameShaders) {
            for(size_t i = 0; i < combined.size(); ++i) {
                auto result = impl_->postProcess.UpdateEffect(i, combined[i].parameters, combined[i].enabled);
                if(!result) return result;
                if(impl_->cameraPreviewRenderer) {
                    result = impl_->cameraPreviewPost.UpdateEffect(i, combined[i].parameters, combined[i].enabled);
                    if(!result) return result;
                }
            }
        } else {
            auto prepared = impl_->postProcess.PrepareEffects(impl_->device.GetDevice(), impl_->shaderDirectory, combined);
            if(!prepared) return std::unexpected(std::move(prepared.error()));
            auto idle = impl_->commandQueue.WaitForIdle();
            if(!idle) return idle;
            if(impl_->cameraPreviewRenderer) impl_->cameraPreviewPost.CommitEffects(*prepared);
            impl_->postProcess.CommitEffects(std::move(*prepared));
        }
        impl_->activeEffects = std::move(combined);
        return {};
    }
    Result<void> GraphicsSystem::SetScreenEffects(std::span<const ScreenEffect> effects) {
        if(!impl_) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
        auto result = SynchronizeScreenEffects(effects);
        if(result) impl_->engineEffects.assign(effects.begin(), effects.end());
        return result;
    }
    Result<void> GraphicsSystem::UpdateScreenEffect(size_t index, const std::array<float, 16>& parameters, bool enabled) {
        if(!impl_ || index >= impl_->engineEffects.size())
            return std::unexpected(Error(ErrorCategory::Graphics, 94, "Engine screen-effect index out of range."));
        auto replacement = impl_->engineEffects;
        replacement[index].parameters = parameters; replacement[index].enabled = enabled;
        return SetScreenEffects(replacement);
    }
    Result<void> GraphicsSystem::ReloadScreenEffects() {
        if(!impl_) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "GraphicsSystem is not initialized."));
        auto prepared = impl_->postProcess.PrepareEffects(impl_->device.GetDevice(), impl_->shaderDirectory, impl_->activeEffects);
        if(!prepared) return std::unexpected(std::move(prepared.error()));
        auto idle = impl_->commandQueue.WaitForIdle();
        if(!idle) return idle;
        if(impl_->cameraPreviewRenderer) impl_->cameraPreviewPost.CommitEffects(*prepared);
        impl_->postProcess.CommitEffects(std::move(*prepared));
        return {};
    }
    Result<void> GraphicsSystem::SetPostProcessGraph(const PostProcessGraph& graph) {
        auto compiled = graph.Compile();
        if(!compiled) return std::unexpected(std::move(compiled.error()));
        auto applied = SetScreenEffects(compiled->effects);
        if(!applied) return applied;
        impl_->postProcessSettings = compiled->settings;
        return {};
    }
	Result<void> GraphicsSystem::SetPostProcessSettings(const PostProcessSettings& settings) {
		if(!impl_ || !settings.IsValid())
			return std::unexpected(Error(ErrorCategory::Graphics, 88, "Invalid post-process settings or uninitialized graphics system."));
		impl_->postProcessSettings = settings;
		return {};
	}
	PostProcessSettings GraphicsSystem::GetPostProcessSettings() const noexcept {
		return impl_ ? impl_->postProcessSettings : PostProcessSettings {};
	}

	Result<void> GraphicsSystem::AttachRenderer(IGraphicsRenderer* const renderer) {
		if(!impl_ || renderer == nullptr || impl_->renderer != nullptr || impl_->resourceFactory.nativeDevice_ == nullptr) {
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Graphics renderer cannot be attached."));
		}

		// 初期化に成功するまで非所有pointerを公開せず、失敗時に半接続状態を残さない。
		const GraphicsRendererInitializationContext context {
			.resources = impl_->resourceFactory,
			.shaderDirectory = impl_->shaderDirectory,
			.assetDirectory = impl_->assetDirectory
		};
		auto result = renderer->Initialize(context);
		if(!result) {
			return result;
		}
		impl_->renderer = renderer;
		return {};
	}

	Result<void> GraphicsSystem::PrepareRenderer(IGraphicsRenderer* renderer) {
		if(!impl_ || !renderer)
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid renderer preparation."));
		// 転送先は未公開の資源だけ。専用Queueの完了を確認してから描画側へ渡す。
		CommandQueue uploads;
		auto initialized = uploads.Initialize(impl_->device.GetDevice());
		if(!initialized) return initialized;
		GraphicsResourceFactory::UploadScope scope(&uploads);
		auto result = renderer->Initialize({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory});
		auto idle = uploads.WaitForIdle();
		if(!idle) return idle;
		return result;
	}
	Result<void> GraphicsSystem::AdoptPreparedRenderer(IGraphicsRenderer* renderer) {
		if(!impl_ || !renderer || !impl_->renderer || renderer == impl_->renderer)
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid prepared renderer replacement."));
		auto idle = impl_->commandQueue.WaitForIdle();
		if(!idle) return idle;
		impl_->renderer->Shutdown();
		impl_->renderer = renderer;
		return {};
	}
	Result<void> GraphicsSystem::PrepareModelResources(PrimitiveRenderer* renderer,
		std::shared_ptr<const RendererModelResources> reuse, std::stop_token cancellation) {
		if(!impl_ || !renderer) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid model preparation."));
		CommandQueue uploads;
		auto initialized = uploads.Initialize(impl_->device.GetDevice()); if(!initialized) return initialized;
		GraphicsResourceFactory::UploadScope scope(&uploads);
		auto result = renderer->PrepareModel({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory}, std::move(reuse), cancellation);
		auto idle = uploads.WaitForIdle(); if(!idle) return idle;
		return result;
	}
	Result<void> GraphicsSystem::PrepareSharedRenderer(PrimitiveRenderer* renderer, std::shared_ptr<const RendererModelResources> reuse) {
		if(!impl_ || !renderer) return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid shared renderer preparation."));
		CommandQueue uploads;
		auto initialized = uploads.Initialize(impl_->device.GetDevice()); if(!initialized) return initialized;
		GraphicsResourceFactory::UploadScope scope(&uploads);
		auto result = renderer->InitializeShared({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory}, std::move(reuse));
		auto idle = uploads.WaitForIdle(); if(!idle) return idle;
		return result;
	}
    Result<void> GraphicsSystem::ReplaceRenderer(IGraphicsRenderer* renderer) {
        if(!impl_ || !renderer || !impl_->renderer || renderer == impl_->renderer)
            return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Invalid renderer replacement."));
        auto idle = impl_->commandQueue.WaitForIdle();
        if(!idle) return idle;
        auto result = renderer->Initialize({impl_->resourceFactory, impl_->shaderDirectory, impl_->assetDirectory});
        if(!result) {
            auto waited = impl_->commandQueue.WaitForIdle();
            if(!waited) return waited;
            renderer->Shutdown();
            return result;
        }
        impl_->renderer->Shutdown();
        impl_->renderer = renderer;
        return {};
    }
	Result<void> GraphicsSystem::AttachRenderExtension(IGraphicsRenderExtension* const extension) {
		if(!impl_ || extension == nullptr || impl_->renderExtension != nullptr) {
			return std::unexpected(Error(ErrorCategory::Graphics, kNotInitialized, "Render extension cannot be attached."));
		}
		GraphicsRenderExtensionContext context;
		context.graphicsSystem = this;
		context.nativeDevice = impl_->device.GetDevice();
		context.nativeCommandQueue = impl_->commandQueue.GetNativeQueue();
		context.resourceDescriptors = &impl_->descriptors.Resources();
		context.nativeWindow = impl_->nativeWindow;
		context.framesInFlight = impl_->swapChain.GetBufferCount();
		context.renderTargetFormat = TextureFormat::Rgba8Unorm;
		context.depthStencilFormat = impl_->depthStencilBuffer.GetFormat();
		auto result = extension->Initialize(context);
		if(!result) return result;
		impl_->renderExtension = extension;
		return {};
	}

} // namespace NexusEngine
