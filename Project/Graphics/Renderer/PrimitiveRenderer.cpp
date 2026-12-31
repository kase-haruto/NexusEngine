#include "PrimitiveRenderer.h"
#include "RigidTransformFrameScratch.h"
#include "Graphics/Color/ColorSpace.h"
#include "Graphics/Meshlet/MeshletBuilder.h"
#include "Graphics/Meshlet/MeshDispatchBindingRun.h"
#include "Graphics/Lighting/LightmapGeometry.h"
#include "Graphics/Lighting/LightBaker.h"

// c++
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <execution>
#include <span>
#include <utility>
#include <chrono>
#include <cstring>
#include <fstream>
#include <new>
#include <optional>
#include <windows.h>
#include <bit>

// engine
#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Resource/SamplerDesc.h"
#include "GraphicsContext.h"
#include "GraphicsResourceFactory.h"

#include "Foundation/Logging/Logger.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"

namespace NexusEngine {
    namespace {
        std::optional<bool> MeshOpaqueRunOverride() noexcept {
            static const auto value = []() noexcept -> std::optional<bool> {
                wchar_t token[2]{};
                if (GetEnvironmentVariableW(L"NEXUS_TEST_KEEP_OPAQUE_MESH_BOUND", token, 2) == 1 &&
                    (token[0] == L'0' || token[0] == L'1')) return token[0] == L'1';
                return std::nullopt;
            }();
            return value;
        }
        bool MeshOpaqueRunFlag(const wchar_t* name) noexcept {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(name, value, 2) == 1 && value[0] == L'1';
        }
        bool RigidTransformScratchRequested() noexcept {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"NEXUS_TEST_REUSE_RIGID_TRANSFORMS", value, 2) != 1 || value[0] != L'0';
        }

        bool ParallelDrawListRequested() noexcept {
            static const bool enabled = [] {
                wchar_t value[2]{};
                return GetEnvironmentVariableW(L"NEXUS_TEST_PARALLEL_DRAW_LIST", value, 2) != 1 || value[0] != L'0';
            }();
            return enabled;
        }

        bool PrepareMeshPlanesRequested() noexcept {
            static const bool enabled = [] {
                wchar_t value[2]{};
                return GetEnvironmentVariableW(L"NEXUS_TEST_PREPARE_PLANES", value, 2) != 1 || value[0] != L'0';
            }();
            return enabled;
        }

        RenderBounds ReadStaticMeshBounds(const MeshAssetData& mesh) noexcept {
            if (mesh.skinIndex != MeshAssetData::kNoSkin || mesh.morphTargetCount != 0 ||
                mesh.vertexStride != sizeof(ModelVertex) || mesh.vertexData.empty() ||
                mesh.vertexData.size() % sizeof(ModelVertex) != 0) return {};
            RenderBounds bounds;
            for (size_t offset = 0; offset < mesh.vertexData.size(); offset += sizeof(ModelVertex)) {
                float p[3];
                std::memcpy(p, mesh.vertexData.data() + offset + offsetof(ModelVertex, position), sizeof(p));
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return {};
                bounds.Include(std::array<double, 3>{p[0], p[1], p[2]});
            }
            return bounds;
        }
    }
    void PrimitiveRenderer::SetSkeletonPreview(bool visible) noexcept {
        skeletonPreview_ = visible;
    }
	struct RendererModelResources {
		std::unordered_map<uint64_t, std::shared_ptr<const MeshResource>> meshes;
		std::unordered_map<uint64_t, std::shared_ptr<PrimitiveRenderer::SharedTexture>> textures;
		std::unordered_map<uint64_t, std::shared_ptr<MeshletResource>> meshlets;
		std::vector<std::pair<SamplerDesc, std::shared_ptr<PrimitiveRenderer::SharedSampler>>> samplers;
		bool meshletsEnabled = false;
	};
	PrimitiveRenderer::SharedTexture::~SharedTexture() {
		if(resources && reference.IsValid()) {
			auto retired = resources->RetirePersistentShaderResource(reference);
			if(!retired) NEXUS_LOG_ERROR("Graphics", retired.error().GetMessageText());
		}
	}
	PrimitiveRenderer::SharedSampler::~SharedSampler() {
		if(resources && reference.IsValid()) {
			auto retired = resources->RetirePersistentShaderResource(reference);
			if(!retired) NEXUS_LOG_ERROR("Graphics", retired.error().GetMessageText());
		}
	}
	std::shared_ptr<const RendererModelResources> PrimitiveRenderer::CaptureModelResources() const {
		auto reuse = std::make_shared<RendererModelResources>();
		for(size_t i = 0; i < model_.meshes_.size(); ++i) {
			const auto id = model_.sourceGeometryIds_[i];
			reuse->meshes.emplace(id, model_.meshes_[i]);
			if(i < meshletResources_.size() && meshletResources_[i]) reuse->meshlets.emplace(id, meshletResources_[i]);
		}
		reuse->textures = modelTextures_;
		reuse->samplers = materialSamplers_;
		// A blank startup view can defer PSO construction but still allow background meshlet preparation.
		reuse->meshletsEnabled = meshletSettings_.enabled && AreMeshShadersAvailable();
		return reuse;
	}
	Result<ShaderResourceRef> PrimitiveRenderer::GetMaterialSampler(const SamplerDesc& description, const RendererModelResources* reuse) {
		for(const auto& [existing, sampler] : materialSamplers_) if(existing == description) return sampler->reference;
		if(reuse) for(const auto& [existing, sampler] : reuse->samplers) if(existing == description) {
			materialSamplers_.emplace_back(description, sampler); return sampler->reference;
		}
		auto sampler = std::make_shared<SharedSampler>(); sampler->resources = resources_;
		auto created = resources_->CreatePersistentSampler(description);
		if(!created) return std::unexpected(std::move(created.error()));
		sampler->reference = *created;
		materialSamplers_.emplace_back(description, sampler);
		return sampler->reference;
	}
	Result<void> PrimitiveRenderer::InitializeShared(const GraphicsRendererInitializationContext& context,
		std::shared_ptr<const RendererModelResources> reuse) {
		initializationReuse_ = std::move(reuse);
		auto initialized = Initialize(context);
		initializationReuse_.reset();
		return initialized;
	}
	Result<std::shared_ptr<PrimitiveRenderer::SharedTexture>> PrimitiveRenderer::GetMaterialTexture(
		uint64_t id, const std::vector<uint8_t>& bytes, TextureColorSpace space, const RendererModelResources* reuse) {
		if(auto found = modelTextures_.find(id); found != modelTextures_.end()) return found->second;
		if(reuse) if(auto found = reuse->textures.find(id); found != reuse->textures.end()) {
			modelTextures_.emplace(id, found->second); ++initializationProfile_.texturesReused; return found->second;
		}
		auto texture = std::make_shared<SharedTexture>(); texture->resources = resources_;
		constexpr std::array<uint8_t, 4> white{255,255,255,255};
		auto created = bytes.empty()
			? resources_->CreateTexture2D(texture->texture, TextureDesc{1,1,TextureFormat::Rgba8UnormSrgb}, white)
			: resources_->CreateTexture2DFromEncodedData(texture->texture, bytes, space);
		if(!created) return std::unexpected(std::move(created.error()));
		auto reference = resources_->CreatePersistentTextureShaderResource(texture->texture);
		if(!reference) return std::unexpected(std::move(reference.error()));
		texture->reference = *reference;
		modelTextures_.emplace(id, texture); ++initializationProfile_.texturesCreated;
		return texture;
	}
    Result<uint32_t> PrimitiveRenderer::GetGraphResource(const MaterialGraphProgram& program, GraphResourceKind kind,
        const std::string& reference) {
        if (kind == GraphResourceKind::Sampler) {
            if (!IsGraphSamplerPreset(reference)) {
                return std::unexpected(Error(ErrorCategory::Resource, 397, "Invalid Graph sampler preset."));
            }
            SamplerDesc sampler;
            if (reference.starts_with("Point")) {
                sampler.filter = TextureFilter::Nearest;
                sampler.maxAnisotropy = 1;
            }
            if (reference.ends_with("Clamp")) {
                sampler.addressU = sampler.addressV = sampler.addressW = TextureAddressMode::Clamp;
            }
            const auto resource = GetMaterialSampler(sampler, nullptr);
            if (!resource) {
                return std::unexpected(resource.error());
            }
            return resource->index;
        }
        if (reference.empty()) {
            return 0;
        }
        const auto key = std::tuple{program.projectContent, program.engineContent, reference};
        if (const auto existing = graphTextures_.find(key); existing != graphTextures_.end()) {
            return existing->second->reference.index;
        }
        // Descriptor はこの Renderer が保持し、描画中の参照を材質交換で破棄しない。
        const auto path = ResolveRuntimeAssetReference(program.projectContent, program.engineContent, reference);
        if (!path) {
            return std::unexpected(path.error());
        }
        std::ifstream input(NativeFilePath(*path), std::ios::binary | std::ios::ate);
        const auto length = input.tellg();
        if (length <= 0 || length > 128 * 1024 * 1024) {
            return std::unexpected(Error(ErrorCategory::Resource, 397, "Invalid Graph texture size."));
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(length));
        input.seekg(0);
        if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            return std::unexpected(Error(ErrorCategory::Resource, 397, "Cannot read Graph texture."));
        }
        auto texture = GetMaterialTexture(NextModelResourceIdentity(), bytes, TextureColorSpace::Srgb, nullptr);
        if (!texture) {
            return std::unexpected(texture.error());
        }
        graphTextures_.emplace(key, *texture);
        return (*texture)->reference.index;
    }

	Result<void> PrimitiveRenderer::BuildModelResources(const GraphicsRendererInitializationContext& context,
		const RendererModelResources* reuse, std::stop_token cancellation) {
		if(!modelAsset_ || !modelPose_ || modelPose_->GetAsset() != modelAsset_)
			return std::unexpected(Error(ErrorCategory::Resource, 1, "Scene model input is not connected."));
		const auto start = std::chrono::steady_clock::now();
		const auto cancelled = [&] { return cancellation.stop_requested(); };
		const auto stopped = [] { return std::unexpected(Error(ErrorCategory::Resource, 132, "Asset preparation cancelled.")); };
		if(cancelled()) return stopped();
		const auto& asset = *modelAsset_;
		initializationProfile_.meshes = asset.meshes.size(); initializationProfile_.materials = asset.materials.size();
		for(const auto& mesh : asset.meshes) {
			if(mesh.vertexStride) initializationProfile_.vertices += mesh.vertexData.size()/mesh.vertexStride;
		}
		for(const auto& material : asset.materials)
			initializationProfile_.encodedTextureBytes += material.baseColorImageData.size() + material.normalImageData.size() +
				material.metallicRoughnessImageData.size() + material.emissiveImageData.size() + material.occlusionImageData.size();
		auto result = asset.meshes.empty() ? Result<void>{} : context.resources.CreateModelResource(model_, asset, true,
			reuse ? &reuse->meshes : nullptr, cancellation);
		if(!result) return result;
		for(uint32_t i = 0; i < model_.GetMeshCount(); ++i) {
			const auto found = reuse ? reuse->meshes.find(asset.meshes[i].resourceId) : std::unordered_map<uint64_t, std::shared_ptr<const MeshResource>>::const_iterator{};
			if(reuse && found != reuse->meshes.end() && found->second->GetGeometryGeneration() == model_.GetMesh(i)->GetGeometryGeneration())
				++initializationProfile_.meshesReused;
			else ++initializationProfile_.meshesUploaded;
		}
        std::vector<RenderBounds> meshBounds;
        meshBounds.reserve(asset.meshes.size());
        for (const auto& mesh : asset.meshes) {
            if (cancelled()) return stopped();
            meshBounds.push_back(ReadStaticMeshBounds(mesh));
        }
        nodeCullGeometry_.assign(model_.GetNodes().size(), {});
        for (size_t i = 0; i < nodeCullGeometry_.size(); ++i) {
            auto& bounds = nodeCullGeometry_[i];
            for (const uint32_t mesh : model_.GetNodes()[i].meshIndices) {
                bounds.hasGeometry = true;
                if (mesh >= meshBounds.size() || !meshBounds[mesh].IsValid()) {
                    bounds.local = {};
                    break;
                }
                bounds.local.Include(meshBounds[mesh]);
            }
        }
		const auto geometryDone = std::chrono::steady_clock::now();
		initializationProfile_.geometryMs = std::chrono::duration<double, std::milli>(geometryDone - start).count();
		materialResources_.reserve(asset.materials.size());
		for(const auto& material : asset.materials) {
			if(cancelled()) return stopped();
			materialResources_.emplace_back(); auto& gpu = materialResources_.back();
			const auto upload = [&](uint64_t id, const std::vector<uint8_t>& bytes, const SamplerDesc& sampler,
				std::shared_ptr<SharedTexture>& texture, ShaderResourceRef& reference, ShaderResourceRef& sample,
				TextureColorSpace space, bool required = false) -> Result<void> {
				if(cancelled()) return stopped();
				if(bytes.empty() && !required) return {};
				auto image = GetMaterialTexture(bytes.empty() ? 0 : id, bytes, space, reuse);
				if(!image) return std::unexpected(std::move(image.error()));
				texture = *image; reference = texture->reference;
				auto sampling = GetMaterialSampler(sampler, reuse);
				if(!sampling) return std::unexpected(std::move(sampling.error()));
				sample = *sampling; return {};
			};
			result = upload(material.baseColorImageId, material.baseColorImageData, material.sampler,
				gpu.texture, gpu.textureRef, gpu.samplerRef, TextureColorSpace::Srgb, true);
			if(result) result = upload(material.normalImageId, material.normalImageData, material.normalSampler,
				gpu.normalTexture, gpu.normalRef, gpu.normalSamplerRef, TextureColorSpace::Linear);
			if(result) result = upload(material.metallicRoughnessImageId, material.metallicRoughnessImageData, material.metallicRoughnessSampler,
				gpu.metallicRoughnessTexture, gpu.metallicRoughnessRef, gpu.metallicRoughnessSamplerRef, TextureColorSpace::Linear);
			if(result) result = upload(material.emissiveImageId, material.emissiveImageData, material.emissiveSampler,
				gpu.emissiveTexture, gpu.emissiveRef, gpu.emissiveSamplerRef, TextureColorSpace::Srgb);
			if(result) result = upload(material.occlusionImageId, material.occlusionImageData, material.occlusionSampler,
				gpu.occlusionTexture, gpu.occlusionRef, gpu.occlusionSamplerRef, TextureColorSpace::Linear);
			if(!result) return result;
		}
		initializationProfile_.texturesMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - geometryDone).count();
		for(size_t i = 0; i < model_.GetMaterials().size() && i < materialResources_.size(); ++i) {
			const auto& material = model_.GetMaterials()[i]; const auto& gpu = materialResources_[i];
			opticalMaterials_.push_back({material.baseColorFactor, material.optics, gpu.textureRef, gpu.samplerRef,
				{material.metallicFactor, material.roughnessFactor, material.normalScale, static_cast<float>(material.textureChannels)}, gpu.normalRef, gpu.normalSamplerRef,
				gpu.metallicRoughnessRef, gpu.metallicRoughnessSamplerRef,
				{material.emissiveFactor[0],material.emissiveFactor[1],material.emissiveFactor[2],material.occlusionStrength},
				gpu.emissiveRef,gpu.emissiveSamplerRef,gpu.occlusionRef,gpu.occlusionSamplerRef});
		}
		meshletResources_.resize(model_.GetMeshCount()); meshletAttempted_.resize(model_.GetMeshCount());
		return {};
	}
	Result<void> PrimitiveRenderer::PrepareModel(const GraphicsRendererInitializationContext& context,
		std::shared_ptr<const RendererModelResources> reuse, std::stop_token cancellation) {
		initializationProfile_ = {}; resources_ = &context.resources;
		meshShadersSupported_ = resources_->GetCapabilities().SupportsMeshShaders(); shaderDirectory_ = context.shaderDirectory;
		const auto start = std::chrono::steady_clock::now();
		auto result = BuildModelResources(context, reuse.get(), cancellation);
		if(result && reuse && reuse->meshletsEnabled) result = EnsureMeshlets(reuse.get(), cancellation, false);
		initializationProfile_.totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		return result;
	}
	Result<void> PrimitiveRenderer::EnsureMeshlets(const RendererModelResources* reuse, std::stop_token cancellation, bool createPipeline) {
		if(!meshShadersSupported_ || meshShaderFailed_ || !modelAsset_) return {};
		if(createPipeline && !meshPipeline_.IsInitialized()) {
			const auto start = std::chrono::steady_clock::now();
			auto created = resources_->CreateMeshShaderPipeline(meshPipeline_, shaderDirectory_);
			initializationProfile_.meshletPipelineMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
			if(!created) { meshShaderFailed_ = true; meshletSettings_.enabled = false; return created; }
		}
		for(uint32_t i = 0; i < model_.GetMeshCount(); ++i) {
			if(cancellation.stop_requested()) return std::unexpected(Error(ErrorCategory::Resource, 132, "Asset preparation cancelled."));
			const auto& mesh = modelAsset_->meshes[i];
            if(mesh.skinIndex != MeshAssetData::kNoSkin || mesh.morphTargetCount || meshletAttempted_[i]) continue;
			meshletAttempted_[i] = true;
			if(reuse) if(auto found = reuse->meshlets.find(mesh.resourceId); found != reuse->meshlets.end() &&
				found->second->GetGeometryGeneration() == model_.GetMesh(i)->GetGeometryGeneration()) {
				meshletResources_[i] = found->second; continue;
			}
			auto prepared = BuildLightmapGeometry(mesh);
			if(!prepared) { NEXUS_LOG_WARNING("Meshlet", prepared.error().GetMessageText()); continue; }
			auto data = MeshletBuilder{}.Build(*prepared);
			if(!data) { NEXUS_LOG_WARNING("Meshlet", data.error().GetMessageText()); continue; }
			auto resource = std::make_shared<MeshletResource>();
			auto uploaded = resources_->CreateMeshletResource(*resource, *data, *model_.GetMesh(i));
			meshletResources_[i] = std::move(resource);
			if(!uploaded) NEXUS_LOG_WARNING("Meshlet", uploaded.error().GetMessageText());
		}
		return {};
	}
	void PrimitiveRenderer::CommitPreparedModel(PrimitiveRenderer& prepared) {
        animationPoses_.clear();
		model_.Swap(prepared.model_); materialResources_.swap(prepared.materialResources_);
		modelTextures_.swap(prepared.modelTextures_); materialSamplers_.swap(prepared.materialSamplers_);
		meshletResources_.swap(prepared.meshletResources_); meshletAttempted_.swap(prepared.meshletAttempted_);
        nodeCullGeometry_.swap(prepared.nodeCullGeometry_);
		opticalMaterials_.swap(prepared.opticalMaterials_);
		std::swap(modelAsset_, prepared.modelAsset_); std::swap(modelPose_, prepared.modelPose_);
		initializationProfile_ = prepared.initializationProfile_;
		selectionDraws_.clear(); shadowDraws_.clear(); opticalDraws_.clear();
		std::vector<uint64_t> generations;
		for(const auto& mesh : model_.meshes_) generations.push_back(mesh->GetGeometryGeneration());
		shadows_.RetainGeometry(generations); optics_.RetainGeometry(generations);
		bakedLighting_.Shutdown(); bakedLighting_.Initialize(*resources_);
	}
	void PrimitiveRenderer::ReuseViewResources(PrimitiveRenderer& previous) noexcept {
		environment_.Swap(previous.environment_);
		shadows_.Swap(previous.shadows_);
		optics_.Swap(previous.optics_);
		meshletSettings_ = previous.meshletSettings_;
        if (!AreMeshShadersAvailable()) meshletSettings_.enabled = false;
        visibilitySettings_ = previous.visibilitySettings_;
	}
	Result<void> PrimitiveRenderer::BakeLighting(const BakedLightingSettings& settings) {
		if(!modelAsset_ || !modelPose_ || !renderScene_) return std::unexpected(Error(ErrorCategory::Resource,91,"Bake requires model and render scene."));
		auto baked=LightBaker{}.Bake(*modelAsset_,*modelPose_,*renderScene_,settings);
		if(!baked) return std::unexpected(std::move(baked.error()));
		return SaveBakedLighting(*baked,settings.cachePath);
	}
	Result<void> PrimitiveRenderer::SetOpticalMaterial(uint32_t slot, const OpticalMaterial& optics) {
		if(slot >= opticalMaterials_.size() || !optics.IsValid())
			return std::unexpected(Error(ErrorCategory::Graphics, 70, "Invalid optical material slot or coefficients."));
		opticalMaterials_[slot].optics = optics;
		return {};
	}
	Result<PrimitiveRenderer::StartupShaders> PrimitiveRenderer::CompileStartupShaders(
		const std::filesystem::path& shaderDirectory) {
		StartupShaders shaders;
		auto result = shaders.vertex.Initialize(
			{shaderDirectory / L"Primitive/Primitive.VS.hlsl", L"main", L"vs_6_6"}, ShaderStage::Vertex);
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}
		result = shaders.pixel.Initialize(
			{.sourcePath = shaderDirectory / L"Primitive/Primitive.PS.hlsl", .entryPoint = L"main",
			 .targetProfile = L"ps_6_6", .cacheAcrossLaunches = true}, ShaderStage::Pixel);
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}
		return shaders;
	}

    PrimitiveRenderer::GraphPipelines* PrimitiveRenderer::FindMaterialGraphPipeline(const MaterialGraphProgram& program, bool dynamicSwitches) {
        const auto& source = dynamicSwitches ? program.dynamicSwitchSource : program.pixelSource;
        const auto& cookedBytes = dynamicSwitches ? program.cookedDynamicSwitch : program.cookedPixel;
        const bool cooked = !cookedBytes.empty();
        const auto key = std::pair{cooked, source};
        const auto pin = [&](const std::shared_ptr<GraphPipelines>& value) {
            graphFrames_[graphFrame_].try_emplace(value.get(), value);
            return value.get();
        };
        const auto failure = [&] {
            if(graphFailures_.size() >= 32) {
                graphFailures_.clear();
            }
            graphFailures_[key] = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        };
        const auto lastUsable = [&]() -> GraphPipelines* {
            const auto previous = lastMaterialGraphPipeline_.find(program.assetReference);
            if(previous != lastMaterialGraphPipeline_.end()) {
                for(const auto& [id, pipeline] : materialGraphPipelines_) {
                    if(pipeline.get() == previous->second) {
                        return pin(pipeline);
                    }
                }
            }
            return nullptr;
        };
        if (const auto existing = materialGraphPipelines_.find(key); existing != materialGraphPipelines_.end()) {
            if (existing->second) {
                lastMaterialGraphPipeline_[program.assetReference] = existing->second.get();
                return pin(existing->second);
            }
            return lastUsable();
        }
        if(auto failed = graphFailures_.find(key); failed != graphFailures_.end() && failed->second > std::chrono::steady_clock::now()) {
            return lastUsable();
        }
        std::vector<uint8_t> bytecode;
        if (!cooked) {
            auto job = graphCompileJobs_.find(source);
            if (job == graphCompileJobs_.end()) {
                if (graphCompileJobs_.size() >= 4) {
                    std::erase_if(graphCompileJobs_, [](const auto& pending) {
                        return pending.second.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                    });
                }
                if (graphCompileJobs_.size() < 4) {
                    // バックグラウンドでDXILを生成し、PSOは描画スレッドで作る。
                    graphCompileJobs_.try_emplace(source, std::async(std::launch::async,
                        [directory = shaderDirectory_, source] {
                            return ShaderCompiler{}.Compile({.sourcePath = directory / L"Primitive/MaterialGraph.PS.hlsl",
                                .entryPoint = L"main", .targetProfile = L"ps_6_6",
                                .includeDirectories = {directory / L"Primitive"}, .cacheAcrossLaunches = true,
                                .sourceText = source});
                        }));
                }
                return lastUsable();
            }
            if (job->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                return lastUsable();
            }
            auto compiled = job->second.get();
            graphCompileJobs_.erase(job);
            if (!compiled) {
                failure();
                NEXUS_LOG_ERROR("MaterialGraph", compiled.error().GetMessageText());
                return lastUsable();
            }
            bytecode = std::move(*compiled);
        }
        graphFailures_.erase(key);
        Shader pixel;
        auto loaded = pixel.InitializeBytecode(cooked ? cookedBytes : bytecode, ShaderStage::Pixel);
        auto pipelines = std::make_unique<GraphPipelines>();
        if (loaded) {
            loaded = resources_->CreateGraphicsPipeline(pipelines->opaque, graphVertexShader_, pixel, graphPipelineDesc_);
        }
        if (loaded) {
            auto blend = graphPipelineDesc_;
            blend.depthStencil.depthWriteEnabled = false;
            blend.alphaBlending = true;
            loaded = resources_->CreateGraphicsPipeline(pipelines->blend, graphVertexShader_, pixel, blend);
        }
        if (loaded) {
            auto selection = graphPipelineDesc_;
            selection.doubleSided = true;
            selection.depthStencilFormat = DepthStencilFormat::None;
            selection.depthStencil = {};
            selection.hdrRenderTarget = false;
            loaded = resources_->CreateGraphicsPipeline(pipelines->selection, graphVertexShader_, pixel, selection);
        }
        if (loaded) {
            auto shadow = graphPipelineDesc_;
            shadow.depthOnly = true;
            shadow.hdrRenderTarget = false;
            loaded = resources_->CreateGraphicsPipeline(pipelines->shadow, graphVertexShader_, std::move(pixel), shadow);
        }
        if (!loaded) {
            failure();
            NEXUS_LOG_ERROR("MaterialGraph", loaded.error().GetMessageText());
            return lastUsable();
        }
        if (cooked) {
            NEXUS_LOG_INFO("MaterialGraph", "Cooked material pixel shader installed in graphics pipelines.");
        }
        if(materialGraphPipelines_.size() >= 128) {
            const auto victim = materialGraphPipelines_.begin();
            std::erase_if(lastMaterialGraphPipeline_, [&](const auto& previous) {
                return previous.second == victim->second.get();
            });
            materialGraphPipelines_.erase(victim);
        }
        auto entry = materialGraphPipelines_.try_emplace(key, std::move(pipelines)).first;
        lastMaterialGraphPipeline_[program.assetReference] = entry->second.get();
        return pin(entry->second);
    }

    void PrimitiveRenderer::QueueStartupShaders(const std::filesystem::path& shaderDirectory) {
		// DXILとReflectionはDeviceを必要としないため、Window・Graphics初期化と並行して準備できる。
		if(startupShaders_.valid()) {
            return;
        }
        startupShaders_ = std::async(std::launch::async, [shaderDirectory] {
			return CompileStartupShaders(shaderDirectory);
		});
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// Primitive描画に必要なShader、Pipeline、Vertex/Index Bufferを初期化する
	/////////////////////////////////////////////////////////////////////////////////////////
	Result<void> PrimitiveRenderer::Initialize(
		const GraphicsRendererInitializationContext& context) {
		initializationProfile_ = {};
		const auto initializationStart = std::chrono::steady_clock::now();
		auto stageStart = initializationStart;
		const auto mark = [&](double& milliseconds) {
			const auto now = std::chrono::steady_clock::now();
			milliseconds = std::chrono::duration<double, std::milli>(now - stageStart).count();
			stageStart = now;
		};
		resources_ = &context.resources;
		shaderDirectory_ = context.shaderDirectory;
		meshShadersSupported_ = resources_->GetCapabilities().SupportsMeshShaders();
        if (!meshShadersSupported_) meshletSettings_.enabled = false;
		// Editor起動時はworkerの結果を受け取り、その他の呼び出し元ではここで準備する。
		auto shaders = startupShaders_.valid() ? startupShaders_.get() : CompileStartupShaders(shaderDirectory_);
		if(!shaders) {
			return std::unexpected(std::move(shaders.error()));
		}

		initializationProfile_.shadersMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - initializationStart).count();
		// Reflectionでsemanticを検証しつつ、CPU構造からしか安全に決められないoffsetを明示する。
		GraphicsPipelineDesc pipelineDesc;
		pipelineDesc.hdrRenderTarget = true;
		pipelineDesc.vertexLayout = {
			{"POSITION", 0, VertexFormat::Float3, offsetof(ModelVertex, position)},
			{"NORMAL", 0, VertexFormat::Float3, offsetof(ModelVertex, normal)},
			{"TEXCOORD", 0, VertexFormat::Float2, offsetof(ModelVertex, texcoord)},
			{"COLOR", 0, VertexFormat::Float4, offsetof(ModelVertex, color)},
			{"BLENDINDICES", 0, VertexFormat::Float4, offsetof(ModelVertex, jointIndices)},
			{"BLENDWEIGHT", 0, VertexFormat::Float4, offsetof(ModelVertex, jointWeights)},
			{"TANGENT", 0, VertexFormat::Float4, offsetof(ModelVertex, tangent)},
			{"TEXCOORD", 1, VertexFormat::Float2, offsetof(ModelVertex, lightmapUV)}};
		pipelineDesc.depthStencilFormat				= DepthStencilFormat::D32Float;
		pipelineDesc.depthStencil.depthTestEnabled	= true;
		pipelineDesc.depthStencil.depthWriteEnabled = true;
		pipelineDesc.depthStencil.compareOperation	= CompareOperation::Less;
		auto result = context.resources.CreateGraphicsPipeline(
			pipeline_, shaders->vertex, shaders->pixel, pipelineDesc);
		if(!result) {
			return std::unexpected(std::move(result.error()));
		}

        graphVertexShader_ = shaders->vertex;
        graphPipelineDesc_ = pipelineDesc;
        pipelineDesc.depthStencil.depthWriteEnabled = false;
        pipelineDesc.alphaBlending = true;
        result = context.resources.CreateGraphicsPipeline(transparentPipeline_,
            std::move(shaders->vertex), std::move(shaders->pixel), pipelineDesc);
        if (!result) {
            return result;
        }

		mark(initializationProfile_.pipelineMs);
		initializationProfile_.pipelineCreationMs = initializationProfile_.pipelineMs - initializationProfile_.shadersMs;
		// モデルの選択・CPUロード・再生設定はScene側で済ませる。ここではGPU転送だけを担当する。
        result = selectionOutline_.Initialize(context.resources, context.shaderDirectory);
        if(!result) return result;
        result = grid_.Initialize(context);
        if(!result) return result;
        result = debugDraw_.Initialize(context);
        if(!result) {
            return result;
        }
		mark(initializationProfile_.selectionMs);

        if(modelAsset_ == nullptr || modelPose_ == nullptr || modelPose_->GetAsset() != modelAsset_) {
			Shutdown();
			return std::unexpected(Error(ErrorCategory::Resource, 1, "Scene model input is not connected."));
		}
		auto built = BuildModelResources(context, initializationReuse_.get(), {});
		if(!built) { Shutdown(); return built; }
		stageStart = std::chrono::steady_clock::now();
        auto initialBuffer = std::make_unique<ConstantBuffer>();
        result = resources_->CreateConstantBuffer(*initialBuffer, sizeof(PrimitiveDrawData));
        if(!result) { Shutdown(); return result; }
        drawBuffers_.push_back(std::move(initialBuffer));
		result = resources_->CreateShadowSystem(shadows_, context.shaderDirectory);
		if(!result) {
			Shutdown();
			return result;
		}
		result = optics_.Initialize(*resources_, context.shaderDirectory);
		if(!result) {
			Shutdown();
			return result;
		}
		result = environment_.Initialize(context.resources, context.shaderDirectory);
		if(!result) { Shutdown(); return result; }
		bakedLighting_.Initialize(context.resources);
		mark(initializationProfile_.viewSystemsMs);
		if(meshletSettings_.enabled && model_.GetMeshCount() != 0) {
			auto meshlets = EnsureMeshlets(initializationReuse_.get(), {}, true);
			if(!meshlets) NEXUS_LOG_WARNING("Meshlet", meshlets.error().GetMessageText());
		}
		mark(initializationProfile_.meshletsMs);
		initializationProfile_.totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - initializationStart).count();
		NEXUS_LOG_INFO("Assets.Profile", "Renderer initialization: meshes=" + std::to_string(initializationProfile_.meshes) +
			", vertices=" + std::to_string(initializationProfile_.vertices) + ", materials=" + std::to_string(initializationProfile_.materials) +
			", encodedTextureMiB=" + std::to_string(double(initializationProfile_.encodedTextureBytes) / (1024 * 1024)) +
			", pipeline=" + std::to_string(initializationProfile_.pipelineMs) + ", selection=" + std::to_string(initializationProfile_.selectionMs) +
			", geometry=" + std::to_string(initializationProfile_.geometryMs) + ", textures=" + std::to_string(initializationProfile_.texturesMs) +
			", viewSystems=" + std::to_string(initializationProfile_.viewSystemsMs) + ", meshlets=" + std::to_string(initializationProfile_.meshletsMs) +
			", shaders=" + std::to_string(initializationProfile_.shadersMs) + ", pipelineCreation=" + std::to_string(initializationProfile_.pipelineCreationMs) +
			", meshletPipeline=" + std::to_string(initializationProfile_.meshletPipelineMs) + ", total=" + std::to_string(initializationProfile_.totalMs) + " ms.");
		return {};
	}

	void PrimitiveRenderer::Shutdown() noexcept {
        // 未消費のコンパイルも終了を待ち、次の初期化へ持ち越さない。
        if(startupShaders_.valid()) {
            startupShaders_.wait();
            startupShaders_ = {};
        }
        deformationBuffers_.clear();
        animationPoses_.clear();
		meshShadersSupported_ = false;
        nodeCullGeometry_.clear();
        visibilityStatistics_ = {};
        selectionDraws_.clear();
        selectionOutline_.Shutdown();
        grid_.Shutdown();
        debugDraw_.Shutdown();
		// GraphicsSystem の GPU idle 後に呼ばれる。元 Vertex Buffer より先に解放する。
		meshletResources_.clear();
		meshPipeline_.Shutdown();
		optics_.Shutdown();
		environment_.Shutdown();
		bakedLighting_.Shutdown();
		opticalDraws_.clear();
		opticalMaterials_.clear();
		shadows_.Shutdown();
		shadowDraws_.clear();
		drawBuffers_.clear();

		materialResources_.clear();
        materialSamplers_.clear();
		modelTextures_.clear();
		meshletAttempted_.clear();
		// PipelineとBufferはいずれもDevice依存なので、GraphicsSystemがDeviceより先に呼び出す。

		model_.Shutdown();
        ClearThumbnailGraphValidation();
        graphCompileJobs_.clear();
        graphParameterBuffer_.Shutdown();
        graphTextures_.clear();
        lastMaterialGraphPipeline_.clear();
        graphFrames_.clear();
        graphFailures_.clear();
        materialGraphPipelines_.clear();
        transparentPipeline_.Shutdown();
		pipeline_.Shutdown();
		resources_ = nullptr;
	}

    Result<DeformationData> PrimitiveRenderer::PrepareDeformation(size_t object, uint32_t nodeIndex, const ModelInstance& pose, uint32_t frame) {
        DeformationData data;
        const auto& node = model_.GetNodes()[nodeIndex];
        if(node.meshIndices.empty()) {
            return data;
        }
        const auto skin = model_.GetMeshSkinIndex(node.meshIndices.front());
        const auto* palette = skin == MeshAssetData::kNoSkin ? nullptr : pose.GetSkinPalette(skin);
        const auto& weights = pose.GetMorphWeights(nodeIndex);
        if((skin != MeshAssetData::kNoSkin && !palette) || (palette && palette->size() > kMaxSkinJoints) || weights.size() > kMaxMorphTargets) {
            return std::unexpected(Error(ErrorCategory::Graphics, 144, "Invalid deformation pose dimensions"));
        }
        data.jointCount = palette ? static_cast<uint32_t>(palette->size()) : 0;
        data.weightOffset = data.jointCount * sizeof(Matrix4x4);
        data.weightCount = static_cast<uint32_t>(weights.size());
        if(!data.jointCount && !data.weightCount) {
            return data;
        }
        std::vector<uint8_t> bytes(data.weightOffset + weights.size() * sizeof(float));
        if(palette) {
            std::memcpy(bytes.data(), palette->data(), data.weightOffset);
        }
        if(!weights.empty()) {
            std::memcpy(bytes.data() + data.weightOffset, weights.data(), weights.size() * sizeof(float));
        }
        const size_t index = object * model_.GetNodes().size() + nodeIndex;
        if(deformationBuffers_.size() <= index) {
            deformationBuffers_.resize(index + 1);
        }
        if(!deformationBuffers_[index]) {
            deformationBuffers_[index] = std::make_unique<FrameDataBuffer>();
        }
        const auto written = deformationBuffers_[index]->Write(*resources_, frame, bytes);
        if(!written) {
            return std::unexpected(written.error());
        }
        data.poseBuffer = *written;
        return data;
    }
    void PrimitiveRenderer::ValidateThumbnailGraph(uint64_t token, std::shared_ptr<const MaterialGraphProgram> program) {
        if (thumbnailGraphState_.Token() == token && thumbnailGraphProgram_ == program) {
            return;
        }
        thumbnailGraphProgram_ = std::move(program);
        if (thumbnailGraphProgram_) {
            thumbnailGraphState_.Begin(token);
        } else {
            thumbnailGraphState_.Reset();
        }
    }

    void PrimitiveRenderer::ClearThumbnailGraphValidation() noexcept {
        thumbnailGraphProgram_.reset();
        thumbnailGraphState_.Reset();
    }

    MaterialPreviewGraphResult PrimitiveRenderer::ThumbnailGraphWarmup(uint64_t token) const noexcept {
        return thumbnailGraphState_.Warmup(token);
    }

    bool PrimitiveRenderer::ArmThumbnailGraphCapture(uint64_t token) noexcept {
        return thumbnailGraphState_.ArmCapture(token);
    }

    MaterialPreviewGraphResult PrimitiveRenderer::ThumbnailGraphCaptured(uint64_t token) const noexcept {
        return thumbnailGraphState_.Captured(token);
    }

    void PrimitiveRenderer::RetirePreviewGraphTexturesAfterIdle() {
        // These are graph-only textures allocated under independent resource IDs.
        // At the caller's existing idle boundary, any retained graph descriptor is safe to release.
        std::erase_if(modelTextures_, [&](const auto& entry) {
            return std::ranges::any_of(graphTextures_, [&](const auto& graph) {
                return graph.second == entry.second;
            });
        });
        graphTextures_.clear();
    }

	void PrimitiveRenderer::Render(GraphicsContext& context) {
        auto* graphValidation = thumbnailGraphState_.Active() ? &thumbnailGraphState_ : nullptr;
        // Every return path (including zero drawable geometry) reports the frame outcome.
        struct GraphValidationFrame {
            MaterialPreviewGraphState* state;
            ~GraphValidationFrame() {
                if (state) {
                    state->EndFrame();
                }
            }
        } graphValidationFrame{graphValidation};
        if (graphValidation) {
            graphValidation->BeginFrame();
        }
        const auto cpuOptimization = cpuOptimizationSettings_;
        visibilityStatistics_ = {};
		optics_.ClearFrameOutputs();
		drawData_.diffuseGIIndex=0;
		drawData_.ddgi={};
		const uint32_t frameIndex = context.GetFrameIndex();
		if(drawBuffers_.empty() ||
		   frameIndex >= drawBuffers_.front()->GetFrameCount()) {
			return;
		}
		graphFrame_ = frameIndex;
        graphFrames_[frameIndex].clear();
        if(context.GetRenderWidth() == 0 || context.GetRenderHeight() == 0) return;

		// Sceneがない場合は描画しない。Renderer自身がゲーム空間やCameraを補完しない。
		if(renderScene_ == nullptr || !renderScene_->camera.has_value() || modelPose_ == nullptr) return;
        if (meshletSettings_.enabled && AreMeshShadersAvailable() && !renderScene_->primitives.empty() &&
            model_.GetMeshCount() != 0) {
            auto meshlets = EnsureMeshlets(nullptr, {}, true);
            if (!meshlets) NEXUS_LOG_WARNING("Meshlet", meshlets.error().GetMessageText());
        }
        const Matrix4x4 projection = renderScene_->camera->viewProjectionMatrix;
        const auto meshletDebugFrame = PrepareMeshletDebugFrame(meshletSettings_,
            meshletSettings_.enabled && AreMeshShadersAvailable() && renderScene_->meshletDebugGameViewProjection
                ? &*renderScene_->meshletDebugGameViewProjection : nullptr);
        const auto cameraWorld = TryInverse(renderScene_->camera->viewMatrix);
        if (!cameraWorld) return;
        const std::array<float, 3> cameraPosition{cameraWorld->At(3, 0), cameraWorld->At(3, 1), cameraWorld->At(3, 2)};
        const RenderFrustum cameraFrustum(projection);
		const size_t	objectCount = renderScene_->primitives.size();
        animationPoses_.resize(objectCount);
        // Sample once per object/frame. Forward, shadow and selection use the same pose.
        std::vector<const ModelInstance*> objectPoses(objectCount, modelPose_);
        for(size_t index = 0; index < objectCount; ++index) {
            const auto& sample = renderScene_->primitives[index].animation;
            if(!sample) continue;
            auto& pose = animationPoses_[index];
            if(pose.GetAsset() != modelAsset_) {
                pose.Shutdown();
                if(!pose.Initialize(*modelAsset_)) continue;
            }
            const auto status = !sample->layers.empty() ? pose.SampleLayers(sample->layers) : sample->blendWeight > 0
                ? pose.SampleBlend(sample->index, sample->time, sample->loop,
                    sample->blendIndex, sample->blendTime, sample->blendLoop, sample->blendWeight)
                : pose.Sample(sample->index, sample->time, sample->loop);
            if(status) {
                objectPoses[index] = &pose;
            }
        }
        // Every render pass consumes the same compact list of selected model nodes.
        // The model library may contain a full copy of a GLB for each material variant.
        struct ObjectNodes {
            size_t begin = 0, end = 0, deformationOffset = 0;
            RenderBounds worldBounds;
            RenderRejectReason reject = RenderRejectReason::Visible;
            bool submitted = false;
        };
        const size_t nodeCount = model_.GetNodes().size();
        std::vector<ObjectNodes> objectNodes;
        objectNodes.reserve(objectCount);
        size_t deformationCount = 0;
        // 同一ビューの境界計算・影・不透明パスでのみ共有し、次フレームの姿勢は再計算する。
        static const bool reuseRigidSetting = RigidTransformScratchRequested();
        bool reuseRigid = reuseRigidSetting;
        std::vector<RigidTransformFrameScratch::Node> nodeTransformsScratch;
        for (const auto& object : renderScene_->primitives) {
            size_t begin = std::min<size_t>(object.nodeBegin, nodeCount);
            size_t end = std::clamp<size_t>(object.nodeEnd, begin, nodeCount);
            if (object.nodeIndex != PrimitiveRenderItem::kAllNodes) {
                if (object.nodeIndex >= begin && object.nodeIndex < end) {
                    begin = object.nodeIndex;
                    end = begin + 1;
                } else {
                    end = begin;
                }
            }
            RenderBounds bounds;
            bool hasGeometry = false, safe = true;
            const auto& transforms = objectPoses[objectNodes.size()]->GetNodeWorldTransforms();
            if (reuseRigid) {
                const auto span = end - begin;
                if (span > nodeTransformsScratch.max_size() ||
                    deformationCount > nodeTransformsScratch.max_size() - span) {
                    reuseRigid = false;
                } else {
                    try {
                        nodeTransformsScratch.resize(deformationCount + span);
                    } catch (const std::bad_alloc&) {
                        // All previously stored bounds have the same value as the legacy route;
                        // no forward work has been recorded. The rest of this view stays legacy.
                        reuseRigid = false;
                    }
                }
            }
            const bool sampleRigid = reuseRigid && !object.animation;
            for (size_t n = begin; n < end; ++n) {
                if (n >= nodeCullGeometry_.size() || n >= transforms.size()) { safe = false; break; }
                const auto& node = nodeCullGeometry_[n];
                if (!node.hasGeometry) continue;
                hasGeometry = true;
                if (!node.local.IsValid()) { safe = false; break; }
                const auto world = sampleRigid
                    ? nodeTransformsScratch[deformationCount + n - begin].World(transforms[n], object.worldMatrix)
                    : Multiply(transforms[n], object.worldMatrix);
                const auto transformed = node.local.ToWorld(world);
                if (!transformed.IsValid()) { safe = false; break; }
                bounds.Include(transformed);
            }
            if (!safe) bounds = {};
            // An uncertain range with selected nodes remains a candidate.
            if (hasGeometry || (!safe && begin < end)) {
                ++visibilityStatistics_.candidates;
                if (!bounds.IsValid()) ++visibilityStatistics_.withoutBounds;
            }
            const auto reject = ClassifyRenderBounds(bounds, cameraFrustum, cameraPosition,
                visibilitySettings_.frustum, visibilitySettings_.maxDistance);
            if (hasGeometry || (!safe && begin < end)) {
                if (reject == RenderRejectReason::Frustum) ++visibilityStatistics_.frustumRejected;
                else if (reject == RenderRejectReason::Distance) ++visibilityStatistics_.distanceRejected;
                else ++visibilityStatistics_.visible;
            }
            objectNodes.push_back({begin, end, deformationCount, bounds, reject, false});
            deformationCount += end - begin;
        }
        std::vector<DeformationData> deformation(deformationCount);
        for (size_t object = 0; object < objectCount; ++object) {
            const auto& nodes = objectNodes[object];
            for (auto node = nodes.begin; node < nodes.end; ++node) {
                const auto prepared = PrepareDeformation(object, static_cast<uint32_t>(node), *objectPoses[object], frameIndex);
                if (!prepared) {
                    NEXUS_LOG_ERROR("Deformation", prepared.error().GetMessageText());
                    return;
                }
                deformation[nodes.deformationOffset + node - nodes.begin] = *prepared;
            }
        }
		const auto environmentSettings = renderScene_->GetEnvironmentLighting();
		auto environmentStatus = environment_.Prepare(environmentSettings);
		if(!environmentStatus) NEXUS_LOG_ERROR("Environment", environmentStatus.error().GetMessageText());
		drawData_.environment = environment_.GetDrawData(environmentSettings);
		// GI用の強い空を、GIオフ時に未遮蔽の環境光としてそのまま注入しない。
		const bool giRequested = renderScene_->ddgi.enabled || renderScene_->bakedLighting.enabled || renderScene_->globalIllumination.enabled;
		const float fallbackIntensity = (giRequested || renderScene_->skyLight.has_value()) ? 1.0f :
			(std::isfinite(renderScene_->fallbackEnvironmentIntensity) ? std::clamp(renderScene_->fallbackEnvironmentIntensity, 0.0f, 1.0f) : 0.0f);
		auto ambientIrradiance = renderScene_->ambientIrradiance;
        if(renderScene_->skyLight) ambientIrradiance = {};
		for(auto& channel : ambientIrradiance) channel *= fallbackIntensity;
		drawData_.environment.parameters[0] *= fallbackIntensity;
		const bool dynamicGI=renderScene_->ddgi.enabled && resources_->GetCapabilities().SupportsRayTracing();
		auto bakedStatus = dynamicGI?Result<void>{}:bakedLighting_.Prepare(*modelAsset_,*modelPose_,*renderScene_);
		if(!bakedStatus) NEXUS_LOG_ERROR("BakedGI",bakedStatus.error().GetMessageText());
		auto bakedSettings=renderScene_->bakedLighting;
		if(dynamicGI) bakedSettings.enabled=false;
		const auto bakedData = bakedLighting_.GetDrawData(bakedSettings);
		auto realtimeGI = renderScene_->globalIllumination;
		// ベイク方式を選択した場合はキャッシュ未作成時もRTGIを起動しない。
		if(renderScene_->bakedLighting.enabled || renderScene_->ddgi.enabled) realtimeGI.enabled = false;
		drawData_.cameraPosition = {cameraWorld->At(3, 0), cameraWorld->At(3, 1), cameraWorld->At(3, 2), 1};
		for(size_t i = 0; i < 3; ++i) drawData_.ambientIrradiance[i] = ambientIrradiance[i];
		const auto& fog = renderScene_->fog;
		const bool validFog = fog.IsValid();
		drawData_.fogColorEnabled = validFog ? std::array<float, 4>{fog.color[0], fog.color[1], fog.color[2], fog.enabled ? 1.0f : 0.0f}
			: std::array<float, 4>{};
		drawData_.fogDistances = validFog ? std::array<float, 4>{fog.startDistance, fog.endDistance, 0, 0}
			: std::array<float, 4>{0, 1, 0, 0};
        drawData_.fogHeight = validFog ? std::array<float, 4>{fog.density, fog.heightFalloff, fog.height, fog.exponentialHeight ? 1.0f : 0.0f} : std::array<float, 4>{};
        drawData_.fogLimits = validFog ? std::array<float, 4>{fog.maxOpacity, fog.cutoffDistance, 0, 0} : std::array<float, 4>{};
		// Extract Geometry from the already available draw snapshot, never walk Scene/ECS
		// again. Static meshes are shared by all Instances, while transforms remain per-instance.
        shadowGraphConstants_.clear();
        static const auto graphStart = std::chrono::steady_clock::now();
        const float graphTime = renderScene_->materialTime.value_or(
            std::chrono::duration<float>(std::chrono::steady_clock::now() - graphStart).count());
        std::map<const MaterialGraphProgram*, uint32_t> graphParameterOffsets;
        std::map<const PrimitiveRenderItem*, std::pair<uint32_t, bool>> instanceGraphOffsets;
        std::vector<std::array<float, 4>> packedGraphParameters;
        const auto appendParameters = [&](const MaterialGraphProgram& program) {
            const auto first = packedGraphParameters.size();
            packedGraphParameters.insert(packedGraphParameters.end(), program.parameters.begin(), program.parameters.end());
            for (const auto& binding : program.resourceParameters) {
                const auto resource = GetGraphResource(program, binding.kind, binding.reference);
                if (resource) {
                    packedGraphParameters[first + binding.index][0] = std::bit_cast<float>(*resource);
                } else {
                    if (graphValidation && thumbnailGraphProgram_.get() == &program) {
                        graphValidation->NoteFailure();
                    }
                    NEXUS_LOG_ERROR("MaterialGraph", resource.error().GetMessageText());
                }
            }
        };
        // Scalar/Colorの値はVariantを増やさず、Frame別のBufferから全パスへ渡す。

        for (const auto& object : renderScene_->primitives) {
            // 部分指定でも同じGraphのパラメータ領域を共有し、描画前にまとめて転送する。
            if (object.resolvedSubmeshes) {
                for (const auto& [slot, asset] : *object.resolvedSubmeshes) {
                    const auto* partProgram = asset.graphProgram.get();
                    if (partProgram && !partProgram->parameters.empty() &&
                        graphParameterOffsets.try_emplace(partProgram,
                            static_cast<uint32_t>(packedGraphParameters.size() * sizeof(std::array<float, 4>))).second) {
                        appendParameters(*partProgram);
                    }
                }
            }
            const auto* program = object.graphProgram.get();
            if (!program || program->parameters.empty()) continue;
            const auto saved = object.slotMaterialOverrides.find(static_cast<uint32_t>(object.assetSurface.slot));
            const auto* authored = saved == object.slotMaterialOverrides.end() ? nullptr : &saved->second;
            const auto* runtime = object.dynamicMaterial ? &*object.dynamicMaterial : nullptr;
            if ((authored && !authored->graphValues.empty()) || (runtime && !runtime->graphValues.empty())) {
                // 値だけを差し替え、同じ Graph PSO を他のインスタンスと共有する。
                const auto first = packedGraphParameters.size();
                bool dynamicSwitches = false;
                appendParameters(*program);
                for (const auto* layer : {authored, runtime}) {
                    if (!layer) {
                        continue;
                    }
                    for (const auto& [id, value] : layer->graphValues) {
                        const auto parameter = std::ranges::find(program->parameterIds, id);
                        if (parameter == program->parameterIds.end()) {
                            continue;
                        }
                        const auto index = static_cast<size_t>(parameter - program->parameterIds.begin());
                        if (program->parameterTypes[index] != value.index()) {
                            continue;
                        }
                        auto& row = packedGraphParameters[first + index];
                        std::visit([&](const auto& typed) {
                            using Value = std::decay_t<decltype(typed)>;
                            if constexpr (std::is_same_v<Value, float>) {
                                row.fill(typed);
                            } else if constexpr (std::is_same_v<Value, bool>) {
                                row.fill(typed ? 1.f : 0.f);
                                dynamicSwitches = true;
                            } else if constexpr (std::is_same_v<Value, std::string>) {
                                const auto binding = std::ranges::find(program->resourceParameters, index,
                                    &MaterialGraphProgram::ResourceParameter::index);
                                if (binding != program->resourceParameters.end()) {
                                    const auto resource = GetGraphResource(*program, binding->kind, typed);
                                    if (resource) {
                                        row[0] = std::bit_cast<float>(*resource);
                                    } else {
                                        NEXUS_LOG_ERROR("MaterialGraph", resource.error().GetMessageText());
                                    }
                                }
                            } else {
                                std::ranges::copy(typed, row.begin());
                            }
                        }, value);
                    }
                }
                instanceGraphOffsets.emplace(&object, std::pair{
                    static_cast<uint32_t>(first * sizeof(std::array<float, 4>)), dynamicSwitches});
                continue;
            }
            const auto [entry, inserted] = graphParameterOffsets.try_emplace(program,
                static_cast<uint32_t>(packedGraphParameters.size() * sizeof(std::array<float, 4>)));
            if (inserted) {
                appendParameters(*program);
            }
        }
        uint32_t graphParameterIndex = 0;
        if (!packedGraphParameters.empty()) {
            const auto bytes = std::as_bytes(std::span(packedGraphParameters));
            const auto uploaded = graphParameterBuffer_.Write(*resources_, frameIndex,
                {reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
            if (uploaded) {
                graphParameterIndex = *uploaded;
            } else {
                if (graphValidation && thumbnailGraphProgram_ && !thumbnailGraphProgram_->parameters.empty()) {
                    graphValidation->NoteFailure();
                }
                NEXUS_LOG_ERROR("MaterialGraph", uploaded.error().GetMessageText());
            }
        }
        const auto setGraphInputs = [&](PrimitiveDrawData& data, const PrimitiveRenderItem& object, uint32_t slot,
                                        const MaterialGraphProgram* partProgram = nullptr) {
            const auto& program = partProgram ? *partProgram : *object.graphProgram;
            const auto& inputs = program.inputs;
            unsigned mask = program.outputMask;
            const auto maskOverrides = [&](const DynamicMaterialValues& values) {
                if (values.baseColor) mask &= ~1u;
                if (values.metallic) mask &= ~2u;
                if (values.roughness) mask &= ~4u;
                if (values.emissive) mask &= ~8u;
            };
            if (object.material.AppliesTo(slot, object.materialBegin)) {
                mask &= ~15u;
            }
            const auto saved = object.slotMaterialOverrides.find(slot - object.materialBegin);
            if (saved != object.slotMaterialOverrides.end()) {
                maskOverrides(saved->second);
            }
            if (!partProgram && object.dynamicMaterial) {
                maskOverrides(*object.dynamicMaterial);
            }
            data.graphBaseColor = inputs.baseColor;
            data.graphPbr = {inputs.metallic, inputs.roughness, 0, static_cast<float>(mask)};
            data.graphEmissive = {inputs.emissive[0], inputs.emissive[1], inputs.emissive[2], graphTime};
            data.graphTint = object.tint;
            const auto instance = partProgram ? instanceGraphOffsets.end() : instanceGraphOffsets.find(&object);
            const auto offset = instance != instanceGraphOffsets.end() ? instance->second.first :
                program.parameters.empty() ? 0 : graphParameterOffsets.at(&program);
            const bool dynamicSwitches = instance != instanceGraphOffsets.end() && instance->second.second;
            data.graphParameters = {graphParameterIndex, offset, 0, dynamicSwitches ? 1u : 0u};
        };
        // コンパイル結果の取り込みと PSO の Frame 所有権確保は記録スレッドで一度だけ行う。
        std::map<const MaterialGraphProgram*, std::array<std::optional<GraphPipelines*>, 2>> frameGraphPipelines;
        const auto frameGraphPipeline = [&](const MaterialGraphProgram& program, bool dynamicSwitches) {
            auto& pipeline = frameGraphPipelines[&program][dynamicSwitches ? 1 : 0];
            if (!pipeline.has_value()) {
                pipeline = FindMaterialGraphPipeline(program, dynamicSwitches);
            }
            return *pipeline;
        };
        const auto bindShadowGraph = [&](ShadowDrawItem& draw, const PrimitiveRenderItem& object) {
            auto& data = shadowGraphConstants_.emplace_back();
            setGraphInputs(data, object, draw.materialSlot);
            auto* graph = frameGraphPipeline(*object.graphProgram, data.graphParameters[3] != 0);
            if (!graph) {
                shadowGraphConstants_.pop_back();
                return;
            }
            const auto& gpu = materialResources_[draw.materialSlot];
            data.graphPbr[2] = 1;
            data.tint[3] = draw.alphaFactor;
            data.cameraPosition = drawData_.cameraPosition;
            data.uvTransform = draw.uvTransform;
            data.textureProjection = draw.projection;
            data.textureIndex = draw.alphaTexture;
            data.samplerIndex = draw.alphaSampler;
            data.normalTextureIndex = gpu.normalRef.index;
            data.normalSamplerIndex = gpu.normalSamplerRef.index;
            data.metallicRoughnessTextureIndex = gpu.metallicRoughnessRef.index;
            data.metallicRoughnessSamplerIndex = gpu.metallicRoughnessSamplerRef.index;
            data.extraMaps = {gpu.emissiveRef.index, gpu.emissiveSamplerRef.index,
                gpu.occlusionRef.index, gpu.occlusionSamplerRef.index};
            data.padding = draw.alphaCutoff;
            draw.graphPipeline = &graph->shadow;
            draw.graphConstants = &data;
        };
        struct DrawListRange {
            size_t objectBegin = 0, objectEnd = 0;
            size_t outputBegin = 0, outputEnd = 0;
            std::exception_ptr failure;
            std::vector<std::pair<size_t, const PrimitiveRenderItem*>> maskedGraphs;
        };
        const bool parallelDrawLists = objectCount >= 2048 && ParallelDrawListRequested();
        std::vector<std::optional<MeshCullingPlanes>> preparedMeshPlanes;
        if (parallelDrawLists && meshletDebugFrame.dispatchSettings.enabled && AreMeshShadersAvailable() &&
            !meshletDebugFrame.gameViewProjection && PrepareMeshPlanesRequested() &&
            deformationCount <= preparedMeshPlanes.max_size()) {
            try {
                preparedMeshPlanes.resize(deformationCount);
            } catch (const std::bad_alloc&) {
                // 平面用の一時領域を確保できない場合もDispatch側で従来通り計算できる。
            }
        }
        const auto& meshletResources = meshletResources_;
        const auto buildDrawListRange = [&](DrawListRange& range) {
            size_t output = range.outputBegin;
		for(size_t objectIndex = range.objectBegin; objectIndex < range.objectEnd; ++objectIndex) {
            const auto& object = renderScene_->primitives[objectIndex];
            const auto* objectPose = objectPoses[objectIndex];
            const auto& shadowNodeTransforms = objectPose->GetNodeWorldTransforms();
            const auto& nodes = objectNodes[objectIndex];
            for (auto nodeIndex = nodes.begin; nodeIndex < nodes.end; ++nodeIndex) {
				const auto& node = model_.GetNodes()[nodeIndex];
                bool considerMeshPlanes = !preparedMeshPlanes.empty() && !object.animation &&
                    nodes.reject == RenderRejectReason::Visible;
				for(const uint32_t meshIndex : node.meshIndices) {
					const auto* mesh = model_.GetMesh(meshIndex);
					if(!mesh) continue;
					const uint32_t skin	   = model_.GetMeshSkinIndex(meshIndex);
					const bool	   skinned = skin != MeshAssetData::kNoSkin;
					ShadowDrawItem draw;
					draw.mesh		= mesh;
                    draw.deformation = mesh->GetDeformation();
                    const auto& poseData = deformation[nodes.deformationOffset + nodeIndex - nodes.begin];
                    draw.deformation.poseBuffer = poseData.poseBuffer;
                    draw.deformation.jointCount = poseData.jointCount;
                    draw.deformation.weightOffset = poseData.weightOffset;
                    draw.deformation.weightCount = poseData.weightCount;
					draw.instanceId = object.sourceObject.value;
                    draw.cameraVisible = nodes.reject == RenderRejectReason::Visible;
                    if (visibilitySettings_.frustum) draw.casterBounds = nodes.worldBounds;
                    if (reuseRigid && !skinned && !object.animation) {
                        auto& slot = nodeTransformsScratch[nodes.deformationOffset + nodeIndex - nodes.begin];
                        draw.world = slot.World(shadowNodeTransforms[nodeIndex], object.worldMatrix);
                        if (!slot.Inverse(shadowNodeTransforms[nodeIndex], object.worldMatrix)) continue;
                    } else {
                        draw.world = skinned ? object.worldMatrix : Multiply(shadowNodeTransforms[nodeIndex], object.worldMatrix);
                        if (!TryInverse(draw.world)) continue;
                    }
                    if (considerMeshPlanes && !skinned && draw.deformation.targetCount == 0 &&
                        meshIndex < meshletResources.size() && meshletResources[meshIndex]) {
                        considerMeshPlanes = false;
                        // Forwardは先頭meshのskin判定をノード内で共有する。混在時は従来の入力を使う。
                        const bool allRigid = std::ranges::all_of(node.meshIndices, [&](uint32_t index) {
                            return model_.GetMeshSkinIndex(index) == MeshAssetData::kNoSkin;
                        });
                        if (allRigid) {
                            preparedMeshPlanes[nodes.deformationOffset + nodeIndex - nodes.begin] =
                                PrepareMeshCullingPlanes(Multiply(draw.world, projection));
                        }
                    }
					if(skinned) {
						const auto* palette = objectPose->GetSkinPalette(skin);
						if(!palette || palette->size() > kMaxSkinJoints) continue;
						draw.jointPalette = *palette;
					}
					// 変形前の頂点と描画に使うポーズをDXRにも渡す。
                    if(skinned || draw.deformation.targetCount) {
                        draw.deformationSource = &modelAsset_->meshes[meshIndex];
                        draw.morphWeights = objectPose->GetMorphWeights(static_cast<uint32_t>(nodeIndex));
                    }
                    // glTF は primitive ごとに独立した MeshResource になる。
                    // 別スロットの明示マテリアルで葉や標識の影を上書きしない。
                    const auto& sections = mesh->GetSubmeshes();
                    const uint32_t importedSlot = sections.size() == 1 ? sections.front().materialSlot : UINT32_MAX;
                    if (importedSlot < model_.GetMaterials().size() && importedSlot < materialResources_.size() &&
                        importedSlot >= object.materialBegin && model_.GetMaterials()[importedSlot].alphaCutoff >= 0 &&
                        !object.assetSurface.AppliesTo(importedSlot, object.materialBegin)) {
                        const auto& imported = model_.GetMaterials()[importedSlot];
                        const auto& texture = materialResources_[importedSlot];
                        draw.materialSlot = importedSlot;
                        draw.alphaTexture = texture.textureRef.index;
                        draw.alphaSampler = texture.samplerRef.index;
                        draw.alphaCutoff = imported.alphaCutoff;
                        float opacity = object.material.AppliesTo(importedSlot, object.materialBegin) ?
                            object.material.baseColor[3] : imported.baseColorFactor[3];
                        const auto localSlot = importedSlot - object.materialBegin;
                        const auto saved = object.slotMaterialOverrides.find(localSlot);
                        if (saved != object.slotMaterialOverrides.end() && saved->second.baseColor) {
                            opacity = (*saved->second.baseColor)[3];
                        }
                        if (object.dynamicMaterial && localSlot == static_cast<uint32_t>(object.assetSurface.slot) &&
                            object.dynamicMaterial->baseColor) {
                            opacity = (*object.dynamicMaterial->baseColor)[3];
                        }
                        draw.alphaFactor = opacity * object.tint[3];
                        draw.uvTransform = object.uvTransform;
                        draw.projection = object.textureProjection;
                    } else if ((object.assetAlphaBlend || object.assetAlphaCutoff >= 0) &&
                        object.materialBegin + static_cast<uint32_t>(object.assetSurface.slot) < materialResources_.size()) {
                        draw.materialSlot = object.materialBegin + static_cast<uint32_t>(object.assetSurface.slot);
                        const auto& gpu = materialResources_[draw.materialSlot];
                        draw.alphaTexture = gpu.textureRef.index;
                        draw.alphaSampler = gpu.samplerRef.index;
                        draw.alphaBlend = object.assetAlphaBlend;
                        draw.alphaCutoff = object.assetAlphaCutoff;
                        float alpha = object.material.AppliesTo(draw.materialSlot, object.materialBegin) ?
                            object.material.baseColor[3] : object.assetSurface.baseColor[3];
                        const auto saved = object.slotMaterialOverrides.find(static_cast<uint32_t>(object.assetSurface.slot));
                        if (saved != object.slotMaterialOverrides.end() && saved->second.baseColor) {
                            alpha = (*saved->second.baseColor)[3];
                        }
                        if (object.dynamicMaterial && object.dynamicMaterial->baseColor) {
                            alpha = (*object.dynamicMaterial->baseColor)[3];
                        }
                        draw.alphaFactor = alpha * object.tint[3];
                        draw.uvTransform = object.uvTransform;
                        draw.projection = object.assetProjection[0] > 0 ? object.assetProjection : object.textureProjection;
                        if (!draw.alphaBlend && draw.alphaCutoff >= 0 && object.graphProgram &&
                            (object.graphProgram->parameters.empty() || graphParameterIndex != 0)) {
                            if (parallelDrawLists) {
                                range.maskedGraphs.emplace_back(output, &object);
                            } else {
                                bindShadowGraph(draw, object);
                            }
                        }
                    }
                    OpticalDrawItem optical{draw, object.tint, object.material, object.materialBegin,
                        object.uvTransform, object.assetSurface, object.assetProjection, object.textureProjection,
                        &object.slotMaterialOverrides, object.dynamicMaterial};
                    optical.assetUnlit = object.assetUnlit;
                    if (object.graphProgram && (object.graphProgram->parameters.empty() || graphParameterIndex)) {
                        PrimitiveDrawData inputs;
                        setGraphInputs(inputs, object, object.materialBegin + static_cast<uint32_t>(object.assetSurface.slot));
                        optical.graph = {object.graphProgram.get(), inputs.graphBaseColor, inputs.graphPbr,
                            inputs.graphEmissive, drawData_.cameraPosition, inputs.graphParameters};
                    }
                    if (parallelDrawLists) {
                        shadowDraws_[output] = draw;
                        opticalDraws_[output] = std::move(optical);
                        ++output;
                    } else {
                        shadowDraws_.push_back(draw);
                        opticalDraws_.push_back(std::move(optical));
                    }
				}
			}
		}
            range.outputEnd = output;
        };
        if (parallelDrawLists) {
            std::array<DrawListRange, 8> ranges{};
            const size_t chunkSize = objectCount / ranges.size();
            const size_t remainder = objectCount % ranges.size();
            const auto& modelNodes = model_.GetNodes();
            size_t objectBegin = 0, outputSize = 0;
            // 各オブジェクトの最大出力数を使い、ワーカーごとに排他的な書き込み範囲を確保する。
            for (size_t index = 0; index < ranges.size(); ++index) {
                auto& range = ranges[index];
                range.objectBegin = objectBegin;
                range.objectEnd = objectBegin + chunkSize + (index < remainder);
                range.outputBegin = outputSize;
                for (size_t objectIndex = range.objectBegin; objectIndex < range.objectEnd; ++objectIndex) {
                    const auto& nodes = objectNodes[objectIndex];
                    for (size_t nodeIndex = nodes.begin; nodeIndex < nodes.end; ++nodeIndex) {
                        outputSize += modelNodes[nodeIndex].meshIndices.size();
                    }
                }
                objectBegin = range.objectEnd;
            }
            shadowDraws_.resize(outputSize);
            opticalDraws_.resize(outputSize);
            // モデル・姿勢は読み取り専用で、変換キャッシュもオブジェクトとノードごとに独立する。
            // 動的材質のコピーで失敗した場合は全ワーカー終了後に呼び出し元へ戻す。
            std::for_each(std::execution::par, ranges.begin(), ranges.end(), [&](DrawListRange& range) {
                try {
                    buildDrawListRange(range);
                } catch (...) {
                    range.failure = std::current_exception();
                }
            });
            size_t output = 0;
            for (const auto& range : ranges) {
                if (range.failure) {
                    std::rethrow_exception(range.failure);
                }
                // PSO キャッシュとマスク定数は、ワーカーの完了後に元の描画順で補う。
                for (const auto& [index, object] : range.maskedGraphs) {
                    auto& shadow = shadowDraws_[index];
                    bindShadowGraph(shadow, *object);
                    opticalDraws_[index].geometry.graphPipeline = shadow.graphPipeline;
                    opticalDraws_[index].geometry.graphConstants = shadow.graphConstants;
                }
                // 無効なメッシュや変換で空いた領域は、元の描画順を保ったまま前方へ詰める。
                if (output == range.outputBegin) {
                    output = range.outputEnd;
                    continue;
                }
                for (size_t source = range.outputBegin; source < range.outputEnd; ++source, ++output) {
                    shadowDraws_[output] = shadowDraws_[source];
                    opticalDraws_[output] = std::move(opticalDraws_[source]);
                }
            }
            shadowDraws_.resize(output);
            opticalDraws_.resize(output);
        } else {
            shadowDraws_.clear();
            opticalDraws_.clear();
            DrawListRange range{0, objectCount};
            buildDrawListRange(range);
        }
		auto radiance = (renderScene_->environment.debugMode == LightingDebugMode::Final || renderScene_->environment.debugMode == LightingDebugMode::Indirect || realtimeGI.enabled || renderScene_->ddgi.enabled)
			? optics_.Render(context, projection, renderScene_->directionalLight, opticalDraws_, opticalMaterials_, ambientIrradiance, drawData_.environment, realtimeGI, bakedData, renderScene_->ddgi)
			: Result<ShaderResourceRef>{ShaderResourceRef{}};
		drawData_.diffuseGIIndex = radiance && realtimeGI.enabled ? optics_.GetDiffuseGlobalIllumination().index : 0;
		drawData_.ddgi=radiance && renderScene_->ddgi.enabled?optics_.GetDDGIDrawData():DDGIDrawData{};
		if(!radiance) {
			NEXUS_LOG_ERROR("Optics", radiance.error().GetMessageText());
			drawData_.opticalRadianceIndex = 0;
		} else
			drawData_.opticalRadianceIndex = radiance->index;
		auto mask = shadows_.Render(context, projection, renderScene_->directionalLight, shadowDraws_,
            cpuOptimization.cacheShadowCbvAddresses);
		if(!mask) {
			NEXUS_LOG_ERROR("Shadow", mask.error().GetMessageText());
			drawData_.shadowMaskIndex = 0;
		} else
			drawData_.shadowMaskIndex = mask->index;
		const auto& light				  = renderScene_->directionalLight;
		drawData_.lightDirectionIntensity = {light.direction[0], light.direction[1], light.direction[2], light.intensity};
		drawData_.lightColor			  = {light.color[0], light.color[1], light.color[2], 0};
        // Entity / Node / Mesh / Submeshの各Drawに独立したCBを割り当てる。
        size_t drawIndex = 0;
        struct TransparentDraw {
            const MeshResource* mesh;
            ConstantBuffer* buffer;
            SubmeshRange submesh;
            float depth;
            GraphicsPipeline* pipeline;
            size_t objectIndex;
            bool exactThumbnailGraph = false;
        };
        const auto countDraw = [&](size_t objectIndex, uint32_t indexCount, bool meshDispatch = false) {
            if (!objectNodes[objectIndex].submitted) {
                objectNodes[objectIndex].submitted = true;
                ++visibilityStatistics_.submitted;
            }
            ++visibilityStatistics_.drawCommands;
            if (meshDispatch) ++visibilityStatistics_.meshDispatches;
            visibilityStatistics_.submittedTriangles += indexCount / 3;
        };
        std::vector<TransparentDraw> transparentDraws;
        const bool keepOpaqueMeshBound = MeshOpaqueRunOverride().value_or(cpuOptimization.reuseOpaqueMeshBindings);
        static const bool countOpaqueMeshBinds = MeshOpaqueRunFlag(L"NEXUS_TEST_COUNT_OPAQUE_MESH_BINDS");
        MeshDispatchBindingRun meshBindingProof(keepOpaqueMeshBound,countOpaqueMeshBinds);
        auto* const opaqueMeshRun = keepOpaqueMeshBound || countOpaqueMeshBinds ? &meshBindingProof : nullptr;
        // This loop owns a single GraphicsContext/list and the one meshPipeline_. Its only
        // interleaved command operations occur in the explicit traditional fallback.
        // EndRun before any future unrelated root/PSO, restore, callback or context/native call.
		// Rendererは描画意図だけを記述し、Native Command List操作はGraphicsContextへ委譲する。
		context.SetGraphicsPipeline(pipeline_);
		GraphicsPipeline* activePipeline = &pipeline_;
		bool meshPipelineBound = false; //< Mesh -> Traditional の切替時だけ PSO を復元する
        selectionDraws_.clear();
		context.SetPrimitiveTopology(PrimitiveTopology::TriangleList);
		for(size_t objectIndex = 0; objectIndex < objectCount; ++objectIndex) {
            // 編集カメラに映らない物体だけを前処理で省く。距離判定で赤/緑の対象を欠落させない。
            // Forward限定のため、影の受け手・投影物や光学パスへの入力は通常どおり。
            const auto& objectNode = objectNodes[objectIndex];
            const bool rejectForward = meshletDebugFrame.gameViewProjection
                ? visibilitySettings_.frustum && cameraFrustum.IsOutside(objectNode.worldBounds)
                : objectNode.reject != RenderRejectReason::Visible;
            if (rejectForward) {
                continue;
            }
            const auto* objectPose = objectPoses[objectIndex];
            const auto& nodeTransforms = objectPose->GetNodeWorldTransforms();
			const Matrix4x4 instanceWorld = renderScene_->primitives[objectIndex].worldMatrix;
            const auto& nodes = objectNodes[objectIndex];
            for (auto nodeIndex = nodes.begin; nodeIndex < nodes.end; ++nodeIndex) {
				const ModelNode& node = model_.GetNodes()[nodeIndex];
				if(node.meshIndices.empty()) continue;
				const uint32_t skinIndex = model_.GetMeshSkinIndex(node.meshIndices.front());
				const bool	   hasSkin	 = skinIndex != MeshAssetData::kNoSkin;
				// Skin PaletteはModel空間まで変換済み。Skinned meshへnode行列を重ねて二重変換しない。

                auto* rigidSlot = reuseRigid && !hasSkin && !renderScene_->primitives[objectIndex].animation
                    ? &nodeTransformsScratch[nodes.deformationOffset + nodeIndex - nodes.begin] : nullptr;
                const Matrix4x4 world = hasSkin ? instanceWorld : rigidSlot
                    ? rigidSlot->World(nodeTransforms[nodeIndex], instanceWorld)
                    : Multiply(nodeTransforms[nodeIndex], instanceWorld);
				// Sceneから抽出されたCameraのViewProjectionを使用し、RendererにCamera設定を持たせない。
				drawData_.worldViewProjection = Multiply(world, projection);
                const MeshCullingPlanes* planes = nullptr;
                if (!preparedMeshPlanes.empty()) {
                    const auto& prepared = preparedMeshPlanes[nodes.deformationOffset + nodeIndex - nodes.begin];
                    if (prepared) {
                        planes = &*prepared;
                    }
                }
                const MeshCullingView meshCullingView{meshletDebugFrame.gameViewProjection
                    ? Multiply(world, *meshletDebugFrame.gameViewProjection) : drawData_.worldViewProjection, planes};
				drawData_.world = world;

                const auto inverseWorld = rigidSlot ? rigidSlot->Inverse(nodeTransforms[nodeIndex], instanceWorld)
                    : TryInverse(world);
				if(!inverseWorld) continue;
				drawData_.worldInverseTranspose = Transpose(*inverseWorld);
				drawData_.skinningEnabled		= hasSkin ? 1U : 0U;

				for(const uint32_t meshIndex : node.meshIndices) {
					const MeshResource* mesh = model_.GetMesh(meshIndex);
					if(mesh == nullptr) continue;
                    drawData_.deformation = mesh->GetDeformation();
                    const auto& poseData = deformation[nodes.deformationOffset + nodeIndex - nodes.begin];
                    drawData_.deformation.poseBuffer = poseData.poseBuffer;
                    drawData_.deformation.jointCount = poseData.jointCount;
                    drawData_.deformation.weightOffset = poseData.weightOffset;
                    drawData_.deformation.weightCount = poseData.weightCount;
					bool inputAssemblerBound = false;
					const auto& object = renderScene_->primitives[objectIndex];
					drawData_.bakedLighting = bakedLighting_.GetDrawData(bakedSettings,
                        object.lightingId ? object.lightingId : object.sourceObject.value,static_cast<uint32_t>(nodeIndex),meshIndex,world,object.staticLighting && !hasSkin && !drawData_.deformation.targetCount);
					for(std::size_t submeshIndex = 0; submeshIndex < mesh->GetSubmeshes().size(); ++submeshIndex) {
						const SubmeshRange& submesh = mesh->GetSubmeshes()[submeshIndex];
						if(submesh.materialSlot >= materialResources_.size() ||
						   submesh.materialSlot >= model_.GetMaterials().size()) continue;
						const MaterialGpuResource& gpuMaterial = materialResources_[submesh.materialSlot];
						const ModelMaterial&	   material	   = model_.GetMaterials()[submesh.materialSlot];
						drawData_.textureIndex				   = gpuMaterial.textureRef.index;
                        const bool assetSlot = object.assetSurface.AppliesTo(submesh.materialSlot, object.materialBegin);
                        const ResolvedMaterialAsset* part = nullptr;
                        if (object.resolvedSubmeshes) {
                            const auto found = object.resolvedSubmeshes->find(submesh.materialSlot - object.materialBegin);
                            if (found != object.resolvedSubmeshes->end()) {
                                part = &found->second;
                            }
                        }
                        const bool blended = part ? part->alphaBlend : assetSlot && object.assetAlphaBlend;
                        const bool unlit = part ? part->unlit : assetSlot && object.assetUnlit;
                        drawData_.padding = part ? part->alphaCutoff : assetSlot ? object.assetAlphaCutoff : material.alphaCutoff;
                        drawData_.opticalPadding = {unlit ? 1U : 0U, blended ? 1U : 0U};
						drawData_.samplerIndex				   = gpuMaterial.samplerRef.index;
						drawData_.normalTextureIndex = gpuMaterial.normalRef.index;
						drawData_.normalSamplerIndex = gpuMaterial.normalSamplerRef.index;
						drawData_.metallicRoughnessTextureIndex = gpuMaterial.metallicRoughnessRef.index;
						drawData_.metallicRoughnessSamplerIndex = gpuMaterial.metallicRoughnessSamplerRef.index;
						drawData_.uvTransform = object.uvTransform;
                        drawData_.textureProjection = assetSlot && object.assetProjection[0] > 0 ?
                            object.assetProjection : object.textureProjection;
                        if (part && object.textureProjection[0] <= 0) {
                            drawData_.textureProjection = {part->worldTileSize, part->projectionSharpness,
                                part->objectAligned ? 1.f : 0.f, 0};
                        }
                        drawData_.pbrParameters = {material.metallicFactor, material.roughnessFactor, material.normalScale, 0};
						drawData_.emissiveOcclusion = {material.emissiveFactor[0], material.emissiveFactor[1], material.emissiveFactor[2], material.occlusionStrength};
						drawData_.extraMaps = {gpuMaterial.emissiveRef.index, gpuMaterial.emissiveSamplerRef.index, gpuMaterial.occlusionRef.index, gpuMaterial.occlusionSamplerRef.index};
						drawData_.tint						   = material.baseColorFactor;
                        // 値だけを既存Frame CBへ渡す。Slider操作でモデル再UploadやDescriptor再生成を行わない。
                        if (object.assetSurface.AppliesTo(submesh.materialSlot, object.materialBegin)) {
                            object.assetSurface.Apply(drawData_.tint, drawData_.pbrParameters, drawData_.emissiveOcclusion);
                        }
                        if(object.material.AppliesTo(submesh.materialSlot, object.materialBegin))
                            object.material.Apply(drawData_.tint, drawData_.pbrParameters, drawData_.emissiveOcclusion);
                        const auto slotOverride = object.slotMaterialOverrides.find(submesh.materialSlot - object.materialBegin);
                        if (slotOverride != object.slotMaterialOverrides.end()) {
                            slotOverride->second.Apply(drawData_.tint, drawData_.pbrParameters, drawData_.emissiveOcclusion);
                        }
                        if (object.dynamicMaterial && submesh.materialSlot == object.materialBegin + static_cast<uint32_t>(object.assetSurface.slot)) {
                            object.dynamicMaterial->Apply(drawData_.tint, drawData_.pbrParameters, drawData_.emissiveOcclusion);
                        }
                        drawData_.pbrParameters[3] = static_cast<float>(material.textureChannels);
						if(renderScene_ != nullptr) {
							for(size_t channel = 0; channel < 4; ++channel) drawData_.tint[channel] *= renderScene_->primitives[objectIndex].tint[channel];
						}

                        GraphPipelines* graph = nullptr;
                        const auto* program = part ? part->graphProgram.get() : assetSlot ? object.graphProgram.get() : nullptr;
                        if (program && (program->parameters.empty() || graphParameterIndex != 0)) {
                            setGraphInputs(drawData_, object, submesh.materialSlot, part ? program : nullptr);
                            graph = frameGraphPipeline(*program, drawData_.graphParameters[3] != 0);
                        }
                        bool exactThumbnailGraph = false;
                        if (graphValidation && program && thumbnailGraphProgram_.get() == program) {
                            // FindMaterialGraphPipeline may deliberately draw an older fallback PSO.
                            // A gallery image is valid only with the exact current program.
                            const bool dynamic = drawData_.graphParameters[3] != 0;
                            const auto& source = dynamic ? program->dynamicSwitchSource : program->pixelSource;
                            const bool cooked = !(dynamic ? program->cookedDynamicSwitch : program->cookedPixel).empty();
                            const auto key = std::pair{cooked, source};
                            const auto exact = materialGraphPipelines_.find(key);
                            exactThumbnailGraph = graph && exact != materialGraphPipelines_.end() &&
                                exact->second.get() == graph;
                            if (!exactThumbnailGraph) {
                                const auto failed = graphFailures_.find(key);
                                if ((failed != graphFailures_.end() && failed->second > std::chrono::steady_clock::now()) ||
                                    (!program->parameters.empty() && graphParameterIndex == 0)) {
                                    graphValidation->NoteFailure();
                                }
                            }
                        }

                        const auto        drawDataBytes = std::as_bytes(std::span(&drawData_, 1));
						if(drawIndex == drawBuffers_.size()) {
                            auto buffer = std::make_unique<ConstantBuffer>();
                            auto created = resources_->CreateConstantBuffer(*buffer, sizeof(PrimitiveDrawData));
                            if(!created) { NEXUS_LOG_ERROR("Graphics", created.error().GetMessageText()); return; }
                            drawBuffers_.push_back(std::move(buffer));
                        }
                        ConstantBuffer& drawBuffer = *drawBuffers_[drawIndex++];
						auto			writeResult	  = drawBuffer.Write(frameIndex,
																		 {reinterpret_cast<const uint8_t*>(drawDataBytes.data()), drawDataBytes.size()});
						if(!writeResult) {
							NEXUS_LOG_ERROR("Graphics", writeResult.error().GetMessageText());
							continue;
						}
                        // 輪郭マスクだけを選択範囲へ絞り、他の面の通常描画は維持する。
                        const bool selected = object.selected && (!object.selectedSubmesh ||
                            *object.selectedSubmesh == SubmeshKey{meshIndex - object.meshBegin, static_cast<uint32_t>(submeshIndex)});
                        if (selected && graph && drawData_.padding >= 0) {
                            // 同じGraph PSとUVで選択マスクのAlpha Clipを評価する。
                            if (drawIndex == drawBuffers_.size()) {
                                auto buffer = std::make_unique<ConstantBuffer>();
                                auto created = resources_->CreateConstantBuffer(*buffer, sizeof(PrimitiveDrawData));
                                if (!created) { NEXUS_LOG_ERROR("Graphics", created.error().GetMessageText()); return; }
                                drawBuffers_.push_back(std::move(buffer));
                            }
                            auto& maskBuffer = *drawBuffers_[drawIndex++];
                            auto maskData = drawData_;
                            maskData.graphPbr[2] = 1;
                            const auto bytes = std::as_bytes(std::span(&maskData, 1));
                            const auto written = maskBuffer.Write(frameIndex,
                                {reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
                            if (written) {
                                selectionDraws_.push_back({mesh, &maskBuffer, submesh, &graph->selection});
                            } else {
                                NEXUS_LOG_ERROR("Graphics", written.error().GetMessageText());
                            }
                        } else if (selected) {
                            selectionDraws_.push_back({mesh, &drawBuffer, submesh});
                        }
                        if (blended) {
                            // 深度書込みは不透明パスで完了させ、透明DrawはView空間の奥から合成する。
                            const auto view = Multiply(world, renderScene_->camera->viewMatrix);
                            transparentDraws.push_back({mesh, &drawBuffer, submesh, view.At(3, 2),
                                graph ? &graph->blend : &transparentPipeline_, objectIndex, exactThumbnailGraph});
                            continue;
                        }
						////////////////////////////////////////////////////////////////////////////////
						// 上位 Renderer は DispatchMesh API を知らず、描画意図だけを Context へ渡す。
						// 同じ独立 Frame CB を Material/Camera 入力に使用し、追加の毎Frame Resource を作らない。
						////////////////////////////////////////////////////////////////////////////////
                        if(!graph && !hasSkin && drawData_.deformation.targetCount == 0 && meshIndex < meshletResources_.size() && meshletResources_[meshIndex] &&
						   context.DispatchMeshletsInOpaqueRun(meshPipeline_, *meshletResources_[meshIndex], *mesh, drawBuffer,
						       meshCullingView, static_cast<uint32_t>(submeshIndex), meshletDebugFrame.dispatchSettings, opaqueMeshRun)) {
							meshPipelineBound = true;
                            countDraw(objectIndex, submesh.indexCount, true);
						} else {
						// Mesh draw の後は従来 Root Signature / PSO を復元してから Table を設定する。
                        meshBindingProof.EndRun(); // also covers skipped/failed MS, graph and descriptor failure
						auto* selectedPipeline = graph ? &graph->opaque : &pipeline_;
                        if (meshPipelineBound || activePipeline != selectedPipeline) {
                            context.SetGraphicsPipeline(*selectedPipeline);
                            activePipeline = selectedPipeline;
                            meshPipelineBound = false;
                        }
                        // Mesh Shader は SRV から直接読み取る。通常描画に切り替えたときだけ
                        // このメッシュの頂点・インデックスを IA に設定し、後続サブメッシュと共有する。
                        if (!inputAssemblerBound) {
                            context.SetMesh(*mesh);
                            inputAssemblerBound = true;
                        }
                        auto descriptorResult = context.SetGraphicsConstantBufferTable(*selectedPipeline, drawBuffer);
						if(!descriptorResult) {
							NEXUS_LOG_ERROR("Graphics", descriptorResult.error().GetMessageText());
							continue;
						}
						context.DrawIndexed(
							submesh.indexCount, 1, submesh.firstIndex, submesh.vertexOffset, 0);
                        countDraw(objectIndex, submesh.indexCount);
                        if (exactThumbnailGraph) {
                            graphValidation->NoteExactDraw();
                        }
                        }

					}
				}
			}
		}
        meshBindingProof.EndRun(); // no state pass-through to grid, blend, selection, callback or next context
        if (countOpaqueMeshBinds)
            std::printf("MESH_BIND_PAIRS frame=%u enabled=%u subdraw=%u roots=%u psos=%u dispatch=%u\n",
                frameIndex, unsigned(keepOpaqueMeshBound), meshBindingProof.successfulSubdraws,
                meshBindingProof.rootSets, meshBindingProof.psoSets, meshBindingProof.dispatchCalls);
        if(renderScene_->grid.enabled) {
            auto grid = grid_.Render(context, projection,
                {cameraWorld->At(3, 0), cameraWorld->At(3, 1), cameraWorld->At(3, 2)}, renderScene_->grid);
            if(!grid) NEXUS_LOG_ERROR("Grid", grid.error().GetMessageText());
        }
        if (!transparentDraws.empty()) {
            std::ranges::stable_sort(transparentDraws, std::greater{}, &TransparentDraw::depth);
            context.SetGraphicsPipeline(transparentPipeline_);
            context.SetPrimitiveTopology(PrimitiveTopology::TriangleList);
            for (const auto& draw : transparentDraws) {
                context.SetMesh(*draw.mesh);
                context.SetGraphicsPipeline(*draw.pipeline);
                const auto bound = context.SetGraphicsConstantBufferTable(*draw.pipeline, *draw.buffer);
                if (!bound) {
                    NEXUS_LOG_ERROR("Graphics", bound.error().GetMessageText());
                    continue;
                }
                context.DrawIndexed(draw.submesh.indexCount, 1, draw.submesh.firstIndex, draw.submesh.vertexOffset, 0);
                countDraw(draw.objectIndex, draw.submesh.indexCount);
                if (draw.exactThumbnailGraph && graphValidation) {
                    graphValidation->NoteExactDraw();
                }
            }
        }
        auto outlined = selectionOutline_.Render(context, selectionDraws_);
        if(!outlined) NEXUS_LOG_ERROR("Selection", outlined.error().GetMessageText());
        // Skinと描画が共有した姿勢を使い、診断表示のための再評価を避ける。
        std::vector<DebugDrawLine> previewLines;
        std::span<const DebugDrawLine> lines = renderScene_->debugLines;
        if(skeletonPreview_) {
            previewLines.assign(lines.begin(), lines.end());
            for(size_t index = 0; index < objectCount; ++index) {
                const auto& object = renderScene_->primitives[index];
                const auto& transforms = objectPoses[index]->GetNodeWorldTransforms();
                for(const auto& skin : modelAsset_->skins) {
                    for(const auto joint : skin.joints) {
                        if(joint < object.nodeBegin || joint >= object.nodeEnd || joint >= transforms.size() ||
                            joint >= modelAsset_->nodes.size() || previewLines.size() >= 4096) {
                            continue;
                        }
                        const auto parent = modelAsset_->nodes[joint].parentIndex;
                        if(parent < object.nodeBegin || parent >= object.nodeEnd || parent >= transforms.size()) {
                            continue;
                        }
                        const auto from = Multiply(transforms[parent], object.worldMatrix);
                        const auto to = Multiply(transforms[joint], object.worldMatrix);
                        previewLines.push_back({{from.At(3, 0), from.At(3, 1), from.At(3, 2)},
                            {to.At(3, 0), to.At(3, 1), to.At(3, 2)}, {1.0f, .65f, .2f, 1.0f}, false});
                    }
                }
            }
            lines = previewLines;
        }
        if (visibilitySettings_.showBounds) {
            if (!skeletonPreview_) previewLines.assign(lines.begin(), lines.end());
            for (const auto& object : objectNodes) {
                const auto& bounds = object.worldBounds;
                if (!bounds.IsValid() || previewLines.size() + 12 > 16384) continue;
                const std::array<float, 4> color = object.reject == RenderRejectReason::Frustum ?
                    std::array<float, 4>{1, .1f, .15f, 1} : object.reject == RenderRejectReason::Distance ?
                    std::array<float, 4>{1, .6f, .05f, 1} : std::array<float, 4>{.1f, 1, .2f, 1};
                const auto corner = [&](size_t n) -> std::array<float, 3> {
                    return {static_cast<float>((n & 1) ? bounds.max[0] : bounds.min[0]),
                            static_cast<float>((n & 2) ? bounds.max[1] : bounds.min[1]),
                            static_cast<float>((n & 4) ? bounds.max[2] : bounds.min[2])};
                };
                for (size_t i = 0; i < 8; ++i)
                    for (size_t bit : {1u, 2u, 4u})
                        if (!(i & bit)) previewLines.push_back({corner(i), corner(i | bit), color, false});
            }
            lines = previewLines;
        }
        auto debug = debugDraw_.Render(context, projection, lines);
        if(!debug) {
            NEXUS_LOG_ERROR("DebugDraw", debug.error().GetMessageText());
        }
	}

} // namespace NexusEngine
