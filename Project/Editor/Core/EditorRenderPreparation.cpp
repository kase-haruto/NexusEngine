#include "EditorApplicationParts.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include <algorithm>
#include <cstdio>

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////
        Result<void> EditorRenderPreparation::Prepare(EditorApplication& app, const uint32_t width, const uint32_t height) {
        if(app.workspace_) {
            app.workspace_->Viewport().SetStudioPreviewRendering(false);
        }
        if(app.workspace_ && app.graphicsSystem_) {
            auto& document=app.workspace_->RenderGraph();
            if(auto graph=document.TakePending()) {
                auto applied=app.graphicsSystem_->SetPostProcessGraph(*graph);
                document.Applied(applied);
            }
            if(document.reloadRequested) {
                document.reloadRequested=false;
                auto reloaded=app.graphicsSystem_->ReloadScreenEffects(); document.Applied(reloaded);
            }
        }
		if(app.sceneGeneration_ != app.session_.Generation()) {
			// 別LevelのEntity番号が一致しても、旧メッシュを仮表示しない。
			app.renderScene_.primitives.clear();
			app.sceneGeneration_ = app.session_.Generation();
			// Probe history and a saved bake belong to one document's geometry/light setup.
			++app.renderScene_.ddgi.revision;
			const LevelLightingSettings lighting = app.session_.GetLevel() ? app.session_.GetLevel()->Lighting().value_or(LevelLightingSettings{}) : LevelLightingSettings{};
			app.renderScene_.ambientIrradiance=lighting.skyIrradiance;
			const auto environmentRevision=app.renderScene_.environment.revision; // Reuse identical baked IBL on Level switches.
			app.renderScene_.environment=lighting.environment;
			app.renderScene_.environment.revision=environmentRevision;
			const auto environmentPath=AssetCatalog::Utf8(lighting.environment.imagePath);
			std::snprintf(app.environmentPath_.data(),app.environmentPath_.size(),"%s",environmentPath.c_str());
			app.renderScene_.ddgi.intensity=lighting.probes.intensity;
			app.renderScene_.ddgi.origin=lighting.probes.origin;
			app.renderScene_.ddgi.spacing=lighting.probes.spacing;
			app.renderScene_.ddgi.counts=lighting.probes.counts;
			app.renderScene_.ddgi.raysPerProbe=lighting.probes.raysPerProbe;
			++app.renderScene_.bakedLighting.revision;
			app.renderScene_.bakedLighting.enabled = false;
			if(const auto* document = app.session_.GetLevelDocument()) {
				auto stem = document->GetFilePath().value_or(std::filesystem::path{"UnsavedLevel"}).stem();
				stem += ".nxgi";
				app.renderScene_.bakedLighting.cachePath = app.paths_.projectRoot / "Generated/Lighting" / stem;
				auto path = AssetCatalog::Utf8(app.renderScene_.bakedLighting.cachePath);
				std::snprintf(app.bakedPath_.data(),app.bakedPath_.size(),"%s",path.c_str());
			}
		}
		if(app.workspace_) {
			const auto& mode = app.workspace_->EditorPreferences().giMode;
			app.renderScene_.ddgi.enabled = mode == "DDGI";
			app.renderScene_.globalIllumination.enabled = mode == "RTGI";
			app.renderScene_.bakedLighting.enabled = mode == "Baked";
		}
		// Level内の参照は保存値を変えず、GPUへ渡すsnapshotだけ絶対化する。
		if(!app.renderScene_.environment.imagePath.empty()) {
			auto image = ResolveProjectPath(app.paths_.projectRoot, app.renderScene_.environment.imagePath);
			if(!image) return std::unexpected(image.error());
			app.renderScene_.environment.imagePath = *image;
		}
		uint32_t sceneWidth = width, sceneHeight = height;
		if(app.graphicsSystem_) {
			// Panelの前frame要求を記録開始前に適用し、CameraとRTに同じaspectを使う。
			auto result = app.graphicsSystem_->PrepareSceneViewport();
			if(!result) return result;
			const auto image = app.graphicsSystem_->GetSceneViewportImage();
			if(image.width && image.height) { sceneWidth = image.width; sceneHeight = image.height; }
		}
		auto* preview = app.session_.GetPreviewLevel();
		if(preview == nullptr || preview->GetScene() == nullptr || sceneHeight == 0) return {};
		const float aspect = static_cast<float>(sceneWidth) / static_cast<float>(sceneHeight);
		if(app.graphicsSystem_) app.graphicsSystem_->SetCameraPreviewActive(false);
        if(app.workspace_ && app.modelLibrary_) {
            auto& studio = app.workspace_->AnimationStudio();
            const auto* previewClip = std::get_if<AnimationClipDocument>(&studio.value);
            // property clipを骨格モデルとして取り込まない。未保存TRSはRuntime bindingだけへ渡す。
            const bool nativePreview = studio.preview && previewClip &&
                EffectiveAnimationClipKind(*previewClip) != AnimationClipKind::Keyframe;
            const bool saved = app.animationSavedRevision_ != studio.savedRevision;
            const bool rigSaved = app.rigSavedRevision_ != app.workspace_->AnimationRig().SavedRevision();
            if(saved || rigSaved || (nativePreview && app.animationStudioRevision_ != studio.revision) || (app.animationPreviewWasActive_ && !nativePreview)) {
                app.modelLibrary_->InvalidateAnimations();
                if(nativePreview) {
                    auto applied = app.modelLibrary_->PreviewAnimation(AnimationStudioDocument::PreviewClipReference(),
                        std::get<AnimationClipDocument>(studio.value));
                    studio.Report(applied);
                }
                if(auto* active = app.session_.GetPreviewLevel(); active && !nativePreview) {
                    active->Animations().Invalidate();
                }
                app.animationStudioRevision_ = studio.revision;
                app.animationSavedRevision_ = studio.savedRevision;
                app.rigSavedRevision_ = app.workspace_->AnimationRig().SavedRevision();
                app.animationPreviewWasActive_ = nativePreview;
                app.assetBuildCancellation_.request_stop();
                ++app.assetRequestRevision_;
                app.resolvedAssetRequestRevision_ = app.failedAssetRequestRevision_ = 0;
            }
        }
		const auto previousPrimitives = app.renderScene_.primitives;
		const auto previousAssetRevision = app.uploadedAssetRevision_;
        auto* studioLevel = app.workspace_ && app.workspace_->AnimationStudio().previewImageVisible && !app.session_.IsPlaying()
            ? app.workspace_->AnimationStudio().PreviewLevel() : nullptr;
        auto extracted = app.extractor_.ExtractInto(*preview->GetScene(), aspect, app.renderScene_,
            (app.session_.IsPlaying() && !(app.workspace_ && app.workspace_->ViewportEditor().IsObservingPlay())) || app.session_.HasAnimationPreview());
        const bool studioExtracted = EditorPreviewExtraction::ExtractStudio(app, studioLevel);
        if(extracted && app.modelLibrary_ && app.graphicsSystem_) {
            std::vector<ModelAssetLibrary::Request> requests;
            std::vector<ModelAssetLibrary::Request> previewRequests;
            requests.reserve(app.renderScene_.primitives.size());
            for(const auto& item : app.renderScene_.primitives) {
                requests.push_back(ModelAssetLibrary::Request::FromItem(item));
            }
            if(studioExtracted) {
                for(const auto& item : app.cameraPreviewScene_.primitives) {
                    previewRequests.push_back(ModelAssetLibrary::Request::FromItem(item));
                }
            }
            auto preparation = app.PrepareAssets(std::move(requests), std::move(previewRequests));
            if(!preparation) return preparation;
            const auto resolveItems = [&](auto& items, bool studio) {
            for(auto& item : items) {
                auto range = app.modelLibrary_->FindRange(item.shape, item.meshAsset, item.baseColorTexture);
                if(range) {
                    item.nodeBegin = range->begin; item.nodeEnd = range->end;
                    item.materialBegin = range->materialBegin;
                    range->ResolveAnimation(item);
                    if(item.shape != PrimitiveShape::Asset) item.nodeIndex = PrimitiveRenderItem::kAllNodes;
                    if(item.nodeIndex != PrimitiveRenderItem::kAllNodes) {
                        if(item.nodeIndex >= range->end - range->begin) item.nodeEnd = 0;
                        else item.nodeIndex += range->begin;
                    }
                } else {
                    // 準備中は同じEntityの旧メッシュを表示し、Transformや選択の編集は継続する。
                    const auto previous = std::ranges::find(previousPrimitives, item.sourceObject, &PrimitiveRenderItem::sourceObject);
                    if(!studio && previous != previousPrimitives.end() && app.uploadedAssetRevision_ == previousAssetRevision) {
                        item.nodeBegin = previous->nodeBegin; item.nodeEnd = previous->nodeEnd;
                        item.nodeIndex = previous->nodeIndex; item.materialBegin = previous->materialBegin;
                        item.animation = previous->animation;
                    } else item.nodeEnd = 0;
                }
                if(!studio && !app.session_.IsPlaying()) for(auto id : app.session_.Selection().All()) {
                    const auto entity = preview->FindEntity(id);
                    const auto local = entity.GetId();
                    item.selected |= entity.IsAlive() && item.sourceObject.value == ((static_cast<uint64_t>(local.generation) << 32) | local.index);
                }
            }
            };
            resolveItems(app.renderScene_.primitives, false);
            if(studioExtracted) {
                resolveItems(app.cameraPreviewScene_.primitives, true);
            }
        }
		if(!extracted) {
			app.session_.Diagnostics().Set("scene", extracted.error().GetMessageText(), true);
			// 描画抽出に失敗したフレームは古い映像を描かず、診断を表示して編集を継続する。
			app.renderScene_.primitives.clear(); app.renderScene_.camera.reset();
		} else app.session_.Diagnostics().Resolve("scene");
        app.renderScene_.screenEffects = preview->ScreenEffects();
        for(auto& effect : app.renderScene_.screenEffects)
            if(effect.shaderPath.is_relative() && !app.paths_.projectRoot.empty()) effect.shaderPath = app.paths_.projectRoot / effect.shaderPath;
        app.renderScene_.grid.enabled = app.workspace_ && app.workspace_->EditorPreferences().grid &&
            (!app.session_.IsPlaying() || app.workspace_->ViewportEditor().IsObservingPlay());
		if(app.workspace_) app.workspace_->ViewportEditor().Prepare(app.renderScene_, aspect);
        if(app.graphicsSystem_ && app.workspace_) {
            const bool ready = extracted && !app.session_.IsPlaying() && !app.assetBuild_.valid() &&
                app.resolvedAssetRequestRevision_ == app.assetRequestRevision_;
            if(app.projectThumbnail_.PrepareCapture(*app.graphicsSystem_, ready)) {
                // HDR Sceneへ直接描くEditor補助だけを撮影Frameから除外する。
                // ImGui/アイコン/GizmoはResolveとコピーの後に別のRTへ描画される。
                app.renderScene_.grid.enabled = false;
                app.renderScene_.debugLines.clear();
                for(auto& item : app.renderScene_.primitives) {
                    item.selected = false;
                }
                app.renderScene_.camera = app.workspace_->ViewportEditor().ResolveEditCamera(aspect);
            }
        }
        auto cameraPrepared = EditorPreviewExtraction::PrepareCamera(app, extracted.has_value(), studioExtracted);
        if(!cameraPrepared) {
            return cameraPrepared;
        }
        EditorRendererDiagnostics::CheckPrimaryCameras(app, *preview);
		return {};
	}
} // namespace NexusEngine
