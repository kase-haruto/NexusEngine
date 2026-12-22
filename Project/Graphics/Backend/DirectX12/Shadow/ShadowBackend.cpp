#include "ShadowBackend.h"
#include "Graphics/Material/PrimitiveDrawData.h"
#include "Graphics/Model/ModelAnimation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <execution>
#include <optional>
#include <utility>
#include <string>
#include <string_view>

#include "Foundation/Logging/Logger.h"
#include "Graphics/Core/CommandQueue.h"
#include "Graphics/Descriptor/BindlessDescriptorTable.h"
#include "Graphics/Descriptor/DescriptorManager.h"
#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Renderer/GraphicsContext.h"
#include "Graphics/Renderer/GraphicsResourceFactory.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Shader/Shader.h"

namespace NexusEngine {
    void ShadowBackend::ResetGeometry() noexcept {
        instanceGroups_.clear();
        if (rayTracing_) {
            rayTracing_->ResetGeometry();
        }
    }

    void ShadowBackend::RetainGeometry(std::span<const uint64_t> generations) {
        // モデル交換で Mesh オブジェクトの寿命が切り替わるため、旧アドレスを持ち越さない。
        instanceGroups_.clear();
        if (rayTracing_) {
            rayTracing_->RetainGeometry(generations);
        }
    }
	namespace {
		constexpr int32_t kShadowFailure = 60;
        constexpr size_t kShadowInstanceCount = 128; // DepthInstanced.VS.hlsl の配列長
        constexpr size_t kShadowInstanceBytes = kShadowInstanceCount * sizeof(Matrix4x4);

        bool ShadowInstancingEnabled() noexcept {
            wchar_t token[2]{};
            return GetEnvironmentVariableW(L"NEXUS_TEST_SHADOW_INSTANCING", token, 2) != 1 || token[0] != L'0';
        }

        std::optional<bool> CachedShadowCbvOverride() noexcept {
            static const auto value = []() noexcept -> std::optional<bool> {
                wchar_t token[2]{};
                if (GetEnvironmentVariableW(L"NEXUS_TEST_SHADOW_CACHED_CBV_VA", token, 2) == 1 &&
                    (token[0] == L'0' || token[0] == L'1')) return token[0] == L'1';
                return std::nullopt;
            }();
            return value;
        }
		void LogRayTracingError(const Error& error) {
			NEXUS_LOG_ERROR("RayTracing", error.GetMessageText() + " [code=" + std::to_string(error.GetCode()) +
				", native=" + std::to_string(error.GetNativeCode()) + "]");
		}
		Matrix4x4 MakeLightMatrix(const DirectionalLightData& light, const Matrix4x4& inverseVp, float extent, uint32_t resolution) {
			// Fit a configurable orthographic volume around the camera frustum's center.
			// Directional lights have no position, so only the camera anchor and ray direction matter.
			Vector3 center;
			float w = inverseVp.At(3, 3) + 0.5f * inverseVp.At(2, 3);
			if(std::abs(w) > 1.0e-8f) {
				center = { (inverseVp.At(3, 0) + 0.5f * inverseVp.At(2, 0)) / w,
					(inverseVp.At(3, 1) + 0.5f * inverseVp.At(2, 1)) / w,
					(inverseVp.At(3, 2) + 0.5f * inverseVp.At(2, 2)) / w };
			}
			const Vector3 towardsLight { light.direction[0], light.direction[1], light.direction[2] };
			const Vector3 forward = towardsLight.Normalized() * -1.0f;
			const Vector3 up = std::abs(forward.y) > 0.99f ? Vector3::Right() : Vector3::Up();
			const Vector3 right = Vector3::Cross(up, forward).Normalized();
			const Vector3 correctedUp = Vector3::Cross(forward, right);
			const Vector3 eye = center - forward * extent;
			Matrix4x4 view;
			for(size_t row = 0; row < 3; ++row) {
				const float x[3] { right.x, right.y, right.z };
				const float y[3] { correctedUp.x, correctedUp.y, correctedUp.z };
				const float z[3] { forward.x, forward.y, forward.z };
				view.At(row, 0) = x[row]; view.At(row, 1) = y[row]; view.At(row, 2) = z[row];
			}
			// Anchor the light-space XY grid to world-space texels. Sub-texel camera
			// motion must not re-rasterize every stationary caster at a different phase.
			const float texelSize = 2.0f * extent / static_cast<float>(resolution);
			view.At(3, 0) = -std::round(Vector3::Dot(eye, right) / texelSize) * texelSize;
			view.At(3, 1) = -std::round(Vector3::Dot(eye, correctedUp) / texelSize) * texelSize;
			view.At(3, 2) = -Vector3::Dot(eye, forward);
			Matrix4x4 projection;
			projection.At(0, 0) = 1.0f / extent;
			projection.At(1, 1) = 1.0f / extent;
			projection.At(2, 2) = 1.0f / (2.0f * extent);
			return Multiply(view, projection);
		}
	}

	Result<std::vector<uint8_t>> ShadowBackend::Compile(const wchar_t* relativePath, const wchar_t* entry, const wchar_t* profile) {
		const auto stage = profile[0] == L'l' ? ShaderStage::RayTracingLibrary :
			(profile[0] == L'c' ? ShaderStage::Compute : (profile[0] == L'p' ? ShaderStage::Pixel : ShaderStage::Vertex));
		Shader shader;
		auto result = shader.Initialize({ shaderDirectory_ / relativePath, entry, profile }, stage);
		if(!result) return std::unexpected(std::move(result.error()));
		// The small fixed Shadow root contract is Backend-only, but it is still verified
		// against central Shader reflection so a shader edit cannot silently change registers.
        const bool alphaLibrary = stage == ShaderStage::RayTracingLibrary &&
            std::wstring_view(relativePath) == L"RayTracing/ShadowAlpha.hlsl";
        const bool instancedDepth = stage == ShaderStage::Vertex &&
            std::wstring_view(relativePath) == L"Shadow/DepthInstanced.VS.hlsl";
        uint32_t alphaBindings = 0;
        bool instanceConstantsFound = false;
		for(const auto& binding : shader.GetMetadata().resources) {
            const bool constantSizeValid = instancedDepth ?
                binding.name == "ShadowInstanceConstants" && binding.constantBufferSize == kShadowInstanceBytes :
                binding.constantBufferSize <= sizeof(ShadowGpuConstants);
            const bool constant = binding.type == ShaderResourceType::ConstantBuffer && binding.bindPoint == 0 &&
                constantSizeValid;
            instanceConstantsFound |= instancedDepth && constant;
			const bool acceleration = binding.type == ShaderResourceType::AccelerationStructure && binding.bindPoint == 0;
            uint32_t alphaBinding = 0;
            if (alphaLibrary) {
                if (binding.type == ShaderResourceType::ConstantBuffer && binding.bindPoint == 1 &&
                    binding.name == "ShadowAlphaConstants" && binding.constantBufferSize == kShadowAlphaHitConstantsBytes)
                    alphaBinding = 1;
                else if (binding.type == ShaderResourceType::ByteAddressBuffer && binding.bindPoint == 1 &&
                    binding.name == "shadowAlphaVertices")
                    alphaBinding = 2;
                else if (binding.type == ShaderResourceType::ByteAddressBuffer && binding.bindPoint == 2 &&
                    binding.name == "shadowAlphaIndices")
                    alphaBinding = 4;
            }
			if((instancedDepth ? !constant : !constant && !acceleration && !alphaBinding) || binding.registerSpace != 0 || binding.bindCount != 1) {
				return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Shadow shader reflection does not match the Backend root binding contract."));
			}
            alphaBindings |= alphaBinding;
		}
        if (instancedDepth && !instanceConstantsFound) {
            return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Shadow instance matrix buffer is missing."));
        }
        if (alphaLibrary && alphaBindings != 7)
            return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "DXR alpha library is missing a required local root binding."));
		const auto bytecode = shader.GetBytecode();
		return std::vector<uint8_t>(bytecode.begin(), bytecode.end());
	}

	Result<void> ShadowBackend::Initialize(void* nativeDevice, CommandQueue* nativeQueue,
		DescriptorManager* descriptorManager, BindlessDescriptorTable* bindlessTable,
		GraphicsResourceFactory* factory, uint32_t frameCount, GraphicsCapabilities caps,
		const std::filesystem::path& shaders) {
		if(!nativeDevice || !nativeQueue || !descriptorManager || !bindlessTable || !factory || frameCount == 0) {
			return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Shadow backend dependencies are missing."));
		}
		device = static_cast<ID3D12Device*>(nativeDevice); queue = nativeQueue; descriptors = descriptorManager;
		bindless = bindlessTable; resources = factory; framesInFlight = frameCount;
		capabilities = caps; shaderDirectory_ = shaders;
		// Root CBV avoids allocating a Descriptor per shadow Draw. Two root parameters are
		// common to all techniques: b0 constants and t0 TLAS (unused by map/raster).
		// Direct Heap Indexing addresses SRV/UAV resources from the existing shared heap.
		D3D12_ROOT_PARAMETER1 parameters[2] {};
		parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		parameters[0].Descriptor.ShaderRegister = 0;
		parameters[0].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
		parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
		parameters[1].Descriptor.ShaderRegister = 0;
		parameters[1].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
		parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		D3D12_VERSIONED_ROOT_SIGNATURE_DESC signature {};
		signature.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		signature.Desc_1_1.NumParameters = 2;
		signature.Desc_1_1.pParameters = parameters;
		signature.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
			D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED |
            D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;
		Microsoft::WRL::ComPtr<ID3DBlob> serialized, errors;
		HRESULT nativeResult = D3D12SerializeVersionedRootSignature(&signature, &serialized, &errors);
		if(FAILED(nativeResult)) return std::unexpected(MakeDirectXError(kShadowFailure, nativeResult, "Shadow root signature serialization failed."));
		nativeResult = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&root));
		if(FAILED(nativeResult)) return std::unexpected(MakeDirectXError(kShadowFailure, nativeResult, "Shadow root signature creation failed."));
		auto shader = Compile(L"Shadow/Depth.VS.hlsl", L"main", L"vs_6_6");
		if(!shader) return std::unexpected(std::move(shader.error()));
        auto alphaShader = Compile(L"Shadow/DepthMask.PS.hlsl", L"main", L"ps_6_6");
        if (!alphaShader) {
            return std::unexpected(alphaShader.error());
        }
		// 共有頂点レイアウトからAlpha Clipに必要な属性も渡す。
		const D3D12_INPUT_ELEMENT_DESC layout[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ModelVertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(ModelVertex, jointIndices), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(ModelVertex, jointWeights), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(ModelVertex, normal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(ModelVertex, texcoord), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(ModelVertex, color), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 }
		};
		D3D12_GRAPHICS_PIPELINE_STATE_DESC desc {};
		desc.pRootSignature = root.Get(); desc.VS = { shader->data(), shader->size() };
		desc.InputLayout = { layout, static_cast<UINT>(std::size(layout)) }; desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		desc.SampleMask = UINT_MAX; desc.SampleDesc.Count = 1; desc.DSVFormat = DXGI_FORMAT_D32_FLOAT;
		desc.RasterizerState = { D3D12_FILL_MODE_SOLID, D3D12_CULL_MODE_BACK, FALSE, 0, 0, 0, TRUE, FALSE, FALSE, 0, D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF };
		for(auto& blend : desc.BlendState.RenderTarget) {
			blend.SrcBlend = D3D12_BLEND_ONE; blend.DestBlend = D3D12_BLEND_ZERO; blend.BlendOp = D3D12_BLEND_OP_ADD;
			blend.SrcBlendAlpha = D3D12_BLEND_ONE; blend.DestBlendAlpha = D3D12_BLEND_ZERO; blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
			blend.LogicOp = D3D12_LOGIC_OP_NOOP; blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
		}
		desc.DepthStencilState.DepthEnable = TRUE; desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
		desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
		nativeResult = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&depthPipeline_));
		if(FAILED(nativeResult)) return std::unexpected(MakeDirectXError(kShadowFailure, nativeResult, "Shadow depth PSO creation failed."));
        desc.PS = {alphaShader->data(), alphaShader->size()};
        nativeResult = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&maskedDepthPipeline_));
        if (FAILED(nativeResult)) {
            return std::unexpected(MakeDirectXError(kShadowFailure, nativeResult, "Masked shadow depth PSO creation failed."));
        }
        if (capabilities.SupportsRayTracing()) {
            desc.PS = {};
            desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
            nativeResult = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&rayDepthPipeline_));
            if (FAILED(nativeResult)) {
                NEXUS_LOG_WARNING("Shadow", "Reversed-Z receiver pipeline unavailable; using ShadowMap.");
                rtFailed_ = true;
            } else {
                desc.PS = {alphaShader->data(), alphaShader->size()};
                nativeResult = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&rayMaskedDepthPipeline_));
                if (FAILED(nativeResult))
                    NEXUS_LOG_WARNING("Shadow", "Reversed-Z masked receiver pipeline unavailable; using ShadowMap for cutouts.");
            }
        }
        // オプションの VS が配置されていない場合も、通常の Depth PSO で描画できる。
        if (ShadowInstancingEnabled()) {
            const auto instancedShader = Compile(L"Shadow/DepthInstanced.VS.hlsl", L"main", L"vs_6_6");
            if (instancedShader) {
                desc.VS = {instancedShader->data(), instancedShader->size()};
                desc.PS = {};
                desc.InputLayout = {layout, 1}; // POSITION の入力形式は従来の VS と同じ
                desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
                if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&instancedDepthPipeline_)))) {
                    NEXUS_LOG_WARNING("Shadow", "Instanced shadow depth pipeline unavailable.");
                }
                if (rayDepthPipeline_) {
                    desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
                    if (FAILED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&rayInstancedDepthPipeline_)))) {
                        NEXUS_LOG_WARNING("Shadow", "Instanced reversed-Z receiver depth pipeline unavailable.");
                    }
                }
            } else {
                NEXUS_LOG_WARNING("Shadow", instancedShader.error().GetMessageText());
            }
        }
		map_ = std::make_unique<ShadowMapTechnique>();
		return map_->Initialize(*this);
	}

	Result<void> ShadowBackend::CreateTexture(ShadowTexture& texture, const uint32_t width, const uint32_t height, const bool depth, const float clearDepth) {
		D3D12_HEAP_PROPERTIES heap {}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		D3D12_RESOURCE_DESC desc {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; desc.Width = width; desc.Height = height;
		desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.SampleDesc.Count = 1;
		desc.Format = depth ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_R32_FLOAT;
		desc.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		D3D12_CLEAR_VALUE clear {}; clear.Format = DXGI_FORMAT_D32_FLOAT; clear.DepthStencil.Depth = clearDepth;
		texture.state = depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
		const HRESULT result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			texture.state, depth ? &clear : nullptr, IID_PPV_ARGS(&texture.resource));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kShadowFailure, result, "Shadow texture allocation failed."));
		D3D12_SHADER_RESOURCE_VIEW_DESC srv {};
		srv.Format = DXGI_FORMAT_R32_FLOAT; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = 1;
		auto view = bindless->CreateShaderResourceView(texture.resource.Get(), srv);
		if(!view) return std::unexpected(std::move(view.error()));
		texture.srv = *view;
		if(depth) {
			auto allocation = descriptors->DepthStencils().Allocate();
			if(!allocation) return std::unexpected(std::move(allocation.error()));
			texture.dsv = *allocation;
			D3D12_DEPTH_STENCIL_VIEW_DESC dsv {}; dsv.Format = DXGI_FORMAT_D32_FLOAT;
			dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
			device->CreateDepthStencilView(texture.resource.Get(), &dsv, descriptors->DepthStencils().GetCpuHandle(texture.dsv));
		} else {
			D3D12_UNORDERED_ACCESS_VIEW_DESC uav {}; uav.Format = DXGI_FORMAT_R32_FLOAT;
			uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
			auto allocation = bindless->CreateUnorderedAccessView(texture.resource.Get(), nullptr, uav);
			if(!allocation) return std::unexpected(std::move(allocation.error()));
			texture.uav = *allocation;
		}
		texture.width = width; texture.height = height;
		return {};
	}
	void ShadowBackend::ReleaseTexture(ShadowTexture& texture) noexcept {
		// Caller guarantees GPU idle. Retire through the existing generation-aware path,
		// even though this Fence is already completed, to avoid bypassing allocator bookkeeping.
		if(bindless && queue) {
			for(auto reference : { texture.srv, texture.uav }) {
				if(!reference.IsValid()) continue;
				auto result = bindless->Retire(reference, queue->GetCompletedFenceValue());
				if(!result) NEXUS_LOG_ERROR("Shadow", result.error().GetMessageText());
			}
			bindless->CollectGarbage(queue->GetCompletedFenceValue());
		}
		if(descriptors && texture.dsv.count != 0) {
			auto result = descriptors->DepthStencils().Free(texture.dsv);
			if(!result) NEXUS_LOG_ERROR("Shadow", result.error().GetMessageText());
		}
		texture = {};
	}
	void ShadowBackend::Transition(ID3D12GraphicsCommandList* commands, ShadowTexture& texture, D3D12_RESOURCE_STATES state) {
		if(texture.state == state) return;
		D3D12_RESOURCE_BARRIER barrier {};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = texture.resource.Get();
		barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
		barrier.Transition.StateBefore = texture.state; barrier.Transition.StateAfter = state;
		commands->ResourceBarrier(1, &barrier);
		texture.state = state;
	}
	Result<uint64_t> ShadowBackend::WriteConstants(const uint32_t frame, const ShadowGpuConstants& constants) {
		if(constantCursor_ == constants_.size()) {
			auto buffer = std::make_unique<ConstantBuffer>();
			auto result = resources->CreateConstantBuffer(*buffer, sizeof(ShadowGpuConstants));
			if(!result) return std::unexpected(std::move(result.error()));
			ShadowConstantSlot slot;
			slot.buffer = std::move(buffer);
			constants_.push_back(std::move(slot));
		}
		auto& slot = constants_[constantCursor_++];
		auto result = slot.buffer->Write(frame, { reinterpret_cast<const uint8_t*>(&constants), sizeof(constants) });
		if(!result) return std::unexpected(std::move(result.error()));
		if(!cacheCbvAddressesThisRecording_) return slot.buffer->GetGpuAddress(frame);

		// Write validated the actual slice. Initialize CPU-only address metadata on a live enable
		// even for slots allocated while disabled; do not replace the underlying GPU resource.
		if(slot.baseAddress == 0) {
			const auto baseAddress = slot.buffer->GetGpuAddress(0);
			const auto sliceStride = slot.buffer->GetAlignedSliceSize();
			if(baseAddress == 0 || baseAddress % ConstantBuffer::kDataAlignment != 0 ||
				sliceStride == 0 || sliceStride % ConstantBuffer::kDataAlignment != 0) {
				return slot.buffer->GetGpuAddress(frame);
			}
			slot.baseAddress = baseAddress;
			slot.sliceStride = sliceStride;
		}
		return slot.baseAddress + slot.sliceStride * frame;
	}
	Result<void> ShadowBackend::Rasterize(GraphicsContext& context, ID3D12GraphicsCommandList* commands,
		ShadowTexture& target, const Matrix4x4& viewProjection, std::span<const ShadowDrawItem> draws, ShadowGpuConstants constants,
        const bool reversedDepth, const bool lightCasters) {
		Transition(commands, target, D3D12_RESOURCE_STATE_DEPTH_WRITE);
		const auto dsv = descriptors->DepthStencils().GetCpuHandle(target.dsv);
		commands->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
		commands->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, reversedDepth ? 0.f : 1.f, 0, 0, nullptr);
		const D3D12_VIEWPORT viewport { 0, 0, static_cast<float>(target.width), static_cast<float>(target.height), 0, 1 };
		const D3D12_RECT scissor { 0, 0, static_cast<LONG>(target.width), static_cast<LONG>(target.height) };
		commands->RSSetViewports(1, &viewport); commands->RSSetScissorRects(1, &scissor);
		auto* opaqueDepth = reversedDepth ? rayDepthPipeline_.Get() : depthPipeline_.Get();
        auto* maskedDepth = reversedDepth ? rayMaskedDepthPipeline_.Get() : maskedDepthPipeline_.Get();
        auto* instancedDepth = reversedDepth ? rayInstancedDepthPipeline_.Get() : instancedDepthPipeline_.Get();
        // パスごとに可視範囲と行列が異なる。前回の行列だけを消し、グループと容量を再利用する。
        for (auto& entry : instanceGroups_) {
            entry.second.clear();
        }
        commands->SetGraphicsRootSignature(root.Get()); commands->SetPipelineState(opaqueDepth);
		context.SetPrimitiveTopology(PrimitiveTopology::TriangleList);
        auto& visibility = lightCasters ? casterVisibility_ : receiverVisibility_;
        visibility = {};
        const RenderFrustum passFrustum(viewProjection);
        static const bool parallelCasters = [] {
            wchar_t token[2]{};
            return GetEnvironmentVariableW(L"NEXUS_TEST_PARALLEL_CASTERS", token, 2) != 1 || token[0] != L'0';
        }();
        std::vector<uint8_t> rejectedCasters;
        if (parallelCasters && lightCasters && draws.size() >= 4096) {
            // フラスタムと描画入力は読み取り専用とし、各タスクは別範囲の結果だけに書き込む。
            // 統計の集計とコマンド記録は、全範囲の判定が完了してから逐次実行する。
            constexpr std::array<size_t, 8> ranges{0, 1, 2, 3, 4, 5, 6, 7};
            const size_t rangeSize = draws.size() / ranges.size();
            rejectedCasters.resize(draws.size());
            std::for_each(std::execution::par, ranges.begin(), ranges.end(), [&](size_t range) {
                const size_t begin = range * rangeSize;
                const size_t end = range + 1 == ranges.size() ? draws.size() : begin + rangeSize;
                for (size_t index = begin; index < end; ++index) {
                    rejectedCasters[index] = static_cast<uint8_t>(passFrustum.IsOutside(draws[index].casterBounds));
                }
            });
        }
        const auto countDraw = [&](uint32_t indexCount) {
            ++visibility.drawCommands;
            visibility.submittedTriangles += indexCount / 3;
        };
        size_t drawIndex = 0;
        for (size_t index = 0; index < draws.size(); ++index) {
            const auto& draw = draws[index];
            ++visibility.meshCandidates;
            const bool rejected = lightCasters ?
                (rejectedCasters.empty() ? passFrustum.IsOutside(draw.casterBounds) : rejectedCasters[index] != 0) :
                !draw.cameraVisible;
            if (rejected) {
                ++visibility.meshesRejected;
                continue;
            }
            if(!draw.mesh || draw.jointPalette.size() > kMaxSkinJoints) {
				return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Invalid shadow mesh/palette."));
			}
            if (instancedDepth && draw.mesh->GetSubmeshes().size() == 1 &&
                draw.jointPalette.empty() && draw.morphWeights.empty() && !draw.deformationSource &&
                !draw.deformation.jointCount && !draw.deformation.targetCount && !draw.deformation.weightCount &&
                !draw.alphaBlend && draw.alphaCutoff < 0 && !draw.graphPipeline && !draw.graphConstants) {
                instanceGroups_[draw.mesh].push_back(Multiply(draw.world, viewProjection));
                ++drawIndex;
                continue;
            }
			constants.worldViewProjection = Multiply(draw.world, viewProjection);
			constants.dimensions[2] = draw.jointPalette.empty() ? 0U : 1U;
            constants.deformation = draw.deformation;
            if(!draw.jointPalette.empty() && !constants.deformation.jointCount) {
                // 専用Renderer以外から渡されたCPU paletteも同じ可変長SRVへ転送する。
                if(paletteBuffers_.size() <= drawIndex) {
                    paletteBuffers_.resize(drawIndex + 1);
                }
                if(!paletteBuffers_[drawIndex]) {
                    paletteBuffers_[drawIndex] = std::make_unique<FrameDataBuffer>();
                }
                const auto bytes = std::as_bytes(draw.jointPalette);
                const auto view = paletteBuffers_[drawIndex]->Write(*resources, context.GetFrameIndex(),
                    {reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
                if(!view) {
                    return std::unexpected(view.error());
                }
                constants.deformation.poseBuffer = *view;
                constants.deformation.jointCount = static_cast<uint32_t>(draw.jointPalette.size());
            }
            ++drawIndex;
			auto address = WriteConstants(context.GetFrameIndex(), constants);
			if(!address) return std::unexpected(std::move(address.error()));
			commands->SetGraphicsRootConstantBufferView(0, *address);
			context.SetMesh(*draw.mesh);
			for(const auto& submesh : draw.mesh->GetSubmeshes()) {
                const bool materialSlot = submesh.materialSlot == draw.materialSlot;
                if (materialSlot && draw.alphaBlend) {
                    continue;
                }
                if (materialSlot && draw.alphaCutoff >= 0) {
                    if (draw.graphPipeline && draw.graphConstants) {
                        const auto inverse = TryInverse(draw.world);
                        if (!inverse) {
                            continue;
                        }
                        auto data = *draw.graphConstants;
                        data.world = draw.world;
                        data.worldViewProjection = constants.worldViewProjection;
                        data.worldInverseTranspose = Transpose(*inverse);
                        data.deformation = constants.deformation;
                        data.skinningEnabled = constants.dimensions[2];
                        if (graphConstantCursor_ == graphConstants_.size()) {
                            auto buffer = std::make_unique<ConstantBuffer>();
                            const auto created = resources->CreateConstantBuffer(*buffer, sizeof(PrimitiveDrawData));
                            if (!created) {
                                return std::unexpected(created.error());
                            }
                            graphConstants_.push_back(std::move(buffer));
                        }
                        auto& buffer = *graphConstants_[graphConstantCursor_++];
                        auto written = buffer.Write(context.GetFrameIndex(),
                            {reinterpret_cast<const uint8_t*>(&data), sizeof(data)});
                        if (!written) {
                            return std::unexpected(written.error());
                        }
                        context.SetGraphicsPipeline(*draw.graphPipeline);
                        auto bound = context.SetGraphicsConstantBufferTable(*draw.graphPipeline, buffer);
                        if (!bound) {
                            return std::unexpected(bound.error());
                        }
                        context.DrawIndexed(submesh.indexCount, 1, submesh.firstIndex, submesh.vertexOffset);
                        countDraw(submesh.indexCount);
                        commands->SetGraphicsRootSignature(root.Get());
                        commands->SetPipelineState(opaqueDepth);
                        commands->SetGraphicsRootConstantBufferView(0, *address);
                        continue;
                    }
                    // Depth専用の定数コピーで未使用の行列をWorld/法線変換へ再利用する。
                    auto masked = constants;
                    masked.inverseViewProjection = draw.world;
                    const auto inverse = TryInverse(draw.world);
                    if (!inverse) {
                        continue;
                    }
                    masked.lightViewProjection = Transpose(*inverse);
                    masked.alphaTexture = draw.alphaTexture;
                    masked.alphaSampler = draw.alphaSampler;
                    masked.alphaCutoff = draw.alphaCutoff;
                    masked.alphaFactor = draw.alphaFactor;
                    masked.materialUV = draw.uvTransform;
                    masked.materialProjection = draw.projection;
                    const auto alphaAddress = WriteConstants(context.GetFrameIndex(), masked);
                    if (!alphaAddress) {
                        return std::unexpected(alphaAddress.error());
                    }
                    if (!maskedDepth)
                        return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Masked receiver pipeline unavailable."));
                    commands->SetPipelineState(maskedDepth);
                    commands->SetGraphicsRootConstantBufferView(0, *alphaAddress);
                    context.DrawIndexed(submesh.indexCount, 1, submesh.firstIndex, submesh.vertexOffset);
                    countDraw(submesh.indexCount);
                    commands->SetPipelineState(opaqueDepth);
                    commands->SetGraphicsRootConstantBufferView(0, *address);
                } else {
                    context.DrawIndexed(submesh.indexCount, 1, submesh.firstIndex, submesh.vertexOffset);
                    countDraw(submesh.indexCount);
                }
			}
		}
        const auto frame = context.GetFrameIndex();
        auto* boundDepth = opaqueDepth;
        // 不透明な Depth 書き込みは順序に依存しない。現パスの入力で有効になった Mesh だけを参照する。
        for (const auto& [mesh, matrices] : instanceGroups_) {
            if (matrices.empty()) {
                continue;
            }
            const auto& submesh = mesh->GetSubmeshes().front();
            context.SetMesh(*mesh);
            for (size_t first = 0; first < matrices.size();) {
                const auto count = (std::min)(kShadowInstanceCount, matrices.size() - first);
                if (count > 1) {
                    // 各バッチに別の CB を使い、Frame index で GPU が使用中のスライスを保護する。
                    // Cursor は Rasterize 間で共有するため、同一記録の別パスも上書きしない。
                    if (instancedConstantCursor_ == instancedConstants_.size()) {
                        auto buffer = std::make_unique<ConstantBuffer>();
                        if (resources->CreateConstantBuffer(*buffer, kShadowInstanceBytes)) {
                            instancedConstants_.push_back(std::move(buffer));
                        }
                    }
                    if (instancedConstantCursor_ < instancedConstants_.size()) {
                        auto& buffer = *instancedConstants_[instancedConstantCursor_];
                        const auto bytes = std::as_bytes(std::span{matrices}.subspan(first, count));
                        if (buffer.Write(frame, {reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()})) {
                            ++instancedConstantCursor_;
                            if (boundDepth != instancedDepth) {
                                commands->SetPipelineState(instancedDepth);
                                boundDepth = instancedDepth;
                            }
                            commands->SetGraphicsRootConstantBufferView(0, buffer.GetGpuAddress(frame));
                            context.DrawIndexed(submesh.indexCount, static_cast<uint32_t>(count),
                                submesh.firstIndex, submesh.vertexOffset);
                            ++visibility.drawCommands;
                            visibility.submittedTriangles += static_cast<uint64_t>(submesh.indexCount / 3) * count;
                            first += count;
                            continue;
                        }
                    }
                }
                // 単独の Mesh や専用バッファの確保失敗は、従来の Depth PSO で同じ行列を使う。
                if (boundDepth != opaqueDepth) {
                    commands->SetPipelineState(opaqueDepth);
                    boundDepth = opaqueDepth;
                }
                constants.dimensions[2] = 0;
                constants.deformation = {};
                for (size_t index = first; index < first + count; ++index) {
                    constants.worldViewProjection = matrices[index];
                    const auto address = WriteConstants(frame, constants);
                    if (!address) {
                        return std::unexpected(address.error());
                    }
                    commands->SetGraphicsRootConstantBufferView(0, *address);
                    context.DrawIndexed(submesh.indexCount, 1, submesh.firstIndex, submesh.vertexOffset);
                    countDraw(submesh.indexCount);
                }
                first += count;
            }
        }
		// Depth Write must complete before Compute/Raygen reads camera surface/light map.
		Transition(commands, target, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		return {};
	}

	Result<ShaderResourceRef> ShadowBackend::Render(GraphicsContext& context, void* nativeCommands,
		const Matrix4x4& vp, const DirectionalLightData& light, const std::span<const ShadowDrawItem> draws,
		const ShadowSettings& settings, const bool cacheCbvAddresses) {
		auto* commands = static_cast<ID3D12GraphicsCommandList*>(nativeCommands);
		cacheCbvAddressesThisRecording_ = CachedShadowCbvOverride().value_or(cacheCbvAddresses);
		constantCursor_ = 0;
        receiverVisibility_ = {}; casterVisibility_ = {};
        graphConstantCursor_ = 0;
        instancedConstantCursor_ = 0;
        // Geometry の一括切替がない場合でも、過去の描画リストのキーを無制限に蓄積しない。
        constexpr size_t retainedGroupSlack = 1024;
        if (instanceGroups_.size() > draws.size() && instanceGroups_.size() - draws.size() > retainedGroupSlack) {
            instanceGroups_.clear();
        }
		if(!settings.enabled || draws.empty()) {
			selected_ = ShadowTechnique::Disabled; current_ = nullptr; fallbackReason_ = ShadowFallbackReason::None;
            rayTracingWithMaskedShadowMap_ = false;
            rayTracingWithNativeAlpha_ = false;
			return ShaderResourceRef {};
		}
		const auto inverse = TryInverse(vp);
		const Vector3 lightVector { light.direction[0], light.direction[1], light.direction[2] };
		if(!inverse || !std::isfinite(lightVector.LengthSquared()) || lightVector.LengthSquared() <= 0 ||
			!std::isfinite(light.angularRadius) || light.angularRadius < 0 || light.angularRadius > 1.57f) {
			return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Invalid shadow camera or light."));
		}
        // Keep native clear values for both depth conventions. The shadow-map receiver
        // is also available if a DXR dispatch has to fall back during this frame.
        const bool needsRaySurface = settings.mode != ShadowMode::ShadowMap && capabilities.SupportsRayTracing() && !rtFailed_;
        if (!surface.resource || !mask.resource || !surface.srv.IsValid() || !mask.uav.IsValid() ||
            (needsRaySurface && (!raySurface_.resource || !raySurface_.srv.IsValid() ||
                raySurface_.width != context.GetRenderWidth() || raySurface_.height != context.GetRenderHeight())) ||
            surface.width != context.GetRenderWidth() || surface.height != context.GetRenderHeight() ||
            mask.width != context.GetRenderWidth() || mask.height != context.GetRenderHeight()) {
			// Resize is infrequent; keep the existing engine's Queue-idle resize contract.
			// Shared textures are ordered on the Direct Queue; Frame constants/TLAS stay separate.
			auto wait = queue->WaitForIdle(); if(!wait) return std::unexpected(std::move(wait.error()));
			ReleaseTexture(surface); ReleaseTexture(raySurface_); ReleaseTexture(mask);
			auto result = CreateTexture(surface, context.GetRenderWidth(), context.GetRenderHeight(), true);
			if(!result) return std::unexpected(std::move(result.error()));
            if (needsRaySurface) {
                result = CreateTexture(raySurface_, context.GetRenderWidth(), context.GetRenderHeight(), true, 0.f);
                if (!result) {
                    ReleaseTexture(raySurface_);
                    LogRayTracingError(result.error());
                    rtFailed_ = true;
                }
            }
			result = CreateTexture(mask, context.GetRenderWidth(), context.GetRenderHeight(), false);
			if(!result) return std::unexpected(std::move(result.error()));
		}
        const auto previousReason = fallbackReason_;
        const bool previousHybrid = rayTracingWithMaskedShadowMap_;
        const bool previousNativeAlpha = rayTracingWithNativeAlpha_;
        const bool wantRt = settings.mode != ShadowMode::ShadowMap;
        fallbackReason_ = ShadowFallbackReason::None;
        rayTracingWithMaskedShadowMap_ = false;
        rayTracingWithNativeAlpha_ = false;
        std::span<const ShadowDrawItem> rayDraws = draws;
        opaqueRayDraws_.clear();
        cutoutMapDraws_.clear();
        if (wantRt && !capabilities.SupportsRayTracing())
            fallbackReason_ = ShadowFallbackReason::UnsupportedDevice;
        else if (wantRt && rtFailed_)
            fallbackReason_ = ShadowFallbackReason::RayTracingFailure;
        else if (wantRt && std::ranges::any_of(draws, [](const auto& draw) { return draw.alphaBlend || draw.alphaCutoff >= 0; })) {
            if (settings.mode == ShadowMode::Auto) {
                fallbackReason_ = ShadowFallbackReason::AutoAlphaMaterials; // Preserve pre-existing Auto behavior.
            } else {
                for (const auto& draw : draws) {
                    if (!draw.mesh || (!draw.alphaBlend && draw.alphaCutoff < 0)) {
                        opaqueRayDraws_.push_back(draw);
                        continue;
                    }
                    const auto& sections = draw.mesh->GetSubmeshes();
                    const auto matches = [&](const auto& section) { return section.materialSlot == draw.materialSlot; };
                    if (std::ranges::none_of(sections, matches)) {
                        opaqueRayDraws_.push_back(draw); // Same slot comparison as Rasterize.
                        continue;
                    }
                    // The BLAS covers a whole mesh. A mixed-slot BLAS cannot be filtered by instance.
                    // Graph depth uses its existing normal-Z PSO; don't silently drop its clipping.
                    if (!std::ranges::all_of(sections, matches) || (!draw.alphaBlend &&
                        (!rayMaskedDepthPipeline_ || (draw.graphPipeline && draw.graphConstants)))) {
                        fallbackReason_ = ShadowFallbackReason::UnsupportedAlphaMaterials;
                        break;
                    }
                    if (!draw.alphaBlend) cutoutMapDraws_.push_back(draw);
                    // The legacy depth pass skips blended sections entirely.
                }
                if (fallbackReason_ == ShadowFallbackReason::None) rayDraws = opaqueRayDraws_;
            }
        }
        if (wantRt && fallbackReason_ == ShadowFallbackReason::None && !rayTracing_) {
            rayTracing_ = std::make_unique<RayTracedShadowTechnique>();
            auto result = rayTracing_->Initialize(*this);
            if (!result) {
                LogRayTracingError(result.error());
                rayTracing_->Shutdown(*this); rayTracing_.reset();
                rtFailed_ = true;
                fallbackReason_ = ShadowFallbackReason::RayTracingFailure;
            }
        }
        if (wantRt && fallbackReason_ == ShadowFallbackReason::None) {
            rayTracingWithNativeAlpha_ = !rtAlphaFailed_ && rayTracing_->SupportsNativeAlpha(cutoutMapDraws_);
            if (rayDraws.empty() && !rayTracingWithNativeAlpha_)
                fallbackReason_ = ShadowFallbackReason::NoOpaqueCasters;
        }
        current_ = wantRt && fallbackReason_ == ShadowFallbackReason::None
            ? static_cast<IShadowTechnique*>(rayTracing_.get()) : map_.get();
        rayTracingWithMaskedShadowMap_ = current_ == rayTracing_.get() && !cutoutMapDraws_.empty() && !rayTracingWithNativeAlpha_;
        if (fallbackReason_ != ShadowFallbackReason::None &&
            (previousReason != fallbackReason_ || previousMode_ != settings.mode || selected_ != current_->GetTechnique())) {
            NEXUS_LOG_WARNING("Shadow", fallbackReason_ == ShadowFallbackReason::AutoAlphaMaterials
                ? "Alpha materials use the masked Shadow Map pass."
                : (fallbackReason_ == ShadowFallbackReason::UnsupportedAlphaMaterials
                    ? "Mixed-slot or custom alpha depth uses ShadowMap."
                    : (fallbackReason_ == ShadowFallbackReason::NoOpaqueCasters
                        ? "No opaque shadow casters; using ShadowMap."
                        : "Ray Tracing unavailable. Falling back to Shadow Map.")));
        }
        previousMode_ = settings.mode;
        if (selected_ != current_->GetTechnique() || previousHybrid != rayTracingWithMaskedShadowMap_ ||
            previousNativeAlpha != rayTracingWithNativeAlpha_) {
            selected_ = current_->GetTechnique();
            NEXUS_LOG_INFO("Shadow", rayTracingWithNativeAlpha_ ? "Selected Shadow Technique: RayTracing with native alpha test."
                : (rayTracingWithMaskedShadowMap_ ? "Selected Shadow Technique: RayTracing + masked ShadowMap."
                    : (selected_ == ShadowTechnique::RayTracing
                        ? "Selected Shadow Technique: RayTracing." : "Selected Shadow Technique: ShadowMap.")));
        }
		ShadowGpuConstants constants;
		initialSurfaceState_ = surface.state;
        initialRaySurfaceState_ = raySurface_.state;
		initialMaskState_ = mask.state;
		recording_ = true;
		constants.inverseViewProjection = *inverse;
		constants.lightViewProjection = MakeLightMatrix(light, *inverse, settings.shadowMapExtent, settings.shadowMapResolution);
		const auto direction = lightVector.Normalized();
		constants.lightDirectionAngularRadius = { direction.x, direction.y, direction.z, settings.softShadow ? light.angularRadius : 0.0f };
		constants.biases = { settings.rayOriginBias, settings.rayTMin, settings.rayTMax, settings.shadowMapBias };
		constants.indices = { surface.srv.index, 0, mask.uav.index, settings.softShadow ? settings.sampleCount : 1U };
		constants.dimensions = { mask.width, mask.height, 0, 0 };

        auto rayConstants = constants;
        auto rayVp = vp;
        if (selected_ == ShadowTechnique::RayTracing) {
            // Reverse clip Z before rasterization, not after the D32 quantization.
            // This also avoids subtracting near-equal terms in the far-depth unprojection.
            for (size_t row = 0; row < 4; ++row)
                rayVp.At(row, 2) = vp.At(row, 3) - vp.At(row, 2);
            const auto rayInverse = TryInverse(rayVp);
            if (!rayInverse)
                return std::unexpected(Error(ErrorCategory::Graphics, kShadowFailure, "Invalid reversed shadow camera."));
            rayConstants.inverseViewProjection = *rayInverse;
            rayConstants.indices[0] = raySurface_.srv.index;
        }
        const bool rayTracing = selected_ == ShadowTechnique::RayTracing;
        auto result = rayTracing ? Rasterize(context, commands, raySurface_, rayVp, draws, rayConstants, true)
            : Rasterize(context, commands, surface, vp, draws, constants);
        if (result) {
            Transition(commands, mask, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            bool needsLegacyDispatch = true;
            if (rayTracingWithNativeAlpha_) {
                result = rayTracing_->RenderAlpha(*this, context, commands, rayDraws, cutoutMapDraws_, rayConstants);
                if (result) {
                    needsLegacyDispatch = false;
                } else {
                    LogRayTracingError(result.error());
                    rtAlphaFailed_ = true;
                    rayTracingWithNativeAlpha_ = false;
                    rayTracingWithMaskedShadowMap_ = !rayDraws.empty();
                    if (rayTracingWithMaskedShadowMap_) {
                        NEXUS_LOG_WARNING("Shadow", "Native alpha Ray Tracing failed; retaining the masked ShadowMap for cutouts.");
                        result = {};
                    }
                }
            }
            if (result && needsLegacyDispatch) {
                if (rayTracingWithMaskedShadowMap_) {
                    result = map_->PrepareCasterDepth(*this, context, commands, cutoutMapDraws_, rayConstants, settings);
                    rayConstants.dimensions[3] = 1; // Shared legacy PCF, sourced from masked casters only.
                }
                if (result) result = current_->Render(*this, context, commands,
                    rayTracing ? rayDraws : draws, rayTracing ? rayConstants : constants, settings);
            }
        }
        if (!result && rayTracing) {
            LogRayTracingError(result.error());
            NEXUS_LOG_WARNING("Shadow", "Ray Tracing unavailable. Falling back to Shadow Map.");
            rtFailed_ = true; fallbackReason_ = ShadowFallbackReason::RayTracingFailure;
            rayTracingWithMaskedShadowMap_ = false; rayTracingWithNativeAlpha_ = false;
            current_ = map_.get(); selected_ = ShadowTechnique::ShadowMap;
            result = Rasterize(context, commands, surface, vp, draws, constants);
            if (result) {
                Transition(commands, mask, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                result = current_->Render(*this, context, commands, draws, constants, settings);
            }
        }
        opaqueRayDraws_.clear();
        cutoutMapDraws_.clear();
        if(!result) return std::unexpected(std::move(result.error()));
		// UAV->SRV transition orders all writes and makes visibility readable by Forward PS.
		Transition(commands, mask, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		return mask.srv;
	}
	ShadowStatistics ShadowBackend::GetStatistics() const noexcept {
		auto statistics = rayTracing_ ? rayTracing_->GetStatistics() : ShadowStatistics {};
        statistics.technique = selected_;
        statistics.fallbackReason = fallbackReason_;
        statistics.fallback = fallbackReason_ != ShadowFallbackReason::None;
        statistics.rayTracingWithMaskedShadowMap = rayTracingWithMaskedShadowMap_;
        statistics.rayTracingWithNativeAlpha = rayTracingWithNativeAlpha_;
        statistics.receivers = receiverVisibility_; statistics.casters = casterVisibility_;
		if(selected_ != ShadowTechnique::RayTracing) statistics.tlasInstanceCount = 0;
		return statistics;
	}
	void ShadowBackend::CompleteRecording(void* const owner, const bool submitted, const uint32_t frame) noexcept {
		auto& backend = *static_cast<ShadowBackend*>(owner);
		if(backend.recording_ && !submitted) {
			backend.surface.state = backend.initialSurfaceState_;
            backend.raySurface_.state = backend.initialRaySurfaceState_;
			backend.mask.state = backend.initialMaskState_;
		}
		if(backend.map_) backend.map_->CompleteRecording(submitted);
		if(backend.rayTracing_) backend.rayTracing_->CompleteRecording(submitted, frame);
		backend.recording_ = false;
	}
	void ShadowBackend::Shutdown() noexcept {
		// Resource owners can be torn down after Frame commands have been submitted, so
		// synchronize here as well as in GraphicsSystem shutdown. Partial init has no GPU work.
		if(queue && device) {
			auto wait = queue->WaitForIdle();
			if(!wait) NEXUS_LOG_ERROR("Shadow", wait.error().GetMessageText());
		}
		if(rayTracing_) rayTracing_->Shutdown(*this);
		if(map_) map_->Shutdown(*this);
		rayTracing_.reset(); map_.reset(); current_ = nullptr;
		ReleaseTexture(surface); ReleaseTexture(raySurface_); ReleaseTexture(mask); constants_.clear();
        graphConstants_.clear();
        paletteBuffers_.clear();
        instanceGroups_.clear();
        instancedConstants_.clear();
        instancedDepthPipeline_.Reset();
        rayInstancedDepthPipeline_.Reset();
        rayDepthPipeline_.Reset();
        rayMaskedDepthPipeline_.Reset();
        maskedDepthPipeline_.Reset();
		depthPipeline_.Reset(); root.Reset(); device.Reset();
		resources = nullptr; queue = nullptr; descriptors = nullptr; bindless = nullptr;
	}
}
