#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "EditorApplicationParts.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Foundation/Logging/Logger.h"
#include "Platform/Window/WindowDetails.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <execution>
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <limits>

namespace NexusEngine {
namespace {
bool RenderPreparationFlag(const wchar_t* name) noexcept {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(name, value, 2) == 1 && value[0] == L'1';
}
std::optional<bool> RetainedPreparationOverride(const wchar_t* name) noexcept {
    wchar_t value[2]{};
    if (GetEnvironmentVariableW(name, value, 2) == 1 && (value[0] == L'0' || value[0] == L'1'))
        return value[0] == L'1';
    return std::nullopt;
}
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
    bool valid = false;
};

PreviewBounds MeasurePreviewModel(const ModelAssetLibrary& library, const std::string& reference, bool bounded = false) {
    // 形状の走査は読み込み済みスナップショットの交代時だけ実行する。
    static thread_local std::weak_ptr<const ModelAssetData> previous;
    static thread_local std::string previousReference;
    static thread_local bool previousBounded = false;
    static thread_local PreviewBounds bounds;
    const auto snapshot = library.SharedSnapshot();
    if (previous.lock() == snapshot && previousReference == reference && previousBounded == bounded) {
        return bounds;
    }
    const auto* model = library.FindModel(reference);
    if (!model) {
        return {};
    }
    previous = snapshot;
    previousReference = reference;
    previousBounded = bounded;
    bounds = {};
    ModelInstance pose;
    if (!pose.Initialize(*model)) {
        return bounds;
    }
    constexpr float limit = (std::numeric_limits<float>::max)();
    Vector3 low{limit, limit, limit}, high{-limit, -limit, -limit};
    size_t measured = 0;
    for (size_t index = 0; index < model->nodes.size(); ++index) {
        const auto& matrix = pose.GetNodeWorldTransforms()[index];
        for (const auto meshIndex : model->nodes[index].meshIndices) {
            if (meshIndex >= model->meshes.size()) {
                continue;
            }
            const auto& mesh = model->meshes[meshIndex];
            if (mesh.vertexStride < sizeof(ModelVertex)) {
                continue;
            }
            const size_t count = mesh.vertexData.size() / mesh.vertexStride;
            // Do not let a one-shot selected preview scan arbitrary vertex counts on
            // the draw preparation thread. Its CPU card is still an available fallback.
            if (bounded && count > 1000000 - measured) {
                return bounds;
            }
            measured += count;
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
            bounds = {low + extent * .5f, std::max(.001f, diameter), true};
        }
    }
    return bounds;
}
} // namespace

EditorRetainedDrawCache::HitToken::operator bool() const noexcept {
    return entry_ != nullptr;
}

EditorRetainedDrawCache::HitToken EditorRetainedDrawCache::TryApplyReadOnly(
    PrimitiveRenderItem& item, const bool runtimeSource) const {
    HitToken hit;
    if (Eligible(item, runtimeSource)) {
        const auto found = entries_.find(item.sourceObject.value);
        if (found != entries_.end() && Matches(found->second.input, item)) {
            found->second.payload.Apply(item);
            hit.entry_ = &found->second;
        }
    }
    return hit;
}

void EditorRetainedDrawCache::MarkHit(const HitToken hit) noexcept {
    // トークンは非constの所有キャッシュから借用した。並列読取終了後に所有スレッドで訪問を記録する。
    if (hit) {
        const_cast<Entry*>(hit.entry_)->lastSeen = frame_;
    }
}

    ////////////////////////////////////////////////////////////////////////////////////////////
        Result<void> EditorRenderPreparation::Prepare(EditorApplication& app, const uint32_t width, const uint32_t height) {
        static const auto drawOverride = RetainedPreparationOverride(L"NEXUS_TEST_RETAINED_RENDER");
        static const auto requestOverride = RetainedPreparationOverride(L"NEXUS_TEST_RETAINED_REQUESTS");
        const bool optedIn = app.workspace_ && app.workspace_->EditorPreferences().experimentalRetainedRenderPreparation;
        const auto retained = EditorRetainedPreparationMode::Resolve(optedIn, drawOverride, requestOverride);
        const bool retainedSetting = retained.draw;
        const bool retainedRequestSetting = retained.requests;
        if (app.retainedPreparationMode_.Update(retained)) {
            // A live toggle must never reuse editor snapshots spanning the disabled interval.
            // Keep published scene/resources and pending asset work; these caches are CPU scratch only.
            app.retainedDrawCache_.Clear();
            app.retainedAssetRequests_.Clear();
            app.retainedAssetUnion_.Clear();
            app.retainedPriorPrimitives_.clear();
            app.retainedSelectionIds_.clear();
            app.retainedRuntimeSources_.clear();
            app.retainedEditorScene_ = nullptr;
            app.retainedSessionGeneration_ = 0;
            app.retainedPlayEpoch_ = 0;
        }
        // 抽出先の容量を通常は再利用し、QA 比較時の明示的な 0 で従来経路を選ぶ。
        static const bool reuseExtractStorage = [] {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"NEXUS_TEST_REUSE_EXTRACT_STORAGE", value, 2) != 1 || value[0] != L'0';
        }();
        // This exact extraction optimization is always on for the normal Editor path.
        // Only an explicit QA "0" selects the legacy path; "1" and unset/invalid values keep it on.
        static const bool hoistOptionalReads = [] {
            wchar_t value[2] {};
            return GetEnvironmentVariableW(L"NEXUS_TEST_HOIST_EXTRACT_OPTIONAL_READS", value, 2) != 1 || value[0] != L'0';
        }();
        static const bool logPreparation = RenderPreparationFlag(L"NEXUS_TEST_RETAINED_RENDER_LOG");
        using PrepClock = std::chrono::steady_clock;
        const auto nowIfMeasured = [&]() { return logPreparation ? PrepClock::now() : PrepClock::time_point{}; };
        const auto elapsed = [&](PrepClock::time_point start) {
            return logPreparation ? std::chrono::duration<double, std::milli>(PrepClock::now() - start).count() : 0.;
        };
        const auto prepareStarted = nowIfMeasured();
        EditorRetainedDrawCache::Statistics prepStats;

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
            // A legacy project without a selection continues to use this level's authored probe budget.
            if(app.workspace_) {
                if(const auto budgets = app.workspace_->EditorPreferences().rayQualityPreset.Selected()) {
                    const auto applied = EditorRendererDiagnostics::ApplyRayBudgets(app, *budgets);
                    if(!applied) NEXUS_LOG_WARNING("Editor", applied.error().GetMessageText());
                }
            }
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
        app.renderScene_.meshletDebugGameViewProjection.reset();
        auto* preview = app.session_.GetPreviewLevel();
		if(preview == nullptr || preview->GetScene() == nullptr || sceneHeight == 0) {
            if (retainedSetting) app.retainedDrawCache_.Clear();
            if (retainedRequestSetting) {
                app.retainedAssetRequests_.Clear();
                app.retainedAssetUnion_.Clear();
            }
            if (retainedSetting || retainedRequestSetting) app.retainedEditorScene_ = nullptr;
            return {};
        }
        // Play中も抽出済みの入力を照合する。Animation Studioのプレビューは従来の経路を使う。
        const bool retainableView = !app.session_.HasAnimationPreview();
        const bool retainedMain = retainedSetting && retainableView;
        const bool retainedRequests = retainedRequestSetting && retainableView;
        const bool sameScope = app.retainedEditorScene_ == preview->GetScene() &&
            app.retainedSessionGeneration_ == app.session_.Generation() && app.retainedPlayEpoch_ == app.session_.PlayEpoch();
        if (retainedSetting && (!retainedMain || !sameScope)) {
            app.retainedDrawCache_.Clear();
        }
        if (retainedRequestSetting && (!retainedRequests || !sameScope)) {
            app.retainedAssetRequests_.Clear();
            app.retainedAssetUnion_.Clear();
        }
        if (retainedSetting || retainedRequestSetting) {
            app.retainedEditorScene_ = retainedMain || retainedRequests ? preview->GetScene() : nullptr;
            app.retainedSessionGeneration_ = app.session_.Generation();
            app.retainedPlayEpoch_ = app.session_.PlayEpoch();
        }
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
        const auto priorStarted = nowIfMeasured();
        std::vector<PrimitiveRenderItem> previousCopy;
        if (retainedMain) {
            app.retainedPriorPrimitives_.swap(app.renderScene_.primitives);
        } else {
            previousCopy = app.renderScene_.primitives;
        }
        const auto& previousPrimitives = retainedMain ? app.retainedPriorPrimitives_ : previousCopy;
        if (logPreparation) prepStats.priorItemsMs = elapsed(priorStarted);
		const auto previousAssetRevision = app.uploadedAssetRevision_;
        const auto previousAssetPublication = app.renderAssetPublication_;
        auto* studioLevel = app.workspace_ && app.workspace_->AnimationStudio().previewImageVisible && !app.session_.IsPlaying()
            ? app.workspace_->AnimationStudio().PreviewLevel() : nullptr;
        const auto extractStarted = nowIfMeasured();
        auto extracted = app.extractor_.ExtractInto(*preview->GetScene(), aspect, app.renderScene_,
            (app.session_.IsPlaying() && !(app.workspace_ && app.workspace_->ViewportEditor().IsObservingPlay())) || app.session_.HasAnimationPreview(),
            retainedMain ? &app.retainedRuntimeSources_ : nullptr,
            retainedMain && sameScope && reuseExtractStorage, hoistOptionalReads);
        if (logPreparation) prepStats.extractionMs = elapsed(extractStarted);
        if (extracted && app.materialRenderer_ && app.materialRenderer_->AreMeshShadersAvailable() &&
            app.materialRenderer_->GetMeshletSettings().enabled &&
            UsesGameCameraForMeshletDebug(app.materialRenderer_->GetMeshletSettings().visualization)) {
            // 編集パネルのリサイズで判定が揺れないよう、スタンドアロン起動時のアスペクトを使う。
            static const float gameAspect = [] {
                const WindowDetail output;
                return static_cast<float>(output.clientWidth) / static_cast<float>(output.clientHeight);
            }();
            if (auto primary = app.extractor_.ExtractPrimaryCamera(*preview->GetScene(), gameAspect);
                primary && *primary && TryInverse((*primary)->viewProjectionMatrix)) {
                app.renderScene_.meshletDebugGameViewProjection = (*primary)->viewProjectionMatrix;
            }
        }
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
            auto& pending = *app.materialThumbnailJob_;
            if (!pending.captureTimedOut && thumbnailNow - pending.started > std::chrono::seconds(12)) {
                pending.captureTimedOut = true;
                if (pending.generation == app.materialThumbnailGeneration_) {
                    app.failedThumbnails_.insert(pending.key);
                    NEXUS_LOG_WARNING("ContentThumbnail", "Thumbnail readback timed out: " + pending.reference);
                }
                // Keep ownership of the in-flight readback until the existing fence
                // allows collection. A later job must never consume this image.
            }
            if (auto capture = app.graphicsSystem_->CollectCameraPreviewCapture()) {
                auto tile = MaterialSphereTile(*capture);
                const auto& job = *app.materialThumbnailJob_;
                const bool currentModel = job.selectedModel.empty() ||
                    (content && content->selectedModelPreviewTarget == job.selectedModel);
                const bool graphValid = !job.graphCapture || (app.cameraPreviewRenderer_ &&
                    app.cameraPreviewRenderer_->ThumbnailGraphCaptured(job.token) == MaterialPreviewGraphResult::Ready);
                const bool savedMaterial = !job.selectedModel.empty() ||
                    (!app.materialThumbnailNeedsRefresh_ && (!content || !content->appliedMaterialDrafts));
                if (job.generation == app.materialThumbnailGeneration_ && currentModel &&
                    !job.captureTimedOut && savedMaterial) {
                    if (tile.width && graphValid) {
                        app.imguiRenderer_.StoreMaterialPreview(job.slot, tile);
                        app.materialThumbnailSlots_[job.slot] = {job.key, thumbnailNow};
                        if (job.selectedModel.empty()) {
                            if (job.graphCapture) {
                                NEXUS_LOG_INFO("ContentThumbnail", "Captured exact material graph: " + job.reference);
                            } else {
                                NEXUS_LOG_DEBUG("ContentThumbnail", "Captured material sphere: " + job.reference);
                            }
                        } else {
                            NEXUS_LOG_INFO("ContentThumbnail", "Captured selected model: " + job.reference);
                        }
                    } else {
                        app.failedThumbnails_.insert(job.key);
                        NEXUS_LOG_WARNING("ContentThumbnail", graphValid ?
                            "Thumbnail readback failed: " + job.reference :
                            "Material thumbnail capture did not draw the exact graph: " + job.reference);
                    }
                }
                if (app.cameraPreviewRenderer_) {
                    app.cameraPreviewRenderer_->ClearThumbnailGraphValidation();
                }
                app.materialThumbnailJob_.reset();
                app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::milliseconds(400);
            }
        }
        const bool previewPriority = materialPreview || studioLevel || app.session_.IsPlaying() ||
            (app.workspace_ && app.session_.GetCameraPreview().IsValid() &&
                app.workspace_->Viewport().IsCameraPreviewVisible());
        if (app.materialThumbnailJob_ && !app.materialThumbnailJob_->capturePending && previewPriority) {
            // Other previews have priority. Time spent waiting for them is not an
            // attempted material capture or shader compile timeout.
            app.materialThumbnailJob_->started = thumbnailNow;
        }
        const bool materialDraftBlocked = app.materialThumbnailJob_ && app.materialThumbnailJob_->selectedModel.empty() &&
            content && content->appliedMaterialDrafts;
        if (app.materialThumbnailJob_ && !app.materialThumbnailJob_->capturePending &&
            (materialDraftBlocked || app.materialThumbnailJob_->generation != app.materialThumbnailGeneration_ ||
                (!app.materialThumbnailJob_->selectedModel.empty() &&
                    (!content || content->selectedModelPreviewTarget != app.materialThumbnailJob_->selectedModel)) ||
                thumbnailNow - app.materialThumbnailJob_->started > std::chrono::seconds(12))) {
            const auto& job = *app.materialThumbnailJob_;
            const bool current = job.generation == app.materialThumbnailGeneration_ &&
                (job.selectedModel.empty() || (content && content->selectedModelPreviewTarget == job.selectedModel));
            if (current && !materialDraftBlocked && thumbnailNow - job.started > std::chrono::seconds(12)) {
                app.failedThumbnails_.insert(job.key);
                NEXUS_LOG_WARNING("ContentThumbnail", "Thumbnail preparation or Graph warmup timed out: " + job.reference);
            }
            if (app.cameraPreviewRenderer_) {
                app.cameraPreviewRenderer_->ClearThumbnailGraphValidation();
            }
            app.materialThumbnailJob_.reset();
            app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::seconds(1);
        }
        const bool thumbnail = app.materialThumbnailJob_ && !app.materialThumbnailJob_->capturePending &&
            !materialPreview && !studioLevel && !app.session_.IsPlaying() && app.graphicsSystem_ &&
            !(app.workspace_ && app.session_.GetCameraPreview().IsValid() &&
                app.workspace_->Viewport().IsCameraPreviewVisible());
        if (!thumbnail && (!app.materialThumbnailJob_ || !app.materialThumbnailJob_->capturePending) &&
            app.cameraPreviewRenderer_) {
            app.cameraPreviewRenderer_->ClearThumbnailGraphValidation();
        }
        bool studioExtracted = false;
        bool selectedModelBoundsReady = false;
        bool selectedModelSourceReady = false;
        if (thumbnail) {
            auto& scene = app.cameraPreviewScene_;
            scene = RenderScene{};
            auto& camera = scene.camera.emplace();
            const auto& job = *app.materialThumbnailJob_;
            scene.environment.intensity = .65f;
            scene.materialTime = 0.f;
            scene.directionalLight.direction = {-.4f, .65f, -.8f};
            scene.directionalLight.intensity = 2.5f;
            auto& item = scene.primitives.emplace_back();
            item.sourceObject = {1};
            item.staticLighting = false;
            if (job.selectedModel.empty()) {
                camera.viewMatrix = *TryInverse(MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{0, 0, -1.7f}));
                camera.projectionMatrix = MakePerspectiveFovMatrix(.75f, 16.f / 9.f, .05f, 10.f);
                item.worldMatrix = MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{});
                item.shape = PrimitiveShape::Sphere;
                item.materialAsset = job.reference;
            } else {
                // Explicit inspection only. No material override: the actual imported
                // per-submesh PBR/alpha material path is used for the selected model.
                selectedModelSourceReady = app.modelLibrary_->FindModel(job.reference) != nullptr;
                const auto bounds = MeasurePreviewModel(*app.modelLibrary_, job.reference, true);
                selectedModelBoundsReady = bounds.valid;
                constexpr float yaw = -.70f, pitch = .33f;
                const auto forward = UI::PreviewOrbitForward(yaw, pitch);
                const auto rotation = Quaternion::FromEulerRadians(Vector3{pitch, yaw, 0});
                const auto position = forward * (-2.0f * bounds.diameter);
                camera.viewMatrix = *TryInverse(MakeAffineMatrix(Vector3::One(), rotation, position));
                camera.projectionMatrix = MakePerspectiveFovMatrix(.75f, 16.f / 9.f,
                    .02f * bounds.diameter, 10.f * bounds.diameter);
                item.shape = PrimitiveShape::Asset;
                item.meshAsset = job.reference;
                item.worldMatrix = MakeAffineMatrix(Vector3::One(), Quaternion{}, Vector3{} - bounds.center);
            }
            camera.viewProjectionMatrix = Multiply(camera.viewMatrix, camera.projectionMatrix);
            app.retainedThumbnailRequest_ = ModelAssetLibrary::Request::FromItem(item);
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
            const auto requestsStarted = nowIfMeasured();
            std::vector<ModelAssetLibrary::Request> requests;
            std::vector<ModelAssetLibrary::Request> previewRequests;
            auto canonicalRequired = retainedRequests && extracted
                ? app.retainedAssetRequests_.Observe(app.renderScene_.primitives) : nullptr;
            if (!canonicalRequired) {
                if (retainedRequests) {
                    app.retainedAssetRequests_.Clear();
                    app.retainedAssetUnion_.Clear();
                }
                requests.reserve(app.renderScene_.primitives.size());
                for (const auto& item : app.renderScene_.primitives)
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
            if (logPreparation) prepStats.requestsMs = elapsed(requestsStarted);
            const auto assetsStarted = nowIfMeasured();
            auto preparation = app.PrepareAssets(std::move(requests), std::move(previewRequests), std::move(canonicalRequired));
            if (logPreparation) prepStats.prepareAssetsMs = elapsed(assetsStarted);
            if(!preparation) return preparation;
            const bool reuseResolved = retainedMain && extracted && !app.reloadMaterialSources_ &&
                app.retainedRuntimeSources_.size() == app.renderScene_.primitives.size() &&
                app.resolvedAssetRequestRevision_ == app.assetRequestRevision_ && !app.assetBuild_.valid() &&
                app.failedAssetRequestRevision_ != app.assetRequestRevision_;
            // ドラフトや外部依存の変更中は再利用を停止し、公開時に不変グラフと範囲をまとめて切り替える。
            if (reuseResolved) app.retainedDrawCache_.Begin(app.renderAssetPublication_);
            else if (retainedMain) app.retainedDrawCache_.Clear();

            const auto resolveStarted = nowIfMeasured();
            const auto supportedGeometry = [&](const PrimitiveRenderItem& item) {
                // Only run on a successful cold range lookup, not on every exact hit.
                const auto* snapshot = app.modelAsset_.get();
                if (!snapshot || item.nodeBegin >= item.nodeEnd || item.nodeEnd > snapshot->nodes.size()) return false;
                uint32_t begin = item.nodeBegin, end = item.nodeEnd;
                if (item.nodeIndex != PrimitiveRenderItem::kAllNodes) {
                    if (item.nodeIndex < begin || item.nodeIndex >= end) return false;
                    begin = item.nodeIndex;
                    end = begin + 1;
                }
                bool hasMesh = false;
                for (uint32_t node = begin; node < end; ++node) {
                    for (const auto index : snapshot->nodes[node].meshIndices) {
                        if (index >= snapshot->meshes.size()) return false;
                        const auto& mesh = snapshot->meshes[index];
                        if (mesh.skinIndex != MeshAssetData::kNoSkin || mesh.morphTargetCount != 0) return false;
                        hasMesh = true;
                    }
                }
                return hasMesh;
            };
            const auto resolveItems = [&](auto& items, bool studio) {
                constexpr size_t rangeCount = 8;
                static const bool parallelRetained = RetainedPreparationOverride(L"NEXUS_TEST_PARALLEL_RETAINED").value_or(true);
                const bool parallelHits = parallelRetained && !studio && reuseResolved && items.size() >= 2048;
                std::vector<EditorRetainedDrawCache::HitToken> hits;
                if (parallelHits) {
                    // 主シーンは抽出器が世代付きIDごとに1項目を出力し、ここまで項目を追加しない。
                    // 同じIDのmissが先行してキャッシュを更新する経路は、プレビューの処理順を維持する。
                    hits.resize(items.size());
                    const std::array<size_t, rangeCount> ranges{0, 1, 2, 3, 4, 5, 6, 7};
                    std::array<std::exception_ptr, rangeCount> errors;
                    const size_t rangeSize = items.size() / rangeCount;
                    const size_t extra = items.size() % rangeCount;
                    std::for_each(std::execution::par, ranges.begin(), ranges.end(), [&](const size_t range) {
                        try {
                            const size_t begin = range * rangeSize + (std::min)(range, extra);
                            const size_t end = begin + rangeSize + (range < extra ? 1 : 0);
                            for (size_t index = begin; index < end; ++index) {
                                hits[index] = app.retainedDrawCache_.TryApplyReadOnly(
                                    items[index], app.retainedRuntimeSources_[index] != 0);
                            }
                        } catch (...) {
                            errors[range] = std::current_exception();
                        }
                    });
                    for (const auto& error : errors) {
                        if (error) {
                            std::rethrow_exception(error);
                        }
                    }
                    for (const auto hit : hits) {
                        app.retainedDrawCache_.MarkHit(hit);
                    }
                }
                for (size_t index = 0; index < items.size(); ++index) {
                    auto& item = items[index];
                    const bool runtimeSource = reuseResolved && !studio && app.retainedRuntimeSources_[index] != 0;
                    if (!studio && logPreparation) ++prepStats.examined;
                    std::optional<EditorRetainedDrawCache::Input> input;
                    if (parallelHits && hits[index]) {
                        if (logPreparation) {
                            ++prepStats.reused;
                            ++prepStats.skipped;
                        }
                        continue;
                    }
                    if (!studio && reuseResolved && EditorRetainedDrawCache::Eligible(item, runtimeSource)) {
                        if (!parallelHits && app.retainedDrawCache_.TryApply(item, runtimeSource)) {
                            if (logPreparation) {
                                ++prepStats.reused;
                                ++prepStats.skipped;
                            }
                            continue;
                        }
                        if (logPreparation) ++prepStats.dirty;
                        // Capture before ApplyMaterial mutates texture paths/slots or range adjusts node index.
                        input = EditorRetainedDrawCache::Capture(item);
                    } else if (!studio && logPreparation) ++prepStats.bypassed;
                    const auto applied = app.modelLibrary_->ApplyMaterial(item);
                    auto range = applied ? app.modelLibrary_->FindRange(item) : std::nullopt;
                    if (range) {
                        if (!studio && logPreparation) ++prepStats.resolved;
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
                        if (input && supportedGeometry(item))
                            app.retainedDrawCache_.Remember(std::move(*input), item, runtimeSource);
                    } else {
                        // Continue the existing pending-load fallback without arming a retained result.
                        const auto previous = std::ranges::find(previousPrimitives, item.sourceObject, &PrimitiveRenderItem::sourceObject);
                        if (!studio && (!retainedMain || (sameScope && previousAssetPublication == app.renderAssetPublication_)) &&
                            previous != previousPrimitives.end() &&
                            app.uploadedAssetRevision_ == previousAssetRevision) {
                            if (logPreparation) ++prepStats.fallback;
                            item.nodeBegin = previous->nodeBegin; item.nodeEnd = previous->nodeEnd;
                            item.nodeIndex = previous->nodeIndex; item.materialBegin = previous->materialBegin;
                            item.meshBegin = previous->meshBegin;
                            item.resolvedSubmeshes = previous->resolvedSubmeshes;
                            if (retainedMain && app.session_.IsPlaying()) {
                                // 未解決のサンプルには旧範囲のインデックスを適用できない。
                                // 前のポーズを持ち越さず、範囲が揃うまでアニメーションを保留する。
                                item.animation.reset();
                            } else {
                                item.animation = previous->animation;
                            }
                        } else item.nodeEnd = 0;
                    }
                }
            };
            resolveItems(app.renderScene_.primitives, false);
            if (reuseResolved) app.retainedDrawCache_.End();
            if (studioExtracted || thumbnail) resolveItems(app.cameraPreviewScene_.primitives, true);
            if (logPreparation) prepStats.resolveMs = elapsed(resolveStarted);
            const auto selectionStarted = nowIfMeasured();
            if (!app.session_.IsPlaying()) {
                const auto& selected = app.session_.Selection().All();
                const auto selectedObject = [&](const auto& id) -> RenderObjectId {
                    const auto entity = preview->FindEntity(id);
                    if (!entity.IsAlive()) return {};
                    const auto local = entity.GetId();
                    return {(static_cast<uint64_t>(local.generation) << 32) | local.index};
                };
                if (retainedMain) {
                    auto& ids = app.retainedSelectionIds_;
                    ids.clear();
                    for (const auto& id : selected) {
                        if (const auto object = selectedObject(id); object.IsValid()) ids.push_back(object.value);
                    }
                    std::ranges::sort(ids);
                    if (!ids.empty()) for (auto& item : app.renderScene_.primitives)
                        item.selected |= std::ranges::binary_search(ids, item.sourceObject.value);
                } else {
                    for (auto& item : app.renderScene_.primitives) for (const auto& id : selected)
                        item.selected |= selectedObject(id) == item.sourceObject && item.sourceObject.IsValid();
                }
            }
            if (logPreparation) prepStats.selectionMs = elapsed(selectionStarted);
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
        // 一時的な表示制限はAsset・材質・Retained cacheの要求集合を変えず、描画する値だけ除外する。
        // 影、反射、選択マスク、CPU pickingはこの同じ描画snapshotを使う。
        if (extracted) {
            app.session_.FilterEditorViewport(app.renderScene_, retainedMain ? &app.retainedRuntimeSources_ : nullptr);
        }
		if(app.workspace_) app.workspace_->ViewportEditor().Prepare(app.renderScene_, aspect);
        if(app.graphicsSystem_ && app.workspace_) {
            const bool ready = extracted && !app.session_.IsPlaying() && !app.assetBuild_.valid() &&
                app.resolvedAssetRequestRevision_ == app.assetRequestRevision_;
            if(app.projectThumbnail_.PrepareCapture(*app.graphicsSystem_, ready)) {
                // HDR Sceneへ直接描くEditor補助だけを撮影Frameから除外する。
                // ImGui/アイコン/GizmoはResolveとコピーの後に別のRTへ描画される。
                app.renderScene_.grid.enabled = false;
                app.renderScene_.debugLines.clear();
                app.renderScene_.meshletDebugGameViewProjection.reset();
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
                (ready && app.cameraPreviewScene_.primitives.front().nodeEnd == 0) ||
                (!app.materialThumbnailJob_->selectedModel.empty() && selectedModelSourceReady && !selectedModelBoundsReady);
            if (failed) {
                app.retainedThumbnailRequest_.reset();
                app.failedThumbnails_.insert(app.materialThumbnailJob_->key);
                NEXUS_LOG_WARNING("ContentThumbnail", "Thumbnail renderer or drawable bounds unavailable: " +
                    app.materialThumbnailJob_->reference);
                if (app.cameraPreviewRenderer_) {
                    app.cameraPreviewRenderer_->ClearThumbnailGraphValidation();
                }
                app.materialThumbnailJob_.reset();
                app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::milliseconds(400);
            } else if (ready && app.cameraPreviewRenderer_ &&
                app.materialThumbnailJob_->generation == app.materialThumbnailGeneration_ &&
                (app.materialThumbnailJob_->selectedModel.empty() || selectedModelBoundsReady) &&
                app.previewState_.previewAssetRevision_ == app.uploadedAssetRevision_) {
                auto& job = *app.materialThumbnailJob_;
                auto& renderer = *app.cameraPreviewRenderer_;
                const auto& program = app.cameraPreviewScene_.primitives.front().graphProgram;
                renderer.SetSkeletonPreview(false);
                app.graphicsSystem_->SetCameraPreviewExposure(0.f);
                if (program && job.selectedModel.empty()) {
                    // Readiness proof tracks one material sphere/submesh, not a
                    // composite scene in which one good draw could hide another fallback.
                    renderer.ValidateThumbnailGraph(job.token, program);
                    const auto status = renderer.ThumbnailGraphWarmup(job.token);
                    if (status == MaterialPreviewGraphResult::Failed || app.previewGraphTexturesNeedRetire_) {
                        NEXUS_LOG_WARNING("ContentThumbnail", "Material Graph thumbnail could not render current resources: " + job.reference);
                        app.failedThumbnails_.insert(job.key);
                        renderer.ClearThumbnailGraphValidation();
                        app.materialThumbnailJob_.reset();
                        app.nextMaterialThumbnail_ = thumbnailNow + std::chrono::milliseconds(400);
                    } else if (status == MaterialPreviewGraphResult::Ready) {
                        // Warmup proved the exact shader, but the capture frame must
                        // independently draw it and latch its own validation result.
                        app.graphicsSystem_->SetCameraPreviewActive(true);
                        job.capturePending = app.graphicsSystem_->RequestCameraPreviewCapture();
                        if (job.capturePending) {
                            job.graphCapture = true;
                            static_cast<void>(renderer.ArmThumbnailGraphCapture(job.token));
                        } else {
                            app.graphicsSystem_->SetCameraPreviewActive(false);
                        }
                    } else if (thumbnailNow >= job.nextGraphWarmup) {
                        // Trigger/poll existing async shader compilation by rendering
                        // without a readback. Throttle warmup GPU work, not readiness.
                        job.nextGraphWarmup = thumbnailNow + std::chrono::milliseconds(100);
                        app.graphicsSystem_->SetCameraPreviewActive(true);
                    }
                } else {
                    renderer.ClearThumbnailGraphValidation();
                    app.graphicsSystem_->SetCameraPreviewActive(true);
                    job.capturePending = app.graphicsSystem_->RequestCameraPreviewCapture();
                    if (!job.capturePending) {
                        app.graphicsSystem_->SetCameraPreviewActive(false);
                    }
                }
            }
        } else {
            auto prepared = EditorPreviewExtraction::PrepareCamera(app, extracted.has_value(), studioExtracted);
            if (!prepared) return prepared;
        }
        EditorRendererDiagnostics::CheckPrimaryCameras(app, *preview);
        if (logPreparation) {
            prepStats.totalMs = elapsed(prepareStarted);
            if (const auto sample = ++app.renderPreparationObservation_; sample == 1 || sample % 120 == 0) {
                if (retainedRequests && extracted) {
                    const auto& snapshot = app.retainedAssetRequests_.GetStatistics();
                    NEXUS_LOG_INFO("Editor.AssetRequests",
                        "observed=" + std::to_string(snapshot.observed) + " reused=" + std::to_string(snapshot.reused) +
                        " authored=" + std::to_string(snapshot.authored) + " removed=" + std::to_string(snapshot.removed) +
                        " unique=" + std::to_string(snapshot.distinct) + " combined=" + std::to_string(app.requestedAssets_.size()) +
                        " new_set=" + std::to_string(snapshot.membershipChanged) + " bypassed=" + std::to_string(snapshot.bypassed));
                }
                NEXUS_LOG_INFO("Editor.DrawPreparation",
                    std::string("mode=") + (retainedMain ? "retained" : "legacy") +
                    " frame=" + std::to_string(sample) + " examined=" + std::to_string(prepStats.examined) +
                    " dirty=" + std::to_string(prepStats.dirty) + " reused=" + std::to_string(prepStats.reused) +
                    " resolved=" + std::to_string(prepStats.resolved) + " bypassed=" + std::to_string(prepStats.bypassed) +
                    " skipped=" + std::to_string(prepStats.skipped) + " fallback=" + std::to_string(prepStats.fallback) +
                    " prior_ms=" + std::to_string(prepStats.priorItemsMs) + " extract_ms=" + std::to_string(prepStats.extractionMs) +
                    " requests_ms=" + std::to_string(prepStats.requestsMs) + " prepare_assets_ms=" + std::to_string(prepStats.prepareAssetsMs) +
                    " selection_ms=" + std::to_string(prepStats.selectionMs) + " resolve_ms=" + std::to_string(prepStats.resolveMs) +
                    " total_ms=" + std::to_string(prepStats.totalMs));
            }
        }
		return {};
	}
} // namespace NexusEngine
