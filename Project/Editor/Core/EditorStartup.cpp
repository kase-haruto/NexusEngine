#include "EditorApplicationParts.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Runtime/Application/ProjectSettings.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Foundation/Reflection/ReinstancingService.h"
#include <algorithm>
#include <cctype>

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorStartup::CreateScene(EditorApplication& app, const std::filesystem::path &assetDirectory,
                                                const std::filesystem::path &startupLevel) {
        app.imguiRenderer_.SetFontDirectory(app.paths_.engineRoot / "Resources/Assets/Fonts");
        app.imguiRenderer_.SetIconDirectory(app.paths_.engineRoot / "Resources/Editor/Icons");
        app.editPose_.reset();
        app.previewLibrary_.reset();
        app.reportedAssetErrors_.clear();
        // Sceneが使用するモデルとClipを選択する。GPU初期化前にもCPUだけで構築できる。
        app.modelPose_.Shutdown();
        app.session_.Close();

        if (app.paths_.projectRoot.empty() || app.paths_.engineRoot.empty()) {
            return std::unexpected(
                Error(ErrorCategory::FileSystem, 150, "Editor requires explicit project and engine roots."));
        }
        EditorSettingsStore bootSettings;
        bootSettings.Load(app.paths_.projectRoot, app.paths_.project.get());
        auto levelPath = ResolveProjectPath(
            app.paths_.projectRoot, startupLevel.empty()
                                    ? std::filesystem::path{ConvertString(bootSettings.project.startupLevel)}
                                    : startupLevel);
        if (!levelPath) {
            return std::unexpected(levelPath.error());
        }
        auto resourceRoot = app.session_.SetResourceRoot(app.paths_.projectRoot);
        if (!resourceRoot) {
            return resourceRoot;
        }
        auto levelResult = app.session_.Open(*levelPath);
        if (!levelResult) {
            return levelResult;
        }

        // 旧参照を使うLevelだけ、ホストから注入した互換モデルを準備する。
        auto startupAsset = std::make_shared<ModelAssetData>();
        bool usesStartup = false;
        app.session_.GetLevel()->GetScene()->ForEach<PrimitiveRenderComponent>(
            [&](Entity, const PrimitiveRenderComponent &item) {
                usesStartup |= item.shape == PrimitiveShape::Asset && item.meshAsset == kStartupModelAssetReference;
            });
        if (usesStartup) {
            if (!app.startupLoader_) {
                return std::unexpected(
                    Error(ErrorCategory::Resource, 49, "Level uses :startup without a startup asset loader."));
            }
            auto asset = app.startupLoader_();
            if (!asset) {
                return std::unexpected(asset.error());
            }
            *startupAsset = std::move(*asset);
        }
        app.modelAsset_ = startupAsset;
        auto poseResult = app.modelPose_.Initialize(*app.modelAsset_);
        app.modelLibrary_ =
            std::make_unique<ModelAssetLibrary>(std::move(startupAsset), assetDirectory, app.startupLoader_,
                app.paths_.engineRoot / "EngineContent");
        app.session_.SetMaterialContentRoots(assetDirectory, app.paths_.engineRoot / "EngineContent");
        if (!app.session_.SetPhysicsModelSource([&app](std::string_view reference) {
                return app.modelLibrary_->Model(std::string(reference));
            })) {
            return std::unexpected(
                Error(ErrorCategory::Resource, 260, "Cannot configure Editor collision model assets."));
        }
        app.uploadedAssetRevision_ = app.modelLibrary_->Revision();
        ++app.renderAssetPublication_;
        if (!poseResult) {
            return poseResult;
        }

        app.renderScene_.ambientIrradiance = {1.5f, 1.8f, 2.4f}; // HDR未指定時の遠方環境の照度
        app.renderScene_.globalIllumination.enabled = false;
        app.renderScene_.bakedLighting.enabled = false;
        app.renderScene_.ddgi.enabled = bootSettings.editor.giMode == "DDGI";
        app.renderScene_.bakedLighting.cachePath =
            app.paths_.projectRoot / "Generated/Lighting" / (levelPath->stem().wstring() + L".nxgi");
        return app.session_.GetLevel()->Update(0.0f);
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorStartup::Initialize(EditorApplication& app, const GraphicsRenderExtensionContext &context) {
        if (!context.graphicsSystem)
            return std::unexpected(Error(ErrorCategory::Graphics, 102, "Editor viewport requires GraphicsSystem."));
        auto viewportResult = context.graphicsSystem->EnableSceneViewport();
        if (!viewportResult)
            return viewportResult;
        // UIはBackBuffer、Sceneは専用RT/Depthへ描くため、UI PSOにDepth形式を要求しない。
        auto uiContext = context;
        uiContext.depthStencilFormat = DepthStencilFormat::None;
        auto rendererResult = app.imguiRenderer_.Initialize(uiContext);
        if (!rendererResult) {
            app.session_.Close();
            return rendererResult;
        }

        auto guiResult = app.guiContext_.Initialize({.textureProvider = &app.imguiRenderer_});
        if (!guiResult) {
            app.imguiRenderer_.Shutdown();
            app.session_.Close();
            return guiResult;
        }

        app.graphicsSystem_ = context.graphicsSystem;
        auto workspaceResult =
            app.CreateWorkspace(static_cast<float>(GetDpiForWindow(static_cast<HWND>(context.nativeWindow))) / 96.0f);
        if (!workspaceResult) {
            app.Shutdown();
            return workspaceResult;
        }
        ReinstancingService::Get().Register(
            {"Editor", &app,
             [](void *context) {
                 return static_cast<EditorApplication *>(context)->CaptureReinstancing();
             },
             [](void *context) noexcept {
                 static_cast<EditorApplication *>(context)->ReleaseReinstancing();
             },
             [](void *context, const ReflectionValue &snapshot) {
                 static_cast<EditorApplication *>(context)->RestoreReinstancing(snapshot);
             }});
        return {};
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorStartup::BuildWorkspace(EditorApplication& app, float dpiScale) {
        app.workspace_ = std::make_unique<EditorWorkspace>(app.session_);
        app.workspace_->Initialize(app.paths_.projectRoot, app.editorExtensions_, app.paths_.engineRoot,
            app.paths_.project.get(),
            [graphics = app.graphicsSystem_] { return graphics->IsVSyncEnabled(); },
            [graphics = app.graphicsSystem_](bool enabled) { graphics->SetVSyncEnabled(enabled); });
        app.workspace_->SetDpiScale(dpiScale);
        app.workspace_->ViewportEditor().SetModel(*app.modelAsset_, app.modelPose_);
        // 表示中はpath解決も再走査しない。失敗もcacheし、明示Refreshでだけ更新する。
        auto previewPaths = std::make_shared<std::map<std::string, std::string>>();
        auto previewGeneration = std::make_shared<size_t>(0);
        app.workspace_->AssetEditor().Configure(
            app.modelLibrary_->Root(),
            [&app](const std::filesystem::path &path, bool texture) -> Result<std::string> {
                auto reference = texture ? app.modelLibrary_->TextureReference(path) : app.modelLibrary_->Reference(path);
                if (!reference)
                    return std::unexpected(reference.error());
                // 選択確定ではパスと形式だけを検証し、重いデコードは準備スレッドで行う。
                auto extension = AssetCatalog::Utf8(path.extension());
                std::ranges::transform(extension, extension.begin(), [](unsigned char c) {
                    return static_cast<char>(std::tolower(c));
                });
                const bool supported =
                    texture ? extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
                                  extension == ".bmp" || extension == ".tif" || extension == ".tiff"
                            : extension == ".gltf" || extension == ".glb" || extension == ".obj";
                if (!supported)
                    return std::unexpected(Error(ErrorCategory::Resource, 130, "Unsupported asset format."));
                return reference;
            },
            [&app](const std::string &reference) -> const ModelAssetData * {
                return app.modelLibrary_->FindModel(reference);
            },
            [&app, previewPaths, previewGeneration](const std::string &path, bool texture,
                                                    int node) -> ImTextureRef {
                const std::filesystem::path file(reinterpret_cast<const char8_t*>(path.c_str()));
                if (!texture && file.extension() == ".nxprefab") {
                    const auto key = "prefab:" + path + ":generation:" + std::to_string(*previewGeneration);
                    return app.RequestAssetPreview(key, {}, false, -1, file);
                }
                const auto extension = file.extension();
                if (!texture && (extension == ".nxmat" || extension == ".nxmatinstance" || extension == ".nxmattemplate")) {
                    const auto key = "material-sphere:" + path + ":generation:" + std::to_string(*previewGeneration);
                    auto found = previewPaths->find(key);
                    if (found == previewPaths->end()) {
                        std::string reference;
                        if (const auto service = app.workspace_->ContentServices()) {
                            if (const auto index = service->RootFor(file)) {
                                const auto& root = service->roots[*index];
                                if (root.id == "Content" || root.engine)
                                    reference = (root.engine ? "engine://" : "") +
                                        AssetCatalog::Utf8(file.lexically_relative(root.catalog->Root()));
                            }
                        }
                        found = previewPaths->emplace(key, std::move(reference)).first;
                    }
                    return app.RequestMaterialThumbnail(key, found->second);
                }
                if (!texture && extension == ".mat") return {};
                auto found = previewPaths->find(path);
                if (found == previewPaths->end()) {
                    std::string reference;
                    if (path == kStartupModelAssetReference && !texture) {
                        reference = path;
                    } else if (!path.empty()) {
                        const auto input = std::filesystem::path(reinterpret_cast<const char8_t *>(path.c_str()));
                        const auto resolved = texture ? app.modelLibrary_->TextureReference(input) :
                            app.modelLibrary_->Reference(input);
                        if (resolved) {
                            reference = *resolved;
                        }
                    }
                    found = previewPaths->emplace(path, std::move(reference)).first;
                }
                if (found->second.empty()) {
                    return {};
                }
                const auto key = std::string(texture ? "texture:" : "mesh:") + found->second + ":" +
                                 std::to_string(node) + ":generation:" + std::to_string(*previewGeneration);
                return app.RequestAssetPreview(key, found->second, texture, node);
            },
            [&app, previewPaths, previewGeneration] {
                previewPaths->clear();
                ++*previewGeneration;
                ++app.materialThumbnailGeneration_;
                for (auto& slot : app.materialThumbnailSlots_) slot = {};
                app.retainedThumbnailRequest_.reset();
                app.failedThumbnails_.clear();
                app.previewLibrary_.reset();
                if (app.modelLibrary_) {
                    app.modelLibrary_->InvalidateContent();
                }
                app.assetBuildCancellation_.request_stop();
                ++app.assetRequestRevision_;
                app.resolvedAssetRequestRevision_ = 0;
                app.failedAssetRequestRevision_ = 0;
            }, app.paths_.engineRoot / "EngineContent");

        app.workspace_->AssetEditor().ConfigureExternalRefresh([&app, previewPaths, previewGeneration] {
            previewPaths->clear();
            ++*previewGeneration;
            app.failedThumbnails_.clear();
            // 通知だけではSceneのGPU資源を作り直さない。表示されたthumbnailを一つずつ準備する。
            if (app.modelLibrary_) {
                app.previewLibrary_ = std::make_unique<ModelAssetLibrary>(std::make_shared<ModelAssetData>(),
                    app.modelLibrary_->Root(), ModelAssetLibrary::ReloadStartup{}, app.paths_.engineRoot / "EngineContent");
            }
        });

        if (!app.workspace_->Viewport().AttachLocalPreview(
                app.imguiRenderer_, ImGuiRenderer::SceneViewportTexture,
                [graphics = app.graphicsSystem_](uint32_t width, uint32_t height) {
                    return graphics->RequestSceneViewportSize(width, height);
                })) {
            return std::unexpected(
                Error(ErrorCategory::Graphics, 103, "Failed to connect local scene viewport."));
        }
        // 設定パネルはGPU資源を所有せず、アプリが持つ設定をここで接続する。
        app.workspace_->SetRenderingSettingsDrawer([&app](const LocalizationService& text) {
            EditorRendererDiagnostics::DrawRenderingSettings(app, text);
        });
        app.workspace_->Viewport().SetCameraPreviewTexture(ImGuiRenderer::CameraPreviewTexture);
        if(const auto* document = app.session_.GetLevelDocument()) {
            app.projectThumbnail_.Initialize(app.paths_, document->GetFilePath().value_or(std::filesystem::path{}));
            if(app.projectThumbnail_.Enabled()) {
                app.workspace_->Documents().EnableSavePreview();
            }
        }

        return {};
    }
} // namespace NexusEngine
