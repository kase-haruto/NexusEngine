#include "ImGuiRenderer.h"
#include "ImGuiStyle.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include <charconv>
#include "ThirdParty/nlohmann/json.hpp"
#include "Editor/Gui/EditorTitleBarLayout.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

#include "Foundation/Logging/Logger.h"
#include "Graphics/Descriptor/DescriptorAllocator.h"
#include "Graphics/Renderer/GraphicsContext.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Graphics/Resource/TextureFormatDx12.h"
#include "Graphics/Resource/Depthstencil/DepthstencilFormatDx12.h"
#include "Platform/Window/ProjectWindow.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include "ThirdParty/ImGuizmo/ImGuizmo.h"
#include <cstring>
#include <fstream>
#include <algorithm>
#include "ThirdParty/imgui/backends/imgui_impl_dx12.h"
#include "ThirdParty/imgui/backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

namespace NexusEngine {
namespace {
Result<DecodedImage> ReadEditorIcon(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    const auto size = input ? input.tellg() : std::streampos(-1);
    if (size < 24 || size > 4 * 1024 * 1024) {
        return std::unexpected(Error(ErrorCategory::Resource, 300, "Icon size is invalid."));
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const uint8_t signature[]{137, 80, 78, 71, 13, 10, 26, 10};
    if (!input || std::memcmp(bytes.data(), signature, 8) != 0) {
        return std::unexpected(Error(ErrorCategory::Resource, 300, "Editor icons must be PNG."));
    }
    const auto dimension = [&](size_t offset) {
        return uint32_t(bytes[offset]) << 24 | uint32_t(bytes[offset + 1]) << 16 | uint32_t(bytes[offset + 2]) << 8 |
               bytes[offset + 3];
    };
    // Decode前にIHDRのサイズを制限し、巨大な展開bufferを作らせない。
    if (!dimension(16) || !dimension(20) || dimension(16) > 1024 || dimension(20) > 1024) {
        return std::unexpected(Error(ErrorCategory::Resource, 300, "Icon dimensions exceed 1024 pixels."));
    }
    auto image = WicImageDecoder{}.Decode(bytes);
    if(image && ((image->width == 336 && image->height == 260) ||
                 (image->width == 76 && image->height == 104))) {
        // 白マスクの透明領域が黒いと、線形補間で輪郭のRGBとαが二重に減衰する。
        auto& pixels = image->rgbaPixels;
        for(size_t i = 0; i + 3 < pixels.size(); i += 4) {
            if(pixels[i + 3] == 0) {
                pixels[i] = pixels[i + 1] = pixels[i + 2] = 255;
            }
        }
    }
    return image;
}
} // namespace
void ImGuiRenderer::LoadIconTheme() {
    UI::ClearEditorIconTheme();
    for (const auto *name : {"IconSources.json", "IconTheme.json"}) {
        const auto file = iconDirectory_ / name;
        std::error_code error;
        if (!std::filesystem::exists(file, error) || error || std::filesystem::file_size(file, error) > 1024 * 1024) {
            continue;
        }
        try {
            std::ifstream input(file);
            const auto json = nlohmann::json::parse(input);
            if (json.is_array()) {
                for (const auto &item : json) {
                    if (item.contains("target")) {
                        const auto key = std::filesystem::path(item.at("target").get<std::string>()).stem().string();
                        UI::SetEditorIconMonochrome(key, item.value("monochrome", false));
                        const auto color = item.value("color", std::string{});
                        if (color.size() == 7 && color.front() == '#') {
                            uint32_t rgb = 0;
                            const auto result = std::from_chars(color.data() + 1, color.data() + color.size(), rgb, 16);
                            if (result.ec == std::errc{} && result.ptr == color.data() + color.size()) {
                                UI::SetEditorIconTint(key, rgb);
                            }
                        }
                    }
                }
            } else if (json.is_object()) {
                for (const auto &[key, value] : json.items()) {
                    if (value.is_boolean()) {
                        UI::SetEditorIconMonochrome(key, value.get<bool>());
                    }
                }
            }
        } catch (const std::exception &failure) {
            NEXUS_LOG_WARNING("Editor", failure.what());
        }
    }
}
    void ImGuiRenderer::QueueInitialEditorIcons() {
        if (iconDirectory_.empty()) {
            return;
        }
        LoadIconTheme();
        iconReloadPaused_ = false;
        const auto started = iconWatcher_.Start(iconDirectory_, false);
        if (!started) {
            NEXUS_LOG_WARNING("Editor", started.error().GetMessageText());
        }

        // デコードだけを最大4並列で実行し、初回描画までにImGuiスレッドで一括登録する。
        std::error_code error;
        // 追加PNGが上限を超えても先に配布画像を確保する。
        std::ifstream manifest(iconDirectory_ / "IconSources.json", std::ios::binary | std::ios::ate);
        if(manifest && manifest.tellg() <= 1024 * 1024) {
            manifest.seekg(0);
            const auto entries = nlohmann::json::parse(manifest, nullptr, false);
            if(entries.is_array()) {
                for(const auto& entry : entries) {
                    if(entry.contains("target") && entry["target"].is_string() && initialIcons_.size() < 128) {
                        const std::filesystem::path file(entry["target"].get<std::string>());
                        if(file == file.filename() && file.extension() == ".png") {
                            initialIcons_.insert(iconDirectory_ / file);
                        }
                    }
                }
            }
        }
        std::filesystem::directory_iterator files(iconDirectory_, error), end;
        for (; !error && files != end; files.increment(error)) {
            if (files->path().extension() == ".png") {
                if (initialIcons_.size() < 128) {
                    initialIcons_.insert(files->path());
                }
            }
        }
        std::vector<std::filesystem::path> paths(initialIcons_.begin(), initialIcons_.end());
        initialIcons_.clear();
        std::vector<Result<DecodedImage>> decoded(paths.size());
        std::vector<std::future<void>> workers;
        for (size_t lane = 0; lane < 4 && lane < paths.size(); ++lane) {
            workers.push_back(std::async(std::launch::async, [&, lane] {
                // WICの画像単位の初期化でCOMを毎回終了させない。
                const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                struct WorkerCom {
                    HRESULT status;
                    ~WorkerCom() {
                        if(SUCCEEDED(status)) {
                            CoUninitialize();
                        }
                    }
                } com{initialized};
                for (size_t i = lane; i < paths.size(); i += 4) {
                    decoded[i] = ReadEditorIcon(paths[i]);
                }
            }));
        }
        for (auto& worker : workers) {
            worker.get();
        }
        for (size_t i = 0; i < paths.size(); ++i) {
            RegisterIcon(paths[i], std::move(decoded[i]));
        }
    }
    void ImGuiRenderer::RegisterIcon(const std::filesystem::path& path, Result<DecodedImage> image) {
        if (image) {
            const auto key = path.stem().string();
            auto texture = std::make_unique<ImTextureData>();
            texture->Create(ImTextureFormat_RGBA32, static_cast<int>(image->width),
                            static_cast<int>(image->height));
            std::memcpy(texture->Pixels, image->rgbaPixels.data(), image->rgbaPixels.size());
            ImGui::RegisterUserTexture(texture.get());
            UI::SetEditorIcon(key, texture->GetTexRef());
            UI::BindEditorIconTint(key);
            if (auto old = icons_.find(key); old != icons_.end()) {
                retiredIcons_.push_back(std::move(old->second));
            }
            icons_[key] = std::move(texture);
        } else {
            NEXUS_LOG_WARNING("Editor", image.error().GetMessageText());
        }
    }
    void ImGuiRenderer::PollEditorIcons() {
        if (iconTask_.valid() && iconTask_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto image = iconTask_.get();
            RegisterIcon(loadingIcon_, std::move(image));
        }
        if (!iconReloadPaused_) {
            const auto changed = iconWatcher_.Poll();
            if (!changed) {
                NEXUS_LOG_WARNING("Editor", changed.error().GetMessageText());
            } else {
                for (const auto &path : changed->paths) {
                    if (path.filename() == "IconSources.json" || path.filename() == "IconTheme.json") {
                        LoadIconTheme();
                    }
                    if (path.extension() == ".png") {
                        changedIcons_.insert(path);
                        iconsChangedAt_ = std::chrono::steady_clock::now();
                    }
                }
                // GPU使用中の旧SRVを保持し、際限なく差替えた場合は安全に自動更新を停止する。
                if (retiredIcons_.size() >= 128 || changedIcons_.size() > 128 || changed->overflow) {
                    iconWatcher_.Stop();
                    changedIcons_.clear();
                    iconReloadPaused_ = true;
                    NEXUS_LOG_WARNING("Editor",
                                      "Icon reload budget exceeded; restart the editor to load further icon changes.");
                }
            }
        }
        if (iconTask_.valid()) {
            return;
        }
        // 保存直後のファイルは更新通知が落ち着いてから読み、初回キューとの重複を防ぐ。
        const bool reloadReady = !changedIcons_.empty() &&
            std::chrono::steady_clock::now() - iconsChangedAt_ >= std::chrono::milliseconds(300);
        if (!reloadReady) {
            return;
        }
        loadingIcon_ = *changedIcons_.begin();
        changedIcons_.erase(changedIcons_.begin());
        std::error_code error;
        if (!std::filesystem::exists(loadingIcon_, error)) {
            const auto key = loadingIcon_.stem().string();
            if (auto old = icons_.find(key); old != icons_.end()) {
                retiredIcons_.push_back(std::move(old->second));
                icons_.erase(old);
            }
            if (auto context = UI::editorIcons.find(ImGui::GetCurrentContext()); context != UI::editorIcons.end()) {
                context->second.erase(key);
            }
            return;
        }
        if (icons_.size() >= 128 && !icons_.contains(loadingIcon_.stem().string())) {
            return;
        }
        iconTask_ = std::async(std::launch::async, [path = loadingIcon_] {
            return ReadEditorIcon(path);
        });
    }
    ImTextureRef ImGuiRenderer::FindMaterialPreview(size_t slot) const {
        const auto& texture = materialPreviews_.at(slot);
        return texture ? texture->GetTexRef() : ImTextureRef{};
    }
    void ImGuiRenderer::StoreMaterialPreview(size_t slot, const DecodedImage& image) {
        if (!initialized_ || image.width != 160 || image.height != 160 || image.rgbaPixels.size() != 160*160*4) return;
        auto& texture = materialPreviews_.at(slot);
        if (!texture) {
            texture = std::make_unique<ImTextureData>();
            texture->Create(ImTextureFormat_RGBA32, 160, 160);
            ImGui::RegisterUserTexture(texture.get());
        } else if (texture->Status == ImTextureStatus_OK) {
            texture->UpdateRect = {0, 0, 160, 160};
            texture->SetStatus(ImTextureStatus_WantUpdates);
        }
        std::memcpy(texture->Pixels, image.rgbaPixels.data(), image.rgbaPixels.size());
    }
    ImTextureRef ImGuiRenderer::FindPreview(const std::string& key) {
        auto found = previews_.find(key);
        if (found == previews_.end()) {
            return {};
        }
        found->second.lastUse = std::chrono::steady_clock::now();
        return found->second.texture->GetTexRef();
    }

    bool ImGuiRenderer::CanCreatePreview() const {
        if (previews_.size() < 256) {
            return true;
        }
        const auto now = std::chrono::steady_clock::now();
        return std::ranges::any_of(previews_, [&](const auto& entry) {
            return now - entry.second.lastUse > std::chrono::seconds(2);
        });
    }

    ImTextureRef ImGuiRenderer::CreatePreview(const std::string& key, const DecodedImage& image) {
        if (auto existing = FindPreview(key); existing._TexData) {
            return existing;
        }
        if (!initialized_ || image.width != 160 || image.height != 160 || image.rgbaPixels.size() != 160*160*4) {
            return {};
        }
        const auto now = std::chrono::steady_clock::now();
        if (previews_.size() >= 256) {
            const auto oldest = std::ranges::min_element(previews_, {}, [](const auto& entry) {
                return entry.second.lastUse;
            });
            if (oldest == previews_.end() || now - oldest->second.lastUse <= std::chrono::seconds(2)) {
                return {};
            }
            // Reuse stable registered textures with the same queued DX12 update path
            // as material thumbnails. Do not destroy descriptors or wait for GPU idle.
            auto slot = previews_.extract(oldest);
            slot.key() = key;
            slot.mapped().lastUse = now;
            auto& texture = slot.mapped().texture;
            std::memcpy(texture->Pixels, image.rgbaPixels.data(), image.rgbaPixels.size());
            if (texture->Status == ImTextureStatus_OK) {
                texture->UpdateRect = {0, 0, 160, 160};
                texture->SetStatus(ImTextureStatus_WantUpdates);
            }
            auto reference = texture->GetTexRef();
            previews_.insert(std::move(slot));
            return reference;
        }
        auto texture = std::make_unique<ImTextureData>();
        texture->Create(ImTextureFormat_RGBA32, 160, 160);
        std::memcpy(texture->Pixels, image.rgbaPixels.data(), image.rgbaPixels.size());
        ImGui::RegisterUserTexture(texture.get());
        auto reference = texture->GetTexRef();
        previews_.emplace(key, PreviewEntry{std::move(texture), now});
        return reference;
    }
	namespace {
		constexpr int32_t kInvalidContext = 1;
		constexpr int32_t kBackendInitializationFailed = 2;
		constexpr int32_t kFontLoadFailed = 3;
		constexpr float kEditorFontSize = 18.0f;

	}

	Result<void> ImGuiRenderer::Initialize(const GraphicsRenderExtensionContext& context) {
		if(initialized_ || context.nativeDevice == nullptr || context.nativeCommandQueue == nullptr ||
		   context.resourceDescriptors == nullptr || context.nativeWindow == nullptr) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidContext, "ImGui renderer context is invalid."));
		}

		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGuiIO& io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;

		// 欧文UIはInterを使用し、日本語グリフだけをNoto Serif JPから同じFontへ補完する。
		// Dear ImGui 1.92以降は必要なGlyphを動的にRasterizeするため、固定Glyph Rangeは指定しない。
		// Win32の狭い文字列fopenを通さず、Unicodeのfilesystem::pathで読む。
		fontData_.clear();
		const auto loadFont = [&](const wchar_t* name, ImFontConfig config) -> ImFont* {
			std::ifstream input(fontDirectory_ / name, std::ios::binary | std::ios::ate);
			if(!input) return nullptr;
			const auto size = input.tellg();
			if(size <= 0 || size > 64 * 1024 * 1024) return nullptr;
			fontData_.emplace_back(static_cast<size_t>(size));
			auto& bytes = fontData_.back();
			input.seekg(0); input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			if(!input) return nullptr;
			config.FontDataOwnedByAtlas = false;
			return io.Fonts->AddFontFromMemoryTTF(bytes.data(), static_cast<int>(bytes.size()), kEditorFontSize, &config);
		};
		ImFont* const interFont = loadFont(L"inter.ttf", {});
		if(interFont == nullptr) {
			ImGui::DestroyContext();
			return std::unexpected(Error(ErrorCategory::Graphics, kFontLoadFailed, "Failed to load Resources/Assets/Fonts/inter.ttf."));
		}
		ImFontConfig japaneseFontConfig;
		japaneseFontConfig.MergeMode = true;
		japaneseFontConfig.PixelSnapH = true;
		if(loadFont(L"NotoSerifJP.ttf", japaneseFontConfig) == nullptr) {
			ImGui::DestroyContext();
			return std::unexpected(Error(ErrorCategory::Graphics, kFontLoadFailed, "Failed to load Resources/Assets/Fonts/NotoSerifJP.ttf."));
		}
		io.FontDefault = interFont;
        // Consolasの等幅欧文に、同梱フォントから日本語グリフを補完する。
        // Windowsフォントを読めない環境でも、内蔵の等幅フォントでTerminalを初期化する。
        wchar_t windowsDirectory[MAX_PATH]{};
        const auto windowsLength = GetWindowsDirectoryW(windowsDirectory, MAX_PATH);
        ImFontConfig terminalFontConfig;
        strcpy_s(terminalFontConfig.Name, "Nexus Terminal");
        if (!windowsLength || windowsLength >= MAX_PATH ||
            !loadFont((std::filesystem::path(windowsDirectory) / L"Fonts/consola.ttf").c_str(), terminalFontConfig)) {
            io.Fonts->AddFontDefault(&terminalFontConfig);
        }
        loadFont(L"NotoSerifJP.ttf", japaneseFontConfig);
		UI::ApplyEditorStyle();

		descriptors_ = context.resourceDescriptors;
		if(!ImGui_ImplWin32_Init(static_cast<HWND>(context.nativeWindow))) {
			Shutdown();
			return std::unexpected(Error(ErrorCategory::Graphics, kBackendInitializationFailed, "ImGui Win32 backend initialization failed."));
		}

		ImGui_ImplDX12_InitInfo info;
		info.Device = static_cast<ID3D12Device*>(context.nativeDevice);
		info.CommandQueue = static_cast<ID3D12CommandQueue*>(context.nativeCommandQueue);
		info.NumFramesInFlight = static_cast<int>(context.framesInFlight);
		info.RTVFormat = ToNativeTextureFormat(context.renderTargetFormat);
		// 呼出側のUI描画先に合わせる。Viewport EditorはDepthなしのBackBufferへUIを描く。
		info.DSVFormat = ToNativeDepthStencilFormat(context.depthStencilFormat);
		info.UserData = this;
		info.SrvDescriptorHeap = descriptors_->GetHeap();
		info.SrvDescriptorAllocFn = [](
			ImGui_ImplDX12_InitInfo* const backendInfo,
			D3D12_CPU_DESCRIPTOR_HANDLE* const cpu,
			D3D12_GPU_DESCRIPTOR_HANDLE* const gpu) {
			auto* self = static_cast<ImGuiRenderer*>(backendInfo->UserData);
			auto result = self->descriptors_->Allocate();
			if(!result) {
				*cpu = {};
				*gpu = {};
				NEXUS_LOG_ERROR("ImGui", "Shared CBV/SRV/UAV descriptor heap is exhausted.");
				return;
			}
			self->allocations_.push_back(*result);
			*cpu = result->cpuHandle;
			*gpu = result->gpuHandle;
		};
		info.SrvDescriptorFreeFn = [](
			ImGui_ImplDX12_InitInfo* const backendInfo,
			const D3D12_CPU_DESCRIPTOR_HANDLE cpu,
			const D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
			// GPU参照中の可能性があるためslotは保持し、GPU idle後のShutdownで解放する。
			static_cast<void>(backendInfo);
			static_cast<void>(cpu);
			static_cast<void>(gpu);
		};
		if(!ImGui_ImplDX12_Init(&info)) {
			ImGui_ImplWin32_Shutdown();
			Shutdown();
			return std::unexpected(Error(ErrorCategory::Graphics, kBackendInitializationFailed, "ImGui DX12 backend initialization failed."));
		}
		initialized_ = true;
		nativeWindow_ = context.nativeWindow;
		ProjectWindow::ConfigureCustomTitleBar(static_cast<HWND>(nativeWindow_),
			MulDiv(38, static_cast<int>(GetDpiForWindow(static_cast<HWND>(nativeWindow_))), 96),
			MulDiv(138, static_cast<int>(GetDpiForWindow(static_cast<HWND>(nativeWindow_))), 96));
		graphicsSystem_ = context.graphicsSystem;
		QueueInitialEditorIcons();
		return {};
	}

	std::optional<UI::ResolvedTexture> ImGuiRenderer::Resolve(UI::TextureHandle texture) const noexcept {
		if(!initialized_ || !graphicsSystem_) return {};
		ViewportImage image;
		if(texture.value == SceneViewportTexture.value) image = graphicsSystem_->GetSceneViewportImage();
		else if(texture.value == CameraPreviewTexture.value) image = graphicsSystem_->GetCameraPreviewImage();
		else return {};
		if(!image.backendReference || !image.width || !image.height) return {};
		return UI::ResolvedTexture{image.backendReference, image.width, image.height};
	}

	void ImGuiRenderer::BeginFrame() {
		if(!initialized_) return;
                PollEditorIcons();
                ImGui_ImplDX12_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();
                ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
                ImGuizmo::BeginFrame();
                DrawTitleBar();
        }

        void ImGuiRenderer::DrawTitleBar() {
            const auto window = static_cast<HWND>(nativeWindow_);
            if (!window) {
                return;
            }
            auto *viewport = ImGui::GetMainViewport();
            const float scale = static_cast<float>(GetDpiForWindow(window)) / 96.0f;
            const float height = std::max(38.0f * scale, ImGui::GetFrameHeight() + 12 * scale),
                        buttonWidth = 46.0f * scale;
            ProjectWindow::ConfigureCustomTitleBar(window, static_cast<int>(height), static_cast<int>(buttonWidth * 3));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
            const auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                               ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus;
            if (ImGui::BeginViewportSideBar("###EditorTitleBar", viewport, ImGuiDir_Up, height, flags)) {
                auto *title = ImGui::GetCurrentWindow();
                title->MenuBarHeight = height;
                title->StateStorage.SetFloat(EditorTitleBar::Key(title, "TitleScale"), scale);
                EditorTitleBar::SetMenuBounds(title, {});
                auto *draw = ImGui::GetWindowDrawList();
                const auto origin = ImGui::GetWindowPos();
                const float width = ImGui::GetWindowSize().x;
                // MenuBar追加後もロゴとWindow操作ボタンはタイトルバー全高で描画・Hit判定する。
                ImGui::PushClipRect(origin, {origin.x + width, origin.y + height}, false);
                const bool focused = GetForegroundWindow() == window;
                const auto foreground = ImGui::GetColorU32(focused ? ImGuiCol_Text : ImGuiCol_TextDisabled);
                const auto accent = IM_COL32(242, 125, 46, focused ? 255 : 160);
                // Same NX paths and backing as Resources/Editor/Branding/NexusEngine.svg.
                const float logoSize = 28 * scale;
                const ImVec2 logo{origin.x + 12 * scale, origin.y + (height - logoSize) * .5f};
                const auto point = [&](float x, float y) {
                    return ImVec2{logo.x + x * logoSize / 256, logo.y + y * logoSize / 256};
                };
                draw->AddRectFilled(point(8, 8), point(248, 248), IM_COL32(35, 35, 35, 255), logoSize * 44 / 256);
                const ImVec2 n[]{point(42, 180), point(42, 76), point(114, 180), point(114, 76)};
                draw->AddPolyline(n, 4, accent, ImDrawFlags_None, logoSize * 13 / 256);
                draw->AddLine(point(146, 76), point(214, 180), accent, logoSize * 13 / 256);
                draw->AddLine(point(214, 76), point(146, 180), accent, logoSize * 13 / 256);
                const float controlsStart = origin.x + width - buttonWidth * 3;
                const bool maximized = IsZoomed(window) != FALSE;
                const bool resizable = (GetWindowLongPtrW(window, GWL_STYLE) & WS_MAXIMIZEBOX) != 0;
                const char *ids[]{"###Minimize", "###Maximize", "###Close"};
                const char *hints[]{"Minimize", maximized ? "Restore" : "Maximize", "Close"};
                for (int i = 0; i < 3; ++i) {
                    const ImVec2 start{controlsStart + buttonWidth * i, origin.y};
                    ImGui::SetCursorScreenPos(start);
                    ImGui::BeginDisabled(i == 1 && !resizable);
                    const bool clicked = ImGui::InvisibleButton(ids[i], {buttonWidth, height});
                    const bool hovered = ImGui::IsItemHovered();
                    if (hovered || ImGui::IsItemActive()) {
                        draw->AddRectFilled(start, {start.x + buttonWidth, start.y + height},
                                            i == 2
                                                ? IM_COL32(196, 43, 52, 255)
                                                : ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_ButtonActive
                                                                                           : ImGuiCol_ButtonHovered));
                    }
                    const ImVec2 center{start.x + buttonWidth * .5f, start.y + height * .5f};
                    const float r = 5 * scale, stroke = 1.2f * scale;
                    const auto color =
                        i == 2 && hovered
                            ? IM_COL32_WHITE
                            : (i == 1 && !resizable ? ImGui::GetColorU32(ImGuiCol_TextDisabled) : foreground);
                    if (i == 0) {
                        draw->AddLine({center.x - r, center.y}, {center.x + r, center.y}, color, stroke);
                    } else if (i == 1) {
                        if (maximized) {
                            draw->AddRect({center.x - r + 3 * scale, center.y - r},
                                          {center.x + r, center.y + r - 3 * scale}, color, 0, 0, stroke);
                            draw->AddRectFilled(
                                {center.x - r, center.y - r + 3 * scale}, {center.x + r - 3 * scale, center.y + r},
                                ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_WindowBg));
                            draw->AddRect({center.x - r, center.y - r + 3 * scale},
                                          {center.x + r - 3 * scale, center.y + r}, color, 0, 0, stroke);
                        } else {
                            draw->AddRect({center.x - r, center.y - r}, {center.x + r, center.y + r}, color, 0, 0,
                                          stroke);
                        }
                    } else {
                        draw->AddLine({center.x - r, center.y - r}, {center.x + r, center.y + r}, color, stroke);
                        draw->AddLine({center.x - r, center.y + r}, {center.x + r, center.y - r}, color, stroke);
                    }
                    if (hovered) {
                        ImGui::SetTooltip("%s", hints[i]);
                    }
                    ImGui::EndDisabled();
                    // Queue the close request so the owner's WM_CLOSE/save-confirmation path runs next frame.
                    if (clicked) {
                        PostMessageW(window, WM_SYSCOMMAND,
                                     i == 0   ? SC_MINIMIZE
                                     : i == 1 ? (maximized ? SC_RESTORE : SC_MAXIMIZE)
                                              : SC_CLOSE,
                                     0);
                    }
                }
                draw->AddLine({origin.x, origin.y + height - 1}, {origin.x + width, origin.y + height - 1},
                              ImGui::GetColorU32(ImGuiCol_Border));
                ImGui::PopClipRect();
            }
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }

        void ImGuiRenderer::DrawTitleBarCaption() {
            auto *title = EditorTitleBar::Current();
            if (!title || !nativeWindow_) {
                return;
            }
            const auto menu = EditorTitleBar::MenuBounds(title);
            const float scale = EditorTitleBar::Scale(title);
            const auto size = ImGui::CalcTextSize("NexusEngine");
            const float right = title->Pos.x + title->Size.x - 138 * scale;
            const float left = std::max(title->Pos.x + 52 * scale, menu.Max.x + 16 * scale);
            const float x = std::clamp(title->Pos.x + (title->Size.x - size.x) * .5f, left,
                                       std::max(left, right - size.x - 8 * scale));
            auto *draw = title->DrawList;
            if (right > left) {
                draw->PushClipRect({left, title->Pos.y}, {right, title->Pos.y + title->Size.y}, true);
                draw->AddText({x, title->Pos.y + (title->Size.y - size.y) * .5f},
                              ImGui::GetColorU32(GetForegroundWindow() == static_cast<HWND>(nativeWindow_)
                                                     ? ImGuiCol_Text
                                                     : ImGuiCol_TextDisabled),
                              "NexusEngine");
                draw->PopClipRect();
            }
            const RECT client{
                static_cast<LONG>(menu.Min.x - title->Pos.x), static_cast<LONG>(menu.Min.y - title->Pos.y),
                static_cast<LONG>(menu.Max.x - title->Pos.x + 1), static_cast<LONG>(menu.Max.y - title->Pos.y + 1)};
            ProjectWindow::ConfigureTitleBarClientArea(static_cast<HWND>(nativeWindow_),
                                                       menu.GetWidth() > 0 ? client : RECT{});
        }

        void ImGuiRenderer::Record(GraphicsContext &context) {
            auto *const commandList = static_cast<ID3D12GraphicsCommandList *>(context.GetNativeCommandList());
            if (!initialized_ || commandList == nullptr)
                return;
            DrawTitleBarCaption();
            ImGui::Render();
            ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), commandList);
        }

    void ImGuiRenderer::AfterSubmit() {
        if(!initialized_ || !(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)) return;
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }

	void ImGuiRenderer::Shutdown() noexcept {
            iconWatcher_.Stop();
            // Futureの破棄でデコード終了を待ち、次の初期化に古い画像を持ち越さない。
            iconTask_ = {};
            initialIcons_.clear();
            changedIcons_.clear();
            ProjectWindow::ConfigureCustomTitleBar(static_cast<HWND>(nativeWindow_), 0, 0);
            nativeWindow_ = nullptr;
            graphicsSystem_ = nullptr;
            if (initialized_) {
                for (auto &[key, texture] : icons_) {
                    static_cast<void>(key);
                    if (!ImGui::GetPlatformIO().Textures.contains(texture.get())) {
                        ImGui::GetPlatformIO().Textures.push_back(texture.get());
                    }
                }
                for (auto &texture : retiredIcons_) {
                    if (!ImGui::GetPlatformIO().Textures.contains(texture.get())) {
                        ImGui::GetPlatformIO().Textures.push_back(texture.get());
                    }
                }
                // NewFrame前に作られた画像もBackendの停止対象へ含める。
                for (auto &texture : materialPreviews_) {
                    if (texture && !ImGui::GetPlatformIO().Textures.contains(texture.get()))
                        ImGui::GetPlatformIO().Textures.push_back(texture.get());
                }
                for (auto &[key, entry] : previews_) {
                    static_cast<void>(key);
                    if (!ImGui::GetPlatformIO().Textures.contains(entry.texture.get())) {
                        ImGui::GetPlatformIO().Textures.push_back(entry.texture.get());
                    }
                }
                ImGui_ImplDX12_Shutdown();
                ImGui_ImplWin32_Shutdown();
                initialized_ = false;
            }
            if (ImGui::GetCurrentContext() != nullptr) {
                UI::ClearEditorIcons();
                UI::ClearEditorIconTheme();
                for (auto &[key, texture] : icons_) {
                    static_cast<void>(key);
                    ImGui::UnregisterUserTexture(texture.get());
                }
                icons_.clear();
                for (auto &texture : retiredIcons_) {
                    ImGui::UnregisterUserTexture(texture.get());
                }
                retiredIcons_.clear();
                for (auto &[key, entry] : previews_) {
                    static_cast<void>(key);
                    ImGui::UnregisterUserTexture(entry.texture.get());
                }
                previews_.clear();
                for (auto& texture : materialPreviews_) {
                    if (texture) ImGui::UnregisterUserTexture(texture.get());
                    texture.reset();
                }
                ImGui::DestroyContext();
            }
            // GraphicsSystemはShutdown前にGPU idleを保証するため、ここで安全に全slotを返せる。
            if (descriptors_ != nullptr) {
                for (const auto &allocation : allocations_) {
                    static_cast<void>(descriptors_->Free(allocation));
                }
            }
            allocations_.clear();
            descriptors_ = nullptr;
        }

        bool ImGuiRenderer::HandleWindowMessage(void *const window, const uint32_t message, const uintptr_t wParam,
                                                const intptr_t lParam) noexcept {
            if (ImGui::GetCurrentContext() == nullptr) {
                return false;
            }
            return ImGui_ImplWin32_WndProcHandler(static_cast<HWND>(window), message, static_cast<WPARAM>(wParam),
                                                  static_cast<LPARAM>(lParam)) != 0;
        }

#if 0
	void ImGuiRenderer::AllocateDescriptor(ImGui_ImplDX12_InitInfo* const info, D3D12_CPU_DESCRIPTOR_HANDLE* const cpu, D3D12_GPU_DESCRIPTOR_HANDLE* const gpu) {
		auto* self = static_cast<ImGuiRenderer*>(info->UserData);
		auto result = self->descriptors_->Allocate();
		if(!result) {
			*cpu = {};
			*gpu = {};
			NEXUS_LOG_ERROR("ImGui", "Shared CBV/SRV/UAV descriptor heap is exhausted.");
			return;
		}
		self->allocations_.push_back(*result);
		*cpu = result->cpuHandle;
		*gpu = result->gpuHandle;
	}

	void ImGuiRenderer::FreeDescriptor(ImGui_ImplDX12_InitInfo* const info, const D3D12_CPU_DESCRIPTOR_HANDLE cpu, const D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
		auto* self = static_cast<ImGuiRenderer*>(info->UserData);
		// 実行中はGPU参照中の可能性があるためslotを保持し、GPU idle後のShutdownで一括解放する。
		// 現段階のDemo/Font用途では再生成頻度が低く、危険な即時再利用を避けることを優先する。
		static_cast<void>(cpu);
		static_cast<void>(gpu);
		static_cast<void>(self);
	}
#endif
} // namespace NexusEngine
