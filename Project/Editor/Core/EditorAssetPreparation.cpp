#include "EditorApplication.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Graphics/Model/ModelLoader.h"
#include "Graphics/Model/ModelThumbnail.h"
#include "Graphics/Model/PrimitiveMeshBuilder.h"
#include "Runtime/Level/Prefab.h"

#include "Graphics/Shadow/ShadowSystem.h"
#include "Graphics/RayTracing/OpticalSystem.h"
#include "Graphics/Renderer/PrimitiveRenderer.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Runtime/Application/ProjectSettings.h"
#include "Runtime/Animation/RetargetProfile.h"
#include "Runtime/Animation/AnimationRuntime.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "Graphics/Color/ColorSpace.h"
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <tuple>
#include <cctype>
#include <unordered_map>
#include <fstream>
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"

#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Foundation/Reflection/ReinstancingService.h"


namespace NexusEngine {
    namespace {
        // Controllerの遷移先も、現在の描画項目と同じモデル・材質範囲に割り当てる。
        std::vector<ModelAssetLibrary::Request> CollectControllerPreloads(Level& level, const RenderScene& renderScene) {
            std::unordered_multimap<uint64_t, const PrimitiveRenderItem*> models;
            for (const auto& item : renderScene.primitives) {
                if (item.shape == PrimitiveShape::Asset && !item.meshAsset.empty() && item.sourceObject.IsValid()) {
                    models.emplace(item.sourceObject.value, &item);
                }
            }
            std::vector<ModelAssetLibrary::Request> preloads;
            if (models.empty()) {
                return preloads;
            }
            level.GetScene()->ForEach<SkeletalAnimationComponent>(
                [&](Entity entity, const SkeletalAnimationComponent& skeletal) {
                    if (skeletal.controllerAsset.empty()) {
                        return;
                    }
                    const auto id = entity.GetId();
                    const auto [begin, end] = models.equal_range(
                        (static_cast<uint64_t>(id.generation) << 32) | id.index);
                    if (begin == end) {
                        return;
                    }
                    auto controller = level.Animations().Controller(skeletal.controllerAsset);
                    if (!controller) {
                        return;
                    }
                    for (auto model = begin; model != end; ++model) {
                        auto request = ModelAssetLibrary::Request::FromItem(*model->second);
                        request.blendAnimationAsset.clear();
                        request.layers.clear();
                        // クリップごとに解決し、壊れた遷移先が他の先読みにも影響しないようにする。
                        const auto append = [&](const std::string& asset) {
                            if (!asset.empty()) {
                                request.animationAsset = asset;
                                preloads.push_back(request);
                            }
                        };
                        for (const auto& state : (*controller)->states) {
                            append(state.asset);
                            for (const auto& motion : state.motions) {
                                append(motion.asset);
                            }
                        }
                    }
                });
            CanonicalizeEditorAssetRequests(preloads);
            return preloads;
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
	Result<void> EditorApplication::PrepareAssets(std::vector<ModelAssetLibrary::Request> required,
        std::vector<ModelAssetLibrary::Request> previewRequests,
        EditorRetainedAssetRequests::Snapshot canonicalRequired) {
        const auto content = workspace_ ? workspace_->ContentServices() : nullptr;
        // 同じファイルを修復後に再選択しても要求集合は変わらない。失敗世代だけを明示的に更新する。
        if (content && content->retryPreview) {
            content->retryPreview = false;
            content->previewFailure.clear();
            previewState_.previewInitializationFailed_ = false;
            reloadMaterialSources_ = true;
            assetBuildCancellation_.request_stop();
            ++assetRequestRevision_;
        }
        const auto drafts = content && !session_.IsPlaying() ? content->appliedMaterialDrafts : nullptr;
        std::vector<ModelAssetLibrary::Request> legacyRequests;
        if (!canonicalRequired) {
            legacyRequests = required;
            legacyRequests.insert(legacyRequests.end(), previewRequests.begin(), previewRequests.end());
            CanonicalizeEditorAssetRequests(legacyRequests);
            for (auto& request : required) NormalizeEditorAssetRequest(request);
        }
        const auto& requests = canonicalRequired
            ? retainedAssetUnion_.Observe(canonicalRequired, std::move(previewRequests)) : legacyRequests;
        const auto now = std::chrono::steady_clock::now();
        if (now >= nextMaterialSourcePoll_) {
            nextMaterialSourcePoll_ = now + std::chrono::seconds(1);
            if (modelLibrary_->PollMaterialSources()) {
                reloadMaterialSources_ = true;
                ++materialThumbnailGeneration_;
                materialThumbnailNeedsRefresh_ = true;
                for (auto& slot : materialThumbnailSlots_) {
                    slot = {};
                }
                assetBuildCancellation_.request_stop();
                ++assetRequestRevision_;
            }
        }
		if(assetRequestRevision_ == 0 || requestedAssets_ != requests || requestedMaterialDrafts_ != drafts) {
			assetBuildCancellation_.request_stop();
			if (content) {
                content->previewFailure.clear();
            }
            previewState_.previewInitializationFailed_ = false;
            requestedAssets_ = requests;
            requestedMaterialDrafts_ = drafts;
            ++assetRequestRevision_;
		}
		if(!reloadMaterialSources_ && modelLibrary_->UsesMaterialDrafts(drafts) && modelLibrary_->MatchesRequests(requests)) {
			resolvedAssetRequestRevision_ = assetRequestRevision_;
			session_.Diagnostics().Resolve("assets");
		}
		if(assetBuild_.valid() && assetBuild_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
			Result<std::unique_ptr<PreparedAssets>> built;
			try { built = assetBuild_.get(); }
			catch(const std::exception& exception) { built = std::unexpected(Error(ErrorCategory::Resource, 131, exception.what())); }
			if(buildingAssetRevision_ == assetRequestRevision_ && resolvedAssetRequestRevision_ != assetRequestRevision_) {
				if(!built) {
					failedAssetRequestRevision_ = assetRequestRevision_;
                    if (content && !content->materialPreviewRequest.empty()) {
                        content->previewFailure = built.error().GetMessageText();
                    }
					session_.Diagnostics().Set("assets", built.error().GetMessageText(), true);
					NEXUS_LOG_ERROR("Assets", built.error().GetMessageText());
				} else {
					auto& prepared = **built;
                    if(workspace_) {
                        if(prepared.previewError.empty()) {
                            session_.Diagnostics().Resolve("preview.assets");
                        } else {
                            session_.Diagnostics().Set("preview.assets", prepared.previewError, true);
                            if (content && !content->materialPreviewRequest.empty()) {
                                content->previewFailure = prepared.previewError;
                            } else {
                                workspace_->AnimationStudio().Report(std::unexpected(
                                    Error(ErrorCategory::Resource, 131, prepared.previewError)));
                            }
                        }
                    }
					const auto publicationStart = std::chrono::steady_clock::now();
					if(prepared.renderer) {
						auto idle = graphicsSystem_->WaitForIdle(); if(!idle) return idle;
                        if (previewGraphTexturesNeedRetire_) {
                            if (cameraPreviewRenderer_) {
                                cameraPreviewRenderer_->RetirePreviewGraphTexturesAfterIdle();
                            }
                            previewGraphTexturesNeedRetire_ = false;
                        }
						auto previousAsset = modelAsset_;
						modelPose_ = std::move(prepared.pose);
						materialRenderer_->CommitPreparedModel(*prepared.renderer);
						modelAsset_ = prepared.asset;
						materialRenderer_->SetModelInput(modelAsset_.get(), &modelPose_);
						if(prepared.preview) {
							if(cameraPreviewRenderer_) {
								cameraPreviewRenderer_->CommitPreparedModel(*prepared.preview);
								cameraPreviewRenderer_->SetModelInput(modelAsset_.get(), &modelPose_);
							} else {
								prepared.preview->SetModelInput(modelAsset_.get(), &modelPose_);
								prepared.preview->SetRenderScene(&cameraPreviewScene_);
								auto adopted = graphicsSystem_->AdoptPreparedCameraPreviewRenderer(prepared.preview.get());
								if(!adopted) return adopted;
								cameraPreviewRenderer_ = std::move(prepared.preview);
							}
						} else {
							auto released = graphicsSystem_->ReleaseCameraPreviewRenderer(); if(!released) return released;
							cameraPreviewRenderer_.reset();
						}
						previewState_.previewInitializationFailed_ = false; editPose_.reset();
						if(workspace_) workspace_->ViewportEditor().SetModel(*modelAsset_, modelPose_);
						++renderScene_.ddgi.revision;
					}
					modelLibrary_ = std::move(prepared.library);
                    reloadMaterialSources_ = false;
					uploadedAssetRevision_ = modelLibrary_->Revision();
                    ++renderAssetPublication_;
					if(cameraPreviewRenderer_) previewState_.previewAssetRevision_ = uploadedAssetRevision_;
					resolvedAssetRequestRevision_ = assetRequestRevision_;
					session_.Diagnostics().Resolve("assets");
					const auto& profile = materialRenderer_->GetInitializationProfile();
					const double published = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - publicationStart).count();
					NEXUS_LOG_INFO("Assets", "Asset update: CPU=" + std::to_string(prepared.loadMilliseconds) +
						" ms, resources=" + std::to_string(prepared.rendererMilliseconds) + " ms, publish=" + std::to_string(published) +
						" ms; meshes uploaded/reused=" + std::to_string(profile.meshesUploaded) + "/" + std::to_string(profile.meshesReused) +
						", textures created/reused=" + std::to_string(profile.texturesCreated) + "/" + std::to_string(profile.texturesReused));
				}
			}
		}
		if(!assetBuild_.valid() && resolvedAssetRequestRevision_ != assetRequestRevision_ && failedAssetRequestRevision_ != assetRequestRevision_) {
			auto library = std::make_unique<ModelAssetLibrary>(*modelLibrary_);
            library->SetMaterialDrafts(drafts);
            if (reloadMaterialSources_) {
                library->ReloadMaterialSources();
            }
			const bool withPreview = workspace_ && (materialThumbnailJob_ || workspace_->AnimationStudio().previewImageVisible ||
                (content && !content->materialPreviewRequest.empty()) ||
                (session_.GetCameraPreview().IsValid() && workspace_->Viewport().IsCameraPreviewVisible()));
			const bool reusePreview = cameraPreviewRenderer_ != nullptr;
			auto reuse = materialRenderer_->CaptureModelResources();
            // Sceneの参照はスレッドをまたいで保持せず、要求はジョブ起動時にだけ収集する。
            std::vector<ModelAssetLibrary::Request> controllerPreloads;
            if (auto* level = session_.GetPreviewLevel()) {
                controllerPreloads = CollectControllerPreloads(*level, renderScene_);
            }
			assetBuildCancellation_ = std::stop_source{};
			buildingAssetRevision_ = assetRequestRevision_;
			assetBuild_ = std::async(std::launch::async,
				[library = std::move(library), requests = canonicalRequired ? requests : std::move(legacyRequests),
                 required = canonicalRequired ? *canonicalRequired : std::move(required),
                 controllerPreloads = std::move(controllerPreloads),
                 reuse = std::move(reuse), current = modelAsset_,
				 graphics = graphicsSystem_, withPreview, reusePreview, cancellation = assetBuildCancellation_.get_token()]() mutable -> Result<std::unique_ptr<PreparedAssets>> {
					auto prepared = std::make_unique<PreparedAssets>();
					const auto start = std::chrono::steady_clock::now();
					library->Retain(requests);
                    // Studioの互換性エラーで通常シーンの更新まで中断しない。
                    for(const auto& request : requests) {
                        if(cancellation.stop_requested()) {
                            return std::unexpected(Error(ErrorCategory::Resource, 132, "Asset preparation cancelled."));
                        }
                        const auto range = library->Resolve(request);
                        if(!range) {
                            if(std::ranges::find(required, request) != required.end()) {
                                if(range.error().GetCategory() != ErrorCategory::Resource ||
                                    range.error().GetCode() != kIncompatibleAnimationTarget) {
                                    return std::unexpected(range.error());
                                }
                                // Resolveで準備済みのモデルを公開し、適合しないアニメーションだけを適用しない。
                                continue;
                            }
                            prepared->previewError = range.error().GetMessageText();
                        }
                    }
                    // 未使用のクリップの失敗で現在の要求の公開を妨げない。
                    for (const auto& preload : controllerPreloads) {
                        if (cancellation.stop_requested()) {
                            return std::unexpected(Error(ErrorCategory::Resource, 132, "Asset preparation cancelled."));
                        }
                        (void)library->Resolve(preload);
                    }
					prepared->asset = library->SharedSnapshot(); prepared->library = std::move(library);
					if(prepared->asset == current) return prepared;
					auto pose = prepared->pose.Initialize(*prepared->asset); if(!pose) return std::unexpected(std::move(pose.error()));
					const auto loaded = std::chrono::steady_clock::now();
					prepared->loadMilliseconds = std::chrono::duration<double, std::milli>(loaded - start).count();
					prepared->renderer = std::make_unique<PrimitiveRenderer>();
					prepared->renderer->SetModelInput(prepared->asset.get(), &prepared->pose);
					auto initialized = graphics->PrepareModelResources(prepared->renderer.get(), std::move(reuse), cancellation);
					if(!initialized) return std::unexpected(std::move(initialized.error()));
					if(withPreview) {
						if(cancellation.stop_requested()) return std::unexpected(Error(ErrorCategory::Resource,132,"Asset preparation cancelled."));
						prepared->preview = std::make_unique<PrimitiveRenderer>();
						prepared->preview->SetModelInput(prepared->asset.get(), &prepared->pose);
						auto resources = prepared->renderer->CaptureModelResources();
						initialized = reusePreview
							? graphics->PrepareModelResources(prepared->preview.get(), std::move(resources), cancellation)
							: graphics->PrepareSharedRenderer(prepared->preview.get(), std::move(resources));
						if(!initialized) return std::unexpected(std::move(initialized.error()));
					}
					prepared->rendererMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - loaded).count();
					return prepared;
				});
		}
		if(assetBuild_.valid() && resolvedAssetRequestRevision_ != assetRequestRevision_) session_.Diagnostics().Set("assets.loading", "Loading mesh assets...", false);
		else session_.Diagnostics().Resolve("assets.loading");
		return {};
	}

    ////////////////////////////////////////////////////////////////////////////////////////////
	Result<void> EditorApplication::PrepareCameraPreview(bool requested) {
		if(previewBuild_.valid() && previewBuild_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
			Result<std::unique_ptr<PreparedAssets>> built;
			try { built = previewBuild_.get(); }
			catch(const std::exception& exception) { built = std::unexpected(Error(ErrorCategory::Resource, 131, exception.what())); }
			if(requested && buildingPreviewAssetRevision_ == uploadedAssetRevision_) {
				previewState_.previewAssetRevision_ = uploadedAssetRevision_;
				if(!built) {
					previewState_.previewInitializationFailed_ = true;
                    if (workspace_ && workspace_->ContentServices()) {
                        workspace_->ContentServices()->previewFailure = built.error().GetMessageText();
                    }
					session_.Diagnostics().Set("preview.renderer", built.error().GetMessageText(), true);
				} else if((**built).asset == modelAsset_) {
					auto& renderer = (**built).preview;
					renderer->SetModelInput(modelAsset_.get(), &modelPose_);
					renderer->SetRenderScene(&cameraPreviewScene_);
					auto idle = graphicsSystem_->WaitForIdle(); if(!idle) return idle;
                    if (previewGraphTexturesNeedRetire_) {
                        if (cameraPreviewRenderer_) {
                            cameraPreviewRenderer_->RetirePreviewGraphTexturesAfterIdle();
                        }
                        previewGraphTexturesNeedRetire_ = false;
                    }
					if(cameraPreviewRenderer_) {
						cameraPreviewRenderer_->CommitPreparedModel(*renderer);
						cameraPreviewRenderer_->SetModelInput(modelAsset_.get(), &modelPose_);
						cameraPreviewRenderer_->SetRenderScene(&cameraPreviewScene_);
					} else {
						auto adopted = graphicsSystem_->AdoptPreparedCameraPreviewRenderer(renderer.get()); if(!adopted) return adopted;
						cameraPreviewRenderer_ = std::move(renderer);
					}
					previewState_.previewInitializationFailed_ = false;
					session_.Diagnostics().Resolve("preview.renderer");
				}
			}
		}
		if(requested && !previewBuild_.valid() && !assetBuild_.valid() && !previewState_.previewInitializationFailed_ &&
			(!cameraPreviewRenderer_ || previewState_.previewAssetRevision_ != uploadedAssetRevision_)) {
			buildingPreviewAssetRevision_ = uploadedAssetRevision_;
			previewBuild_ = std::async(std::launch::async, [asset = modelAsset_, reuse = materialRenderer_->CaptureModelResources(), graphics = graphicsSystem_]() -> Result<std::unique_ptr<PreparedAssets>> {
				auto prepared = std::make_unique<PreparedAssets>();
				prepared->asset = asset;
				auto initialized = prepared->pose.Initialize(*asset);
				if(!initialized) return std::unexpected(std::move(initialized.error()));
				prepared->preview = std::make_unique<PrimitiveRenderer>();
				prepared->preview->SetModelInput(asset.get(), &prepared->pose);
				initialized = graphics->PrepareSharedRenderer(prepared->preview.get(), std::move(reuse));
				if(!initialized) return std::unexpected(std::move(initialized.error()));
				return prepared;
			});
		}
		return {};
	}

    ////////////////////////////////////////////////////////////////////////////////////////////
	void EditorApplication::FinishAssetPreparation() noexcept {
		assetBuildCancellation_.request_stop();
		// DeviceとFactoryの解放、またはコードの差し替えより先に準備処理を終了する。
		for(auto* future : {&assetBuild_, &previewBuild_}) {
			try { if(future->valid()) { auto prepared = future->get(); } }
			catch(const std::exception& exception) { NEXUS_LOG_ERROR("Assets", exception.what()); }
		}
		try { if(thumbnailBuild_.valid()) { auto image = thumbnailBuild_.get(); } }
		catch(const std::exception& exception) { NEXUS_LOG_ERROR("Assets", exception.what()); }
	}

    namespace {
        Result<DecodedImage> CreatePrefabThumbnail(const std::filesystem::path& path, ModelAssetLibrary& library) {
            Level definition("Prefab thumbnail");
            if (auto loaded = PrefabSerializer::LoadResolved(path, definition, library.Root()); !loaded) {
                return std::unexpected(loaded.error());
            }
            // CPU側のモデルを保持し、PrefabのWorld Transformで全描画対象を合成する。
            std::vector<std::unique_ptr<ModelAssetData>> primitives;
            std::vector<ModelThumbnailPart> parts;
            definition.GetScene()->ForEach<PrimitiveRenderComponent, TransformComponent>(
                [&](Entity, const PrimitiveRenderComponent& render, const TransformComponent& transform) {
                    if (!render.enabled) {
                        return;
                    }
                    const ModelAssetData* geometry = nullptr;
                    if (render.shape == PrimitiveShape::Asset) {
                        if (render.meshAsset.empty()) {
                            return;
                        }
                        auto model = library.Model(render.meshAsset);
                        if (!model) {
                            return;
                        }
                        // workerのLibraryコピーが共有キャッシュを保持するため描画終了まで借用できる。
                        geometry = *model;
                    } else {
                        auto model = PrimitiveMeshBuilder::Build(render.shape);
                        if (!model) {
                            return;
                        }
                        primitives.push_back(std::make_unique<ModelAssetData>(std::move(*model)));
                        geometry = primitives.back().get();
                    }
                    const int node = render.nodeIndex == PrimitiveRenderComponent::kAllNodes
                        ? -1 : static_cast<int>(render.nodeIndex);
                    parts.push_back({geometry, node, transform.worldMatrix, render.tint});
                });
            if (parts.empty()) {
                return std::unexpected(Error(ErrorCategory::Resource, 130, "Prefab has no preview geometry."));
            }
            return CreateModelThumbnail(parts);
        }
    }

    ImTextureRef EditorApplication::RequestMaterialThumbnail(const std::string& key, const std::string& reference,
        const std::filesystem::path& selectedModel) {
        // A genuine external directory change may affect any material texture shared
        // by the scene. Native gallery materials wait for explicit Content Refresh;
        // CPU model previews continue independently.
        if (selectedModel.empty() && materialThumbnailNeedsRefresh_) {
            return {};
        }
        const auto now = std::chrono::steady_clock::now();
        for (size_t i = 0; i < materialThumbnailSlots_.size(); ++i) {
            auto& slot = materialThumbnailSlots_[i];
            if (slot.key == key) {
                slot.lastUse = now;
                return imguiRenderer_.FindMaterialPreview(i);
            }
        }
        if (reference.empty() || materialThumbnailJob_ || assetBuild_.valid() || failedThumbnails_.contains(key) ||
            now < nextMaterialThumbnail_ || session_.IsPlaying()) return {};
        if (workspace_) {
            const auto content = workspace_->ContentServices();
            if ((content && (!content->materialPreviewRequest.empty() ||
                    (selectedModel.empty() && content->appliedMaterialDrafts))) ||
                workspace_->AnimationStudio().previewImageVisible ||
                (session_.GetCameraPreview().IsValid() && workspace_->Viewport().IsCameraPreviewVisible())) return {};
        }
        const auto oldest = std::ranges::min_element(materialThumbnailSlots_, {}, &MaterialThumbnailSlot::lastUse);
        // Protect cards still on screen and do not generate an image we have nowhere to store.
        if (oldest->key.empty() || now - oldest->lastUse > std::chrono::seconds(2)) {
            if (failedThumbnails_.size() >= 128) failedThumbnails_.clear();
            materialThumbnailJob_.emplace(MaterialThumbnailJob{key, reference, now,
                static_cast<size_t>(oldest - materialThumbnailSlots_.begin()), materialThumbnailGeneration_, false, selectedModel,
                ++nextMaterialThumbnailToken_});
            if (!selectedModel.empty()) {
                NEXUS_LOG_INFO("ContentThumbnail", "Queued selected-model capture: " + reference);
            } else {
                NEXUS_LOG_DEBUG("ContentThumbnail", "Queued material sphere: " + reference);
            }
        }
        return {};
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
	ImTextureRef EditorApplication::RequestAssetPreview(const std::string& key, const std::string& reference,
        bool texture, int node, const std::filesystem::path& prefab) {
        const auto now = std::chrono::steady_clock::now();
        // Consume a completed job even when the next visible card is already cached.
        // Refresh can change a model or a dependent texture while the worker is running.
        if (thumbnailBuild_.valid() && thumbnailBuild_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            const bool current = thumbnailBuildGeneration_ == thumbnailGeneration_;
            try {
                auto image = thumbnailBuild_.get();
                if (current) {
                    if (image) {
                        imguiRenderer_.CreatePreview(thumbnailBuildKey_, *image);
                    } else {
                        failedThumbnails_.insert(thumbnailBuildKey_);
                    }
                }
            } catch (const std::exception&) {
                if (current) {
                    failedThumbnails_.insert(thumbnailBuildKey_);
                }
            }
            nextAssetThumbnail_ = now + std::chrono::milliseconds(75);
        }
        auto cached = imguiRenderer_.FindPreview(key);
        if (cached._TexData || !imguiRenderer_.CanCreatePreview()) {
            return cached;
        }
        // Give scene loads priority. Only one low-priority job, no queue for scrolled-off cards.
        if (session_.IsPlaying() || assetBuild_.valid() || thumbnailBuild_.valid() ||
            now < nextAssetThumbnail_ || failedThumbnails_.contains(key)) {
            return {};
        }
        if (failedThumbnails_.size() >= 128) {
            failedThumbnails_.clear();
        }
        thumbnailBuildKey_ = key;
        thumbnailBuildGeneration_ = thumbnailGeneration_;
        // A per-job library bounds the CPU residency of unrelated scrolled past assets.
        // The synthetic startup model has no normal file and must use its existing source.
        auto library = reference == kStartupModelAssetReference
            ? std::make_unique<ModelAssetLibrary>(*modelLibrary_)
            : std::make_unique<ModelAssetLibrary>(std::make_shared<ModelAssetData>(), modelLibrary_->Root(),
                ModelAssetLibrary::ReloadStartup{}, paths_.engineRoot / "EngineContent");
                thumbnailBuild_ =
                    std::async(std::launch::async,
                               [library = std::move(library), reference, texture, node, prefab,
                                engineContent = paths_.engineRoot / "EngineContent"]() -> Result<DecodedImage> {
                                   if (!prefab.empty()) {
                                       return CreatePrefabThumbnail(prefab, *library);
                                   }
                                   if (texture) {
                                       // The runtime Texture() path validates by doing a full RGBA decode.
                                       // Thumbnails instead use the same checked root resolution with a bounded read.
                                       auto file = ResolveRuntimeAssetReference(library->Root(), engineContent, reference);
                                       if (!file) {
                                           return std::unexpected(file.error());
                                       }
                                       std::ifstream input(NativeFilePath(*file), std::ios::binary | std::ios::ate);
                                       const auto length = input.tellg();
                                       if (!input || length <= 0 || length > 32 * 1024 * 1024) {
                                           return std::unexpected(Error(ErrorCategory::Resource, 130, "Thumbnail image exceeds the encoded budget."));
                                       }
                                       std::vector<uint8_t> bytes(static_cast<size_t>(length));
                                       input.seekg(0);
                                       input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
                                       if (!input) {
                                           return std::unexpected(Error(ErrorCategory::Resource, 130, "Cannot read preview image."));
                                       }
                                       auto image = WicImageDecoder{}.DecodePreview(bytes);
                                       if (!image) {
                                           return std::unexpected(std::move(image.error()));
                                       }
                                       return CreateImageThumbnail(*image);
                                   }
                                   auto model = library->Model(reference);
                                   if (!model) {
                                       return std::unexpected(std::move(model.error()));
                                   }
                                   return CreateModelThumbnail(**model, node);
                               });
                return {};
        }
} // namespace NexusEngine
