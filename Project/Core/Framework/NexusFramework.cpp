#include "NexusFramework.h"

// c++
#include <exception>
#include <string>

// engine
#include "Foundation/Logging/Logger.h"
#include "Platform/Development/LiveCodingAgent.h"
#include "Runtime/Gameplay/GameApiBridge.h"

namespace NexusEngine {
	namespace {

		constexpr int kSuccessExitCode = 0;
		constexpr int kInitializationFailureExitCode = 1;
		constexpr int kUnhandledExceptionExitCode = 2;
		constexpr int kRuntimeFailureExitCode = 3;
		constexpr int32_t kInvalidState = 1;
		constexpr int32_t kUnsupportedMode = 2;

		std::string DescribeError(const Error& error) {
			std::string message = error.GetMessageText();
			message.append(" [code=");
			message.append(std::to_string(error.GetCode()));
			message.append(", native=");
			message.append(std::to_string(error.GetNativeCode()));
			message.append("]");
			return message;
		}

	} // namespace

	NexusFramework::~NexusFramework() noexcept {
		Shutdown();
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	//	エンジンのライフサイクルを実行する
	/////////////////////////////////////////////////////////////////////////////////////////
	int NexusFramework::Run(const FrameworkDesc& desc) noexcept {
		// 初期化失敗そのものも記録できるよう、他サブシステムより先に既定Sinkを準備する。
		// Loggerは多重初期化を内部で無視するため、Runの入口から安全に呼び出せる。
		Logger::Get().InitializeDefaultSinks();

		try {
			LiveCodingAgent liveCoding(desc.mode == FrameworkMode::Editor || desc.nativeGameModuleReload);
			// 初期化エラーは例外に変換せずResultのまま扱い、終了コード1へ統一する。
			auto initializeResult = Initialize(desc);
			if(!initializeResult) {
				NEXUS_LOG_CRITICAL("Framework", DescribeError(initializeResult.error()));
				// Initialize内でロールバック済みの場合も、Shutdownは冪等なので安全に呼べる。
				Shutdown();
				return kInitializationFailureExitCode;
			}

			// Runはフレームの順序だけを定義し、個別機能の詳細は各段階へ委譲する。
			// 将来EditorとGameで処理が分岐しても、このライフサイクル自体は維持する。
			bool firstFrame = true;
			while(IsRunning()) {
				// Editor・UI・更新処理から戻ったフレーム境界でのみパッチを適用する。
				// 将来ワーカーを追加する場合は、移行対象を破棄する前にそちらも停止する。
				if(liveCoding.WantsReload()) {
                    if(liveCoding.IsGameModuleBackend()) {
                        // 固定EngineのstackからGame DLL専用Backendへ入る。既存EXE Reinstancingは通さない。
                        auto idle = graphicsSystem_.WaitForIdle();
                        if(!idle) {
                            NEXUS_LOG_CRITICAL("Live++", DescribeError(idle.error()));
                            state_ = FrameworkState::Failed; Shutdown(); return kRuntimeFailureExitCode;
                        }
                        liveCoding.ReloadGameModule();
                        previousFrameTime_ = std::chrono::steady_clock::now();
                    } else {
                    // 既存Native ReinstancingはGame DLL / Managed参照を移行しない。release前に拒否する。
                    if(!GameApiBridge::BeginLegacyPatch()) {
                        liveCoding.RejectReload();
                    } else {
                        struct PatchBoundary { ~PatchBoundary() { GameApiBridge::EndLegacyPatch(); } } patchBoundary;
                        auto idle = graphicsSystem_.WaitForIdle();
                        if(!idle) {
                            NEXUS_LOG_CRITICAL("Live++", DescribeError(idle.error()));
                            state_ = FrameworkState::Failed;
                            Shutdown();
                            return kRuntimeFailureExitCode;
                        }
                        liveCoding.Reload();
                        previousFrameTime_ = std::chrono::steady_clock::now();
                    }
                    }
				}
				// 入力を採取する前にAllocatorの再利用を待つ。最小化中は先行待機せずWin32イベントを処理する。
				if(!IsIconic(window_.GetNativeHandle())) {
					auto frameReady = graphicsSystem_.WaitForFrameStart();
					if(!frameReady) {
						NEXUS_LOG_CRITICAL("Framework", DescribeError(frameReady.error()));
						state_ = FrameworkState::Failed;
						Shutdown();
						return kRuntimeFailureExitCode;
					}
				}
				BeginFrame();
				auto eventResult = ProcessEvents();
				if(!eventResult) {
					NEXUS_LOG_CRITICAL("Framework", DescribeError(eventResult.error()));
					state_ = FrameworkState::Failed;
					Shutdown();
					return kRuntimeFailureExitCode;
				}

				// WM_CLOSEを受けたフレームではUpdate以降を実行せず、破棄対象へ触れない。
				if(!IsRunning()) {
					break;
				}
				const auto beforeUpdate = std::chrono::steady_clock::now();
				auto updateResult = Update();
				if(!updateResult) {
					NEXUS_LOG_CRITICAL("Framework", DescribeError(updateResult.error()));
					state_ = FrameworkState::Failed;
					Shutdown();
					return kRuntimeFailureExitCode;
				}
				const auto beforeRender = std::chrono::steady_clock::now();
				auto renderResult = Render();
				if(!renderResult) {
					NEXUS_LOG_CRITICAL("Framework", DescribeError(renderResult.error()));
					state_ = FrameworkState::Failed;
					Shutdown();
					return kRuntimeFailureExitCode;
				}
                if (updateClient_) {
                    using Seconds = std::chrono::duration<float>;
                    updateClient_->SetFrameTiming(deltaTime_, Seconds(beforeRender - beforeUpdate).count(),
                        Seconds(std::chrono::steady_clock::now() - beforeRender).count());
                }
				if(firstFrame) {
					firstFrame = false;
					if(desc.deferWindowUntilReady && desc.window.visible) window_.SetVisible(true);
					if(desc.startupProgress) desc.startupProgress(FrameworkStartupStage::FirstFrame);
				}
				EndFrame();
			}

			Shutdown();
			return kSuccessExitCode;
		} catch(const std::exception& exception) {
			// Resultで表現されない予期しない標準例外は、アプリケーション境界で終了コードへ変換する。
			NEXUS_LOG_CRITICAL("Framework", exception.what());
		} catch(...) {
			// DLLや外部ライブラリから非標準例外が来ても、終了処理を必ず通す。
			NEXUS_LOG_CRITICAL("Framework", "Unhandled non-standard exception.");
		}

		// 例外経路でも状態をFailedへ確定してから、部分初期化済みの所有物を解放する。
		state_ = FrameworkState::Failed;
		Shutdown();
		return kUnhandledExceptionExitCode;
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	//	一度だけ実行するサブシステム初期化
	/////////////////////////////////////////////////////////////////////////////////////////
	Result<void> NexusFramework::Initialize(const FrameworkDesc& desc) {
		// Frameworkの再利用はサブシステム側の残留状態を招くため、1インスタンス1回に制限する。
		if(state_ != FrameworkState::Uninitialized) {
			return std::unexpected(Error(
				ErrorCategory::Framework, kInvalidState, "Framework can only be initialized once."));
		}

		// サブシステムの初期化を始める前に状態を変更し、再入を検出可能にする。
		state_ = FrameworkState::Initializing;
		mode_ = desc.mode;
		updateClient_ = desc.updateClient;
		previousFrameTime_ = std::chrono::steady_clock::now();
		NEXUS_LOG_INFO("Framework", "NexusEngine initialization started.");

		// EditorはGameと同じWindow/Graphics基盤を使い、Editor固有処理をRenderExtensionへ委譲する。
		// Windowを持たないHeadless実行には専用ループが必要なため、現時点では拒否する。
		if(mode_ == FrameworkMode::Headless) {
			state_ = FrameworkState::Failed;
			return std::unexpected(Error(
				ErrorCategory::Framework, kUnsupportedMode, "Requested Framework mode is not implemented."));
		}

		// Windowはイベントループと終了要求の起点なので、Graphicsより先に確立する。
		if(desc.startupProgress) desc.startupProgress(FrameworkStartupStage::Window);
		auto initialWindow = desc.window;
		if(desc.deferWindowUntilReady) initialWindow.visible = false;
		auto windowResult = window_.Initialize(initialWindow);
		if(!windowResult) {
			// Window自身が内部ロールバックを完了しているため、原因を保ったまま上位へ返す。
			state_ = FrameworkState::Failed;
			return std::unexpected(std::move(windowResult.error()));
		}

		// GraphicsへProjectWindow自体を渡さず、Surface生成に必要な値だけを境界Descriptorへ変換する。
		const WindowSurfaceDesc surface {
			.nativeHandle = window_.GetNativeHandle(),
			.width = window_.GetClientWidth(),
			.height = window_.GetClientHeight()
		};
		if(desc.startupProgress) desc.startupProgress(FrameworkStartupStage::Graphics);
		auto graphicsResult = graphicsSystem_.Initialize(surface, desc.graphics);
		if(!graphicsResult) {
			// 初期化済みのWindowだけを逆順で戻し、部分初期化状態を残さない。
			window_.Shutdown();
			state_ = FrameworkState::Failed;
			return std::unexpected(std::move(graphicsResult.error()));
		}

		// Scene/Primitiveなど通常描画はBackend非依存Renderer境界へ接続する。
		// Applicationが所有権を保持し、FrameworkはGraphicsSystemとの寿命順だけを調整する。
		if(desc.renderer != nullptr) {
			if(desc.startupProgress) desc.startupProgress(FrameworkStartupStage::Renderer);
			auto rendererResult = graphicsSystem_.AttachRenderer(desc.renderer);
			if(!rendererResult) {
				graphicsSystem_.Shutdown();
				window_.Shutdown();
				state_ = FrameworkState::Failed;
				return std::unexpected(std::move(rendererResult.error()));
			}
		}

		// Editor UIなどの具象拡張はApplicationが所有し、Frameworkは任意拡張として接続する。
		if(desc.renderExtension != nullptr) {
			if(desc.startupProgress) desc.startupProgress(FrameworkStartupStage::Extension);
			auto extensionResult = graphicsSystem_.AttachRenderExtension(desc.renderExtension);
			if(!extensionResult) {
				graphicsSystem_.Shutdown();
				window_.Shutdown();
				state_ = FrameworkState::Failed;
				return std::unexpected(std::move(extensionResult.error()));
			}
		}
		window_.SetMessageHandler(desc.messageHandler, desc.messageHandlerUserData);
        if(updateClient_) {
            auto attached=updateClient_->AttachGraphics(graphicsSystem_,desc.renderer);
            if(!attached) {
                updateClient_->DetachGraphics(); graphicsSystem_.Shutdown(); window_.Shutdown(); state_=FrameworkState::Failed;
                return attached;
            }
        }

		// 必須サブシステムがすべて成功した時点だけRunningへ遷移させる。
		// Shader/Asset初期化に要した時間を最初のsimulation deltaへ混ぜない。
		previousFrameTime_ = std::chrono::steady_clock::now();
		state_ = FrameworkState::Running;
		NEXUS_LOG_SUCCESS("Framework", "NexusEngine initialization completed.");
		return {};
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	//	初期化と逆順にサブシステムを終了する
	/////////////////////////////////////////////////////////////////////////////////////////
	void NexusFramework::Shutdown() noexcept {
		// 未初期化、終了済み、終了処理中は何もせず、明示呼び出しとデストラクタを両立させる。
		if(state_ == FrameworkState::Uninitialized ||
		   state_ == FrameworkState::Stopped ||
		   state_ == FrameworkState::ShuttingDown) {
			return;
		}

		// 状態を先に変更し、デストラクタ経由を含む二重終了を防止する。
		state_ = FrameworkState::ShuttingDown;
		NEXUS_LOG_INFO("Framework", "NexusEngine shutdown started.");

		// 依存側から先に破棄する。将来SwapChainを追加する場合もWindowより前に解放する。
		window_.SetMessageHandler(nullptr, nullptr);
        if(updateClient_) updateClient_->DetachGraphics();
		graphicsSystem_.Shutdown();
		window_.Shutdown();
		updateClient_ = nullptr;

		// 全所有物の解放後にStoppedへ遷移し、外部から終了完了を観測可能にする。
		state_ = FrameworkState::Stopped;
		NEXUS_LOG_SUCCESS("Framework", "NexusEngine shutdown completed.");
	}

	bool NexusFramework::IsRunning() const noexcept {
		// Framework状態とWindow終了要求の両方を満たす場合だけ次フレームへ進む。
		return state_ == FrameworkState::Running && window_.IsRunning();
	}

	void NexusFramework::BeginFrame() noexcept {
		const auto currentTime = std::chrono::steady_clock::now();
		deltaTime_ = std::chrono::duration<float>(currentTime - previousFrameTime_).count();
		previousFrameTime_ = currentTime;
	}

	Result<void> NexusFramework::ProcessEvents() {
		// Windowが保持する終了状態はIsRunningで直後に評価し、Framework側へ重複状態を持たせない。
		static_cast<void>(window_.ProcessEvents());
		if(const auto resize = window_.ConsumeResizeEvent(); resize.has_value()) {
			return graphicsSystem_.Resize(resize->width, resize->height);
		}
		return {};
	}

	Result<void> NexusFramework::Update() {
        if(updateClient_) {
            // 時間を入力採取へ付与し、Hold/Tapを描画・Script数から独立させる。
            auto input = window_.ConsumeInput();
            input.deltaSeconds = deltaTime_;
            updateClient_->SetFrameInput(input);
        }
		return updateClient_ != nullptr ? updateClient_->Update(deltaTime_) : Result<void> {};
	}

	Result<void> NexusFramework::Render() {
		if(updateClient_ != nullptr && window_.GetClientWidth() != 0 && window_.GetClientHeight() != 0) {
			auto result = updateClient_->PrepareRender(window_.GetClientWidth(), window_.GetClientHeight());
			if(!result) return result;
		}
		return graphicsSystem_.RenderFrame();
	}

	void NexusFramework::EndFrame() noexcept {
		// Presentやフレーム同期を接続する拡張境界。
	}

	FrameworkState NexusFramework::GetState() const noexcept {
		return state_;
	}

} // namespace NexusEngine
