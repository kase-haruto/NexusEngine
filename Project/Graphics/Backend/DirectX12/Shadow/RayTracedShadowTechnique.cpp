#include "ShadowBackend.h"

#include <algorithm>
#include <cstring>
#include "Foundation/Logging/Logger.h"
#include "Graphics/Renderer/GraphicsContext.h"

namespace NexusEngine {
    namespace {
        constexpr uint64_t kFixedRecord = D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
        constexpr uint64_t kAlphaHitRecord = 128;
        constexpr uint64_t kAlphaHitOffset = 2 * kFixedRecord;
        struct AlphaHitConstants {
            std::array<uint32_t, 4> geometry;
            std::array<uint32_t, 2> views;
            float cutoff, factor;
            std::array<float, 4> uv, projection;
        };
        static_assert(sizeof(AlphaHitConstants) == kShadowAlphaHitConstantsBytes && sizeof(AlphaHitConstants) + 16 +
            D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES <= kAlphaHitRecord);
        static_assert(kAlphaHitRecord % D3D12_RAYTRACING_SHADER_RECORD_BYTE_ALIGNMENT == 0 &&
            kAlphaHitOffset % D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT == 0);
        Result<void> CreateAlphaUpload(ID3D12Device* device, const uint64_t size,
            Microsoft::WRL::ComPtr<ID3D12Resource>& output) {
            D3D12_HEAP_PROPERTIES heap {}; heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            D3D12_RESOURCE_DESC desc {};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width = size;
            desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            Microsoft::WRL::ComPtr<ID3D12Resource> resource;
            const auto hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&resource));
            if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha table allocation failed."));
            output = std::move(resource);
            return {};
        }
        Result<void> InitializeAlphaPipeline(ID3D12Device5* device, ID3D12RootSignature* globalRoot,
            const std::span<const uint8_t> library, Microsoft::WRL::ComPtr<ID3D12StateObject>& alphaPipeline,
            std::array<std::array<uint8_t, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES>, 4>& ids) {
            D3D12_ROOT_PARAMETER1 localParameters[3] {};
            for (uint32_t index = 0; index < 2; ++index) {
                localParameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
                localParameters[index].Descriptor = {index + 1, 0, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
                localParameters[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            }
            localParameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            localParameters[2].Constants = {1, 0, sizeof(AlphaHitConstants) / 4};
            localParameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            D3D12_VERSIONED_ROOT_SIGNATURE_DESC rootDesc {};
            rootDesc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
            rootDesc.Desc_1_1.NumParameters = 3;
            rootDesc.Desc_1_1.pParameters = localParameters;
            rootDesc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE;
            Microsoft::WRL::ComPtr<ID3DBlob> serialized, errors;
            auto hr = D3D12SerializeVersionedRootSignature(&rootDesc, &serialized, &errors);
            if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha local signature serialization failed."));
            Microsoft::WRL::ComPtr<ID3D12RootSignature> localRoot;
            hr = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&localRoot));
            if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha local signature creation failed."));
            const wchar_t* names[] {L"ShadowRaygen", L"ShadowMiss", L"ShadowClosestHit", L"ShadowAlphaAnyHit"};
            D3D12_EXPORT_DESC exports[4] {};
            for (size_t i = 0; i < 4; ++i) exports[i].Name = names[i];
            D3D12_DXIL_LIBRARY_DESC dxil {{library.data(), library.size()}, 4, exports};
            D3D12_HIT_GROUP_DESC opaque {};
            opaque.HitGroupExport = L"ShadowHitGroup"; opaque.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES;
            opaque.ClosestHitShaderImport = L"ShadowClosestHit";
            D3D12_HIT_GROUP_DESC masked {};
            masked.HitGroupExport = L"ShadowAlphaHitGroup"; masked.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES;
            masked.AnyHitShaderImport = L"ShadowAlphaAnyHit"; // Trace always skips closest-hit.
            D3D12_RAYTRACING_SHADER_CONFIG config {sizeof(uint32_t), sizeof(float) * 2};
            D3D12_RAYTRACING_PIPELINE_CONFIG pipelineConfig {1};
            auto* local = localRoot.Get();
            const wchar_t* alphaExports[] {L"ShadowAlphaHitGroup"};
            D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION association {};
            association.NumExports = 1; association.pExports = alphaExports;
            D3D12_STATE_SUBOBJECT objects[] {
                {D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &dxil},
                {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &opaque},
                {D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &masked},
                {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &config},
                {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &globalRoot},
                {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipelineConfig},
                {D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, &local},
                {D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &association}
            };
            association.pSubobjectToAssociate = &objects[6];
            const D3D12_STATE_OBJECT_DESC desc {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 8, objects};
            Microsoft::WRL::ComPtr<ID3D12StateObject> pipe;
            hr = device->CreateStateObject(&desc, IID_PPV_ARGS(&pipe));
            if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha state object creation failed."));
            Microsoft::WRL::ComPtr<ID3D12StateObjectProperties> props;
            hr = pipe.As(&props);
            if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha state object properties unavailable."));
            const wchar_t* tableNames[] {L"ShadowRaygen", L"ShadowMiss", L"ShadowHitGroup", L"ShadowAlphaHitGroup"};
            for (size_t i = 0; i < ids.size(); ++i) {
                const auto* identifier = props->GetShaderIdentifier(tableNames[i]);
                if (!identifier) return std::unexpected(Error(ErrorCategory::Graphics, 62, "DXR alpha shader identifier missing."));
                std::memcpy(ids[i].data(), identifier, ids[i].size());
            }
            alphaPipeline = std::move(pipe);
            return {};
        }
    }

	Result<void> RayTracedShadowTechnique::Initialize(ShadowBackend& backend) {
		Microsoft::WRL::ComPtr<ID3D12Device5> device;
		HRESULT result = backend.device.As(&device);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR Device interface acquisition failed."));
		auto library = backend.Compile(L"RayTracing/Shadow.hlsl", L"", L"lib_6_6");
		if(!library) return std::unexpected(std::move(library.error()));
		const wchar_t* names[] { L"ShadowRaygen", L"ShadowMiss", L"ShadowClosestHit" };
		D3D12_EXPORT_DESC exports[3] {};
		for(size_t index = 0; index < 3; ++index) exports[index].Name = names[index];
		D3D12_DXIL_LIBRARY_DESC dxil {};
		dxil.DXILLibrary = { library->data(), library->size() };
		dxil.NumExports = 3; dxil.pExports = exports;
		D3D12_HIT_GROUP_DESC hit {};
		hit.HitGroupExport = L"ShadowHitGroup"; hit.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES;
		hit.ClosestHitShaderImport = L"ShadowClosestHit";
		D3D12_RAYTRACING_SHADER_CONFIG config { sizeof(uint32_t), sizeof(float) * 2 };
		D3D12_RAYTRACING_PIPELINE_CONFIG pipelineConfig { 1 }; // Occlusion Ray has no recursive rays.
		ID3D12RootSignature* globalRoot = backend.root.Get();
		// One global root and one config apply to every export. No per-Instance local root
		// arguments are needed for opaque shadow rays, so all Instances reuse one HitGroup record.
		D3D12_STATE_SUBOBJECT subobjects[5] {};
		subobjects[0] = { D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &dxil };
		subobjects[1] = { D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &hit };
		subobjects[2] = { D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &config };
		subobjects[3] = { D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &globalRoot };
		subobjects[4] = { D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipelineConfig };
		D3D12_STATE_OBJECT_DESC desc { D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 5, subobjects };
		result = device->CreateStateObject(&desc, IID_PPV_ARGS(&pipeline_));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR shadow StateObject creation failed."));
		Microsoft::WRL::ComPtr<ID3D12StateObjectProperties> properties;
		result = pipeline_.As(&properties);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR StateObject properties acquisition failed."));
		// Shader identifiers are 32 bytes, records aligned to 32 bytes, table starts to 64.
		// Three separate 64-byte records keep all starts aligned and avoid local root arguments.
		constexpr uint64_t recordSize = D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
		D3D12_HEAP_PROPERTIES heap {}; heap.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC buffer {};
		buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Width = recordSize * 3;
		buffer.Height = 1; buffer.DepthOrArraySize = 1; buffer.MipLevels = 1; buffer.SampleDesc.Count = 1;
		buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&shaderTable_));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR Shader Table allocation failed."));
		uint8_t* mapped = nullptr;
		const D3D12_RANGE noReads { 0, 0 };
		result = shaderTable_->Map(0, &noReads, reinterpret_cast<void**>(&mapped));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR Shader Table Map failed."));
		std::memset(mapped, 0, static_cast<size_t>(buffer.Width));
		const wchar_t* tableExports[] { L"ShadowRaygen", L"ShadowMiss", L"ShadowHitGroup" };
		for(size_t index = 0; index < 3; ++index) {
			const void* identifier = properties->GetShaderIdentifier(tableExports[index]);
			if(!identifier) {
				shaderTable_->Unmap(0, nullptr);
				return std::unexpected(Error(ErrorCategory::Graphics, 62, "DXR shader export identifier is missing."));
			}
			std::memcpy(mapped + index * recordSize, identifier, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
		}
		shaderTable_->Unmap(0, nullptr);
        auto initialized = scene_.Initialize(backend.device.Get(), backend.framesInFlight);
        if (!initialized) return initialized;
        auto alphaLibrary = backend.Compile(L"RayTracing/ShadowAlpha.hlsl", L"", L"lib_6_6");
        if (!alphaLibrary) {
            NEXUS_LOG_WARNING("Shadow", alphaLibrary.error().GetMessageText());
        } else {
            auto alpha = InitializeAlphaPipeline(device.Get(), globalRoot, *alphaLibrary, alphaPipeline_, alphaIdentifiers_);
            if (!alpha) {
                NEXUS_LOG_WARNING("Shadow", alpha.error().GetMessageText()); // Opaque and hybrid DXR remain available.
            } else {
                alphaHitTables_.resize(backend.framesInFlight);
            }
        }
        return {};
	}
	Result<void> RayTracedShadowTechnique::Render(ShadowBackend& backend, GraphicsContext& context,
		ID3D12GraphicsCommandList* nativeCommands, std::span<const ShadowDrawItem> draws,
		ShadowGpuConstants constants, const ShadowSettings&) {
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> commands;
		const HRESULT result = nativeCommands->QueryInterface(IID_PPV_ARGS(&commands));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(62, result, "DXR Command List4 interface is unavailable."));
		// Write/allocate constants first; after AS recording all calls are non-failing command
		// encodes. This prevents a later allocation failure from dropping newly recorded BLAS.
		auto address = backend.WriteConstants(context.GetFrameIndex(), constants);
		if(!address) return std::unexpected(std::move(address.error()));
		auto update = scene_.Update(commands.Get(), context.GetFrameIndex(), draws);
		if(!update) return update;
		recording_ = true;
		commands->SetComputeRootSignature(backend.root.Get());
		commands->SetComputeRootConstantBufferView(0, *address);
		// Root SRV contains the TLAS GPU VA, not a CPU pointer or regular Buffer SRV.
		// No extra Descriptor Heap is created for DXR, and this value never crosses the Backend.
		commands->SetComputeRootShaderResourceView(1, scene_.GetTlasAddress(context.GetFrameIndex()));
		commands->SetPipelineState1(pipeline_.Get());
		constexpr uint64_t recordSize = D3D12_RAYTRACING_SHADER_TABLE_BYTE_ALIGNMENT;
		const auto base = shaderTable_->GetGPUVirtualAddress();
		D3D12_DISPATCH_RAYS_DESC dispatch {};
		dispatch.RayGenerationShaderRecord = { base, recordSize };
		dispatch.MissShaderTable = { base + recordSize, recordSize, recordSize };
		dispatch.HitGroupTable = { base + 2 * recordSize, recordSize, recordSize };
		dispatch.Width = backend.mask.width; dispatch.Height = backend.mask.height; dispatch.Depth = 1;
		commands->DispatchRays(&dispatch);
		return {};
	}
    bool RayTracedShadowTechnique::SupportsNativeAlpha(const std::span<const ShadowDrawItem> draws) const noexcept {
        return alphaPipeline_ && !draws.empty() && std::ranges::all_of(draws, [](const ShadowDrawItem& draw) {
            const auto geo = RayTracingScene::GetStaticHitGeometry(draw);
            return geo.vertices != 0 && geo.indices != 0;
        });
    }
    Result<void> RayTracedShadowTechnique::RenderAlpha(ShadowBackend& backend, GraphicsContext& context,
        ID3D12GraphicsCommandList* nativeCommands, const std::span<const ShadowDrawItem> opaque,
        const std::span<const ShadowDrawItem> masked, ShadowGpuConstants constants) {
        const auto frame = context.GetFrameIndex();
        const auto count = opaque.size() + masked.size();
        if (!alphaPipeline_ || frame >= alphaHitTables_.size() || masked.empty() || count > 0xffffff)
            return std::unexpected(Error(ErrorCategory::Graphics, 62, "Invalid DXR alpha dispatch input."));
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> commands;
        auto hr = nativeCommands->QueryInterface(IID_PPV_ARGS(&commands));
        if (FAILED(hr)) return std::unexpected(MakeDirectXError(62, hr, "DXR alpha Command List4 interface unavailable."));
        constants.dimensions[3] = 0; // Native Any-Hit never reads the masked raster shadow map.
        auto constantsAddress = backend.WriteConstants(frame, constants);
        if (!constantsAddress) return std::unexpected(std::move(constantsAddress.error()));

        const uint64_t hitBytes = (1 + masked.size()) * kAlphaHitRecord;
        const uint64_t totalBytes = kAlphaHitOffset + hitBytes;
        auto& table = alphaHitTables_[frame]; // This slot's fence is already complete.
        if (!table || table->GetDesc().Width < totalBytes) {
            auto allocated = CreateAlphaUpload(backend.device.Get(), totalBytes, table);
            if (!allocated) return allocated;
        }
        // Build all vectors before mapping. No allocation/validation can fail after recording AS.
        alphaSceneDraws_.clear();
        alphaSceneDraws_.reserve(count);
        alphaSceneDraws_.insert(alphaSceneDraws_.end(), opaque.begin(), opaque.end());
        alphaSceneDraws_.insert(alphaSceneDraws_.end(), masked.begin(), masked.end());
        alphaGroupOffsets_.assign(count, 0);
        forceNonOpaque_.assign(count, 0);
        uint8_t* mapped = nullptr;
        const D3D12_RANGE noReads {0, 0};
        hr = table->Map(0, &noReads, reinterpret_cast<void**>(&mapped));
        if (FAILED(hr)) {
            alphaSceneDraws_.clear();
            return std::unexpected(MakeDirectXError(62, hr, "DXR alpha hit table Map failed."));
        }
        std::memset(mapped, 0, static_cast<size_t>(totalBytes));
        std::memcpy(mapped, alphaIdentifiers_[0].data(), alphaIdentifiers_[0].size());
        std::memcpy(mapped + kFixedRecord, alphaIdentifiers_[1].data(), alphaIdentifiers_[1].size());
        std::memcpy(mapped + kAlphaHitOffset, alphaIdentifiers_[2].data(), alphaIdentifiers_[2].size());
        for (size_t i = 0; i < masked.size(); ++i) {
            const auto& draw = masked[i];
            const auto geometry = RayTracingScene::GetStaticHitGeometry(draw);
            if (!geometry.vertices || !geometry.indices) {
                table->Unmap(0, nullptr);
                alphaSceneDraws_.clear();
                return std::unexpected(Error(ErrorCategory::Graphics, 62, "DXR alpha requires a supported static MASK primitive."));
            }
            const size_t instance = opaque.size() + i;
            alphaGroupOffsets_[instance] = static_cast<uint32_t>(i + 1);
            forceNonOpaque_[instance] = 1;
            auto* record = mapped + kAlphaHitOffset + (i + 1) * kAlphaHitRecord;
            const AlphaHitConstants local {{geometry.firstIndex, geometry.vertexOffset, geometry.indexStride, geometry.vertexStride},
                {draw.alphaTexture, draw.alphaSampler}, draw.alphaCutoff, draw.alphaFactor, draw.uvTransform, draw.projection};
            std::memcpy(record, alphaIdentifiers_[3].data(), alphaIdentifiers_[3].size());
            std::memcpy(record + 32, &geometry.vertices, sizeof(geometry.vertices));
            std::memcpy(record + 40, &geometry.indices, sizeof(geometry.indices));
            std::memcpy(record + 48, &local, sizeof(local));
        }
        const D3D12_RANGE writes {0, static_cast<SIZE_T>(totalBytes)};
        table->Unmap(0, &writes);
        auto updated = scene_.Update(commands.Get(), frame, alphaSceneDraws_, alphaGroupOffsets_, forceNonOpaque_);
        alphaSceneDraws_.clear(); // Never retain the caller's spans past this recording.
        if (!updated) return updated;
        recording_ = true;
        commands->SetComputeRootSignature(backend.root.Get());
        commands->SetComputeRootConstantBufferView(0, *constantsAddress);
        commands->SetComputeRootShaderResourceView(1, scene_.GetTlasAddress(frame));
        commands->SetPipelineState1(alphaPipeline_.Get());
        const auto base = table->GetGPUVirtualAddress();
        D3D12_DISPATCH_RAYS_DESC dispatch {};
        dispatch.RayGenerationShaderRecord = {base, kFixedRecord};
        dispatch.MissShaderTable = {base + kFixedRecord, kFixedRecord, kFixedRecord};
        dispatch.HitGroupTable = {base + kAlphaHitOffset, hitBytes, kAlphaHitRecord};
        dispatch.Width = backend.mask.width; dispatch.Height = backend.mask.height; dispatch.Depth = 1;
        commands->DispatchRays(&dispatch);
        return {};
    }
	void RayTracedShadowTechnique::Shutdown(ShadowBackend&) noexcept {
		scene_.Shutdown(); shaderTable_.Reset(); pipeline_.Reset();
        alphaHitTables_.clear(); alphaPipeline_.Reset();
        alphaSceneDraws_.clear(); alphaGroupOffsets_.clear(); forceNonOpaque_.clear();
	}
	void RayTracedShadowTechnique::CompleteRecording(const bool submitted, const uint32_t frame) noexcept {
		if(recording_ && !submitted) scene_.InvalidateRecording(frame);
		recording_ = false;
	}
}
