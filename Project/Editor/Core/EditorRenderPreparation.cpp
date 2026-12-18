#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "EditorApplicationParts.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Foundation/Logging/Logger.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace NexusEngine {
namespace {
DecodedImage MaterialSphereTile(const DecodedImage& image) {
    constexpr uint32_t size = 160;
    if (!image.width || !image.height ||
        image.rgbaPixels.size() != static_cast<size_t>(image.width) * image.height * 4) return {};
    const auto crop = std::min(image.width, image.height);
    const auto left = (image.width - crop) / 2, top = (image.height - crop) / 2;
    DecodedImage tile{size, size, std::vector<uint8_t>(size * size * 4)};
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const size_t start = (static_cast<size_t>(top + (2*y+1)*crop/(2*size)) * image.width +
                left + (2*x+1)*crop/(2*size)) * 4;
            std::memcpy(&tile.rgbaPixels[(y * size + x) * 4], &image.rgbaPixels[start], 4);
        }
    }
    return tile;
}
struct PreviewBounds {
    Vector3 center{};
    float diameter = 1.f;
};

PreviewBounds MeasurePreviewModel(const ModelAssetLibrary& library, const std::string& reference) {
    // 形状の走査は読み込み済みスナップショットの交代時だけ実行する。
    static thread_local std::weak_ptr<const ModelAssetData> previous;
    static thread_local std::string previousReference;
    static thread_local PreviewBounds bounds;
    const auto snapshot = library.SharedSnapshot();
    if (previous.lock() == snapshot && previousReference == reference) {
        return bounds;
    }
    const auto* model = library.FindModel(reference);
    if (!model) {
        return {};
    }
    previous = snapshot;
    previousReference = reference;
    bounds = {};
    ModelInstance pose;
    if (!pose.Initialize(*model)) {
        return bounds;
    }
    constexpr float limit = (std::numeric_limits<float>::max)();
    Vector3 low{limit, limit, limit}, high{-limit, -limit, -limit};
    for (size_t index = 0; index < model->nodes.size(); ++index) {
        const auto& matrix = pose.GetNodeWorldTransforms()[index];
        for (const auto meshIndex : model->nodes[index].meshIndices) {
            const auto& mesh = model->meshes[meshIndex];
            if (mesh.vertexStride < sizeof(ModelVertex)) {
                continue;
            }
            const size_t count = mesh.vertexData.size() / mesh.vertexStride;
            for (size_t vertex = 0; vertex < count; ++vertex) {
                std::array<float, 3> position{};
                std::memcpy(position.data(), mesh.vertexData.data() + vertex * mesh.vertexStride, sizeof(position));
                const auto coordinate = [&](int axis) {
                    return position[0] * matrix.At(0, axis) + position[1] * matrix.At(1, axis) +
                        position[2] * matrix.At(2, axis) + matrix.At(3, axis);
                };
                const Vector3 point{coordinate(0), coordinate(1), coordinate(2)};
                low = {std::min(low.x, point.x), std::min(low.y, point.y), std::min(low.z, point.z)};
                high = {std::max(high.x, point.x), std::max(high.y, point.y), std::max(high.z, point.z)};
            }
        }
    }
    if (low.x <= high.x && low.y <= high.y && low.z <= high.z) {
        const auto extent = high - low;
        const float diameter = std::sqrt(extent.x * extent.x + extent.y * extent.y + extent.z * extent.z);
        if (std::isfinite(diameter)) {
            bounds = {low + extent * .5f, std::max(.001f, diameter)};
        }
    }
    return bounds;
}
} // namespace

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
            const bool saved = app.previewState_.animationSavedRevision_ != studio.savedRevision;
            const bool rigSaved = app.previewState_.rigSavedRevision_ != app.workspace_->AnimationRig().SavedRevision();
            // 停止時に破棄したClip overrideは、同じドラフトを再開する場合も登録し直す。
            const bool previewToggled = app.previewState_.animationPreviewWasActive_ != nativePreview;
            if(saved || rigSaved || previewToggled || (nativePreview && app.previewState_.animationStudioRevision_ != studio.revision)) {
                app.modelLibrary_->InvalidateAnimations();
                if(nativePreview) {
                    auto applied = app.modelLibrary_->PreviewAnimation(AnimationStudioDocument::PreviewClipReference(),
                        std::get<AnimationClipDocument>(studio.value));
                    studio.Report(applied);
                }
                if(auto* active = app.session_.GetPreviewLevel(); active && !nativePreview) {
                    active->Animations().Invalidate();
                }
                app.previewState_.animationStudioRevision_ = studio.revision;
                app.previewState_.animationSavedRevision_ = studio.savedRevision;
                app.previewState_.rigSavedRevision_ = app.workspace_->AnimationRig().SavedRevision();
                app.previewState_.animationPreviewWasActive_ = nativePreview;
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
        if (app.session_.IsPlaying()) {
            app.renderScene_.materialTime = static_cast<float>(preview->GetScene()->Time().elapsed);
        } else if (app.session_.HasAnimationPreview() && app.workspace_) {
            app.renderScene_.materialTime = app.workspace_->AnimationStudio().time;
        } else {
            app.renderScene_.materialTime.reset();
        }
        const auto content = app.workspace_ ? app.workspace_->ContentServices() : nullptr;
        const bool materialPreview = content && !content->materialPreviewRequest.empty() && !app.session_.IsPlaying();
        const auto thumbnailNow = std::chrono::steady_clock::now();
        if (app.materialThumbnailJob_ && app.materialThumbnailJob_->capturePending && app.graphicsSystem_) {
            if (auto capture = app.graphicsSystem_->CollectCameraPreviewCapture()) {
                auto tile = MaterialSphereTile(*capture);
                const auto& job = *app.materialThumbnailJob_;
                if (job.generation == app.materialThumbnailGeneration_) {
                    if (tile.width) {
                        app.imguiRenderer_.StoreMaterialPreview(job.slot, tile);
                        app.materialThumbnailSlots_[job.slot] = {job.key, thumbnailNow};
                        NEXUS_LOG_DEBUG("ContentThumbnail", "Captured material sphere: " + job.reference);
                    } else {
                        app.failedThumbnails_.insert(job.key);
                    }
                }
                app.materialThumbnailJob_.reset();
                app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::milliseconds(400);
            }
        }
        if (app.materialThumbnailJob_ && !app.materialThumbnailJob_->capturePending &&
            (app.materialThumbnailJob_->generation != app.materialThumbnailGeneration_ ||
                thumbnailNow - app.materialThumbnailJob_->started > std::chrono::seconds(12))) {
            app.materialThumbnailJob_.reset();
            app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::seconds(1);
        }
        const bool thumbnail = app.materialThumbnailJob_ && !app.materialThumbnailJob_->capturePending &&
            !materialPreview && !studioLevel && !app.session_.IsPlaying() && app.graphicsSystem_ &&
            !(app.workspace_ && app.session_.GetCameraPreview().IsValid() &&
                app.workspace_->Viewport().IsCameraPreviewVisible());
        bool studioExtracted = false;
        if (thumbnail) {
            auto& scene = app.cameraPreviewScene_;
            scene = RenderScene{};
            auto& camera = scene.camera.emplace();
            camera.viewMatrix = *TryInverse(MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{0, 0, -1.7f}));
            camera.projectionMatrix = MakePerspectiveFovMatrix(.75f, 16.f / 9.f, .05f, 10.f);
            camera.viewProjectionMatrix = Multiply(camera.viewMatrix, camera.projectionMatrix);
            scene.environment.intensity = .65f;
            scene.materialTime = 0.f;
            scene.directionalLight.direction = {-.4f, .65f, -.8f};
            scene.directionalLight.intensity = 2.5f;
            auto& sphere = scene.primitives.emplace_back();
            sphere.sourceObject = {1};
            sphere.worldMatrix = MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{});
            sphere.shape = PrimitiveShape::Sphere;
            sphere.staticLighting = false;
            sphere.materialAsset = app.materialThumbnailJob_->reference;
            app.retainedThumbnailRequest_ = ModelAssetLibrary::Request::FromItem(sphere);
        } else if (materialPreview) {
            // 共通カメラターゲットを使い、シーンに試作用のEntityを作成しない。
            auto& scene = app.cameraPreviewScene_;
            scene = RenderScene{};
            auto& camera = scene.camera.emplace();
            constexpr PrimitiveShape shapes[]{PrimitiveShape::Sphere, PrimitiveShape::Cube, PrimitiveShape::Plane,
                PrimitiveShape::Asset, PrimitiveShape::Cylinder};
            constexpr LightingDebugMode channels[]{LightingDebugMode::Final, LightingDebugMode::BaseColor,
                LightingDebugMode::Roughness, LightingDebugMode::Metallic,
                LightingDebugMode::Normal, LightingDebugMode::Emissive, LightingDebugMode::AO, LightingDebugMode::UVChecker};
            const auto shape = shapes[content->materialPreviewShape];
            const float scale = content->materialPreviewScale;
            const bool compare = content->materialPreviewBaseline.has_value();
            const auto bounds = shape == PrimitiveShape::Asset && app.modelLibrary_ ?
                MeasurePreviewModel(*app.modelLibrary_, content->materialPreviewModel) : PreviewBounds{};
            const float framing = bounds.diameter * scale;
            // 実寸投影のScaleとカメラのZoomは独立させ、Scale 50でも画角内に維持する。
            const float distance = (compare ? 3.2f : 2.3f) * framing * content->materialPreviewDistance;
            const bool plane = shape == PrimitiveShape::Plane;
            const auto asVector = [](const std::array<float, 3>& value) { return Vector3{value[0], value[1], value[2]}; };
            const float pitch = std::clamp(content->materialPreviewPitch + (plane ? .78539816f : 0.f), -1.45f, 1.45f);
            const auto forward = UI::PreviewOrbitForward(content->materialPreviewYaw, pitch);
            const Vector3 position = content->materialPreviewPan * framing -
                forward * distance + asVector(content->materialPreviewCameraPosition);
            const Quaternion rotation = Quaternion::FromEulerRadians(
                asVector(content->materialPreviewCameraRotation) + Vector3{pitch, content->materialPreviewYaw, 0});
            const auto objectRotation = Quaternion::FromEulerRadians(asVector(content->materialPreviewRotation));
            camera.viewMatrix = *TryInverse(MakeAffineMatrix(Vector3::One(), rotation, position));
            scene.environment.debugMode = channels[content->materialPreviewChannel];
            scene.environment.intensity = content->materialPreviewAmbient;
            scene.materialTime = content->materialPreviewTime;
            camera.projectionMatrix = MakePerspectiveFovMatrix(.75f, 16.f / 9.f, .05f * framing, 10.f * framing);
            camera.viewProjectionMatrix = Multiply(camera.viewMatrix, camera.projectionMatrix);
            scene.directionalLight.direction = content->materialPreviewLight;
            scene.directionalLight.intensity = content->materialPreviewLightIntensity;
            const auto addPreview = [&](float x, uint64_t id, const std::optional<ResolvedMaterialAsset>& draft) {
                auto& mesh = scene.primitives.emplace_back();
                mesh.sourceObject = {id};
                mesh.worldMatrix = Multiply(MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{} - bounds.center),
                    MakeAffineMatrix({scale, scale, scale}, objectRotation, asVector(content->materialPreviewPosition) + Vector3{x, 0, 0}));
                mesh.shape = shape;
                if (shape == PrimitiveShape::Asset) {
                    mesh.meshAsset = content->materialPreviewModel;
                }
                mesh.staticLighting = false;
                if (draft) {
                    mesh.assetSurface = draft->surface;
                    mesh.graphProgram = draft->graphProgram;
                    mesh.assetUnlit = draft->unlit;
                    mesh.assetAlphaBlend = draft->alphaBlend;
                    mesh.assetAlphaCutoff = draft->alphaCutoff;
                    mesh.textureProjection = {draft->worldTileSize, draft->projectionSharpness, draft->objectAligned ? 1.f : 0.f, 0};
                    mesh.baseColorTexture = draft->baseColorTexture;
                    mesh.assetTextureMaps = draft->textureMaps;
                    if (shape == PrimitiveShape::Asset) {
                        if (!mesh.baseColorTexture.empty()) {
                            mesh.assetTextureSlot = 0;
                        }
                        mesh.assetTextureMapsSlot = 0;
                    }
                } else {
                    mesh.materialAsset = content->materialPreviewRequest;
                }
            };
            if (compare) {
                addPreview(-.85f * framing, 1, content->materialPreviewBaseline);
            }
            addPreview(compare ? .85f * framing : 0.f, 2, content->materialPreviewDraft);
            studioExtracted = true;
        } else {
            studioExtracted = EditorPreviewExtraction::ExtractStudio(app, studioLevel);
        }
        // Sceneの抽出エラーで独立したPreviewのモデル解決まで止めない。
        if((extracted || studioExtracted || thumbnail) && app.modelLibrary_ && app.graphicsSystem_) {
            if (!extracted) {
                app.renderScene_.primitives.clear();
            }
            std::vector<ModelAssetLibrary::Request> requests;
            std::vector<ModelAssetLibrary::Request> previewRequests;
            requests.reserve(app.renderScene_.primitives.size());
            for(const auto& item : app.renderScene_.primitives) {
                requests.push_back(ModelAssetLibrary::Request::FromItem(item));
            }
            if(studioExtracted || thumbnail) {
                for(const auto& item : app.cameraPreviewScene_.primitives) {
                    previewRequests.push_back(ModelAssetLibrary::Request::FromItem(item));
                }
            }
            // Keep just the last thumbnail request warm. Removing it between every two captures
            // would rebuild the shared asset snapshot twice for each card.
            if (!studioExtracted && !thumbnail && app.retainedThumbnailRequest_ && !app.session_.IsPlaying())
                previewRequests.push_back(*app.retainedThumbnailRequest_);
            auto preparation = app.PrepareAssets(std::move(requests), std::move(previewRequests));
            if(!preparation) return preparation;
            const auto resolveItems = [&](auto& items, bool studio) {
            for(auto& item : items) {
                const auto applied = app.modelLibrary_->ApplyMaterial(item);
                auto range = applied ? app.modelLibrary_->FindRange(item) : std::nullopt;
                if(range) {
                    item.nodeBegin = range->begin; item.nodeEnd = range->end;
                    item.materialBegin = range->materialBegin;
                    item.meshBegin = range->meshBegin;
                    item.resolvedSubmeshes = range->resolvedSubmeshes;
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
                        item.meshBegin = previous->meshBegin;
                        item.resolvedSubmeshes = previous->resolvedSubmeshes;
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
            if(studioExtracted || thumbnail) {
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
        if (thumbnail) {
            auto prepared = app.PrepareCameraPreview(true);
            if (!prepared) return prepared;
            const bool ready = app.resolvedAssetRequestRevision_ == app.assetRequestRevision_;
            const bool failed = app.failedAssetRequestRevision_ == app.assetRequestRevision_ ||
                app.previewState_.previewInitializationFailed_ ||
                (ready && app.cameraPreviewScene_.primitives.front().nodeEnd == 0);
            if (failed) {
                app.retainedThumbnailRequest_.reset();
                app.failedThumbnails_.insert(app.materialThumbnailJob_->key);
                app.materialThumbnailJob_.reset();
                app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::milliseconds(400);
            } else if (ready && app.cameraPreviewRenderer_ &&
                app.previewState_.previewAssetRevision_ == app.uploadedAssetRevision_) {
                app.cameraPreviewRenderer_->SetSkeletonPreview(false);
                app.graphicsSystem_->SetCameraPreviewExposure(0.f);
                app.graphicsSystem_->SetCameraPreviewActive(true);
                app.materialThumbnailJob_->capturePending = app.graphicsSystem_->RequestCameraPreviewCapture();
                if (!app.materialThumbnailJob_->capturePending) app.graphicsSystem_->SetCameraPreviewActive(false);
            }
        } else {
            auto prepared = EditorPreviewExtraction::PrepareCamera(app, extracted.has_value(), studioExtracted);
            if (!prepared) return prepared;
        }
        EditorRendererDiagnostics::CheckPrimaryCameras(app, *preview);
		return {};
	}
} // namespace NexusEngine
