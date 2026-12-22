#include "EditorApplicationParts.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Graphics/Shadow/ShadowSystem.h"
#include "Graphics/RayTracing/OpticalSystem.h"

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////
    bool EditorPreviewExtraction::ExtractStudio(EditorApplication& app, Level* studioLevel) {
        bool studioExtracted = false;
        bool studioSceneFailed = false;
        if(studioLevel) {
            // Studioの視点は専用カメラで作るため、プレビュー対象の主カメラは抽出しない。
            auto result = app.extractor_.ExtractInto(*studioLevel->GetScene(), 16.0f / 9, app.cameraPreviewScene_, false);
            if(result) {
                app.cameraPreviewScene_.materialTime = app.workspace_->AnimationStudio().time;
                app.workspace_->AnimationStudio().PreparePreviewCamera(*studioLevel, app.cameraPreviewScene_);
                studioExtracted = app.cameraPreviewScene_.camera.has_value();
            } else {
                studioSceneFailed = true;
                app.session_.Diagnostics().Set("animationStudio.preview.scene", result.error().GetMessageText(), true);
            }
        }
        if(!studioSceneFailed) {
            app.session_.Diagnostics().Resolve("animationStudio.preview.scene");
        }
        return studioExtracted;
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    Result<void> EditorPreviewExtraction::PrepareCamera(EditorApplication& app, bool extracted, bool studioExtracted) {
        const bool previewRequested = studioExtracted || (extracted && app.graphicsSystem_ && app.workspace_ && app.session_.GetCameraPreview().IsValid() && app.workspace_->Viewport().IsCameraPreviewVisible());
        if(app.graphicsSystem_) {
            auto prepared = app.PrepareCameraPreview(previewRequested);
            if(!prepared) {
                return prepared;
            }
        }
        // Studio用のモデル資源が揃うまでは共有ターゲットをSceneカメラに使える。
        const bool studioReady = studioExtracted && app.graphicsSystem_ && app.cameraPreviewRenderer_ &&
            !app.previewState_.previewInitializationFailed_ && app.previewState_.previewAssetRevision_ == app.uploadedAssetRevision_ &&
            app.resolvedAssetRequestRevision_ == app.assetRequestRevision_;
        const auto content = app.workspace_ ? app.workspace_->ContentServices() : nullptr;
        const bool materialPreview = content && !content->materialPreviewRequest.empty() && !app.session_.IsPlaying();
        if (app.graphicsSystem_) {
            app.graphicsSystem_->SetCameraPreviewExposure(studioReady && materialPreview ?
                std::optional{content->materialPreviewExposure} : std::nullopt);
        }
        if (content) {
            const bool drawable = studioReady && materialPreview && !app.cameraPreviewScene_.primitives.empty() &&
                app.cameraPreviewScene_.primitives.front().nodeEnd != 0;
            content->materialPreviewRendered = drawable ? content->materialPreviewRequest : std::string{};
            // 非同期処理が終了しても範囲を解決できない場合には、待機表示を続けない。
            if (drawable) {
                content->previewFailure.clear();
            } else if (studioReady && materialPreview && content->previewFailure.empty()) {
                content->previewFailure = "No drawable mesh. Check the model and material references.";
            }
        }
        if(app.cameraPreviewRenderer_) {
            app.cameraPreviewRenderer_->SetSkeletonPreview(studioReady && !materialPreview && app.workspace_->AnimationStudio().previewBones);
        }
        if(studioReady) {
            app.workspace_->Viewport().SetStudioPreviewRendering(!materialPreview);
            app.graphicsSystem_->SetCameraPreviewActive(true);
        } else if(extracted && app.graphicsSystem_ && app.workspace_ && app.session_.GetCameraPreview().IsValid()) {
            auto camera = app.session_.ResolveCameraPreview(16.0f / 9.0f);
            if(!camera) app.session_.Diagnostics().Set("preview.camera", camera.error().GetMessageText(), true);
            else {
                app.session_.Diagnostics().Resolve("preview.camera");
                if(app.workspace_->Viewport().IsCameraPreviewVisible()) {
                    app.cameraPreviewScene_ = app.renderScene_;
                    app.cameraPreviewScene_.meshletDebugGameViewProjection.reset();
                    app.cameraPreviewScene_.grid = MakeEditorPreviewFloor();
                    app.cameraPreviewScene_.camera = *camera;
                    for(auto& item : app.cameraPreviewScene_.primitives) item.selected = false;
                    if(app.previewState_.previewAssetRevision_ != app.uploadedAssetRevision_) app.previewState_.previewInitializationFailed_ = false;
                    if(app.cameraPreviewRenderer_ && !app.previewState_.previewInitializationFailed_) {
                        // 設定値は主ビューと揃え、GPU資源と履歴はプレビュー側で独立して保持する。
                        if(app.shadows_) static_cast<void>(app.cameraPreviewRenderer_->GetShadows().SetSettings(app.shadows_->GetSettings()));
                        if(app.optics_) static_cast<void>(app.cameraPreviewRenderer_->GetOptics().SetSettings(app.optics_->GetSettings()));
                        if(app.materialRenderer_) {
                            const auto materials = app.materialRenderer_->GetOpticalMaterials();
                            for(size_t i=0; i<materials.size(); ++i)
                                static_cast<void>(app.cameraPreviewRenderer_->SetOpticalMaterial(static_cast<uint32_t>(i), materials[i].optics));
                        }
                        app.graphicsSystem_->SetCameraPreviewActive(true);
                    }
                }
            }
        } else {
            app.session_.Diagnostics().Resolve("preview.camera");
            if(!previewRequested) {
                app.previewState_.previewInitializationFailed_ = false;
                app.session_.Diagnostics().Resolve("preview.renderer");
            }
        }
        return {};
    }
} // namespace NexusEngine
