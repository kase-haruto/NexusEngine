#include "OpticalBackend.h"
#include <algorithm>
#include <array>
#include <execution>
#include <cmath>
#include <cstring>
#include <limits>
#include <chrono>
#include <Windows.h>
#include <new>
#include <unordered_set>
#include "Graphics/Core/CommandQueue.h"
#include "Graphics/Descriptor/BindlessDescriptorTable.h"
#include "Graphics/Renderer/GraphicsContext.h"
#include "Graphics/Renderer/GraphicsResourceFactory.h"
#include "Graphics/Resource/MeshResource.h"
#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Shader/Shader.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Foundation/Logging/Logger.h"
#include <fstream>
#include <format>

namespace NexusEngine {
	namespace {
        bool OpticalPreparationRequested() noexcept {
            // 比較試験で明示的に 0 を指定した場合のみ全件再構築する。
            static const bool enabled = [] {
                wchar_t value[2]{};
                return GetEnvironmentVariableW(L"NEXUS_TEST_OPTICAL_CACHE", value, 2) != 1 || value[0] != L'0';
            }();
            return enabled;
        }

        bool OpticalPreparationProfileRequested() noexcept {
            static const bool enabled = [] {
                wchar_t value[2]{};
                return GetEnvironmentVariableW(L"NEXUS_TEST_OPTICAL_CACHE_LOG", value, 2) == 1 && value[0] == L'1';
            }();
            return enabled;
        }

        bool ParallelOpticalComparisonRequested() noexcept {
            // 同じキャッシュ条件で逐次比較の計測結果を取得できるようにする。
            static const bool enabled = [] {
                wchar_t value[2]{};
                return GetEnvironmentVariableW(L"NEXUS_TEST_PARALLEL_OPTICS", value, 2) != 1 || value[0] != L'0';
            }();
            return enabled;
        }
		Result<void> UploadBuffer(ID3D12Device* device, uint64_t size, Microsoft::WRL::ComPtr<ID3D12Resource>& buffer) {
			D3D12_HEAP_PROPERTIES heap {}; heap.Type = D3D12_HEAP_TYPE_UPLOAD;
			D3D12_RESOURCE_DESC desc {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = size; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
			desc.SampleDesc.Count = 1; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			const auto hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer));
			if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical upload/table buffer allocation failed."));
			return {};
		}
		void OutputBarrier(ID3D12GraphicsCommandList* commands, ID3D12Resource* output,
			D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
			if(before == after) return;
			D3D12_RESOURCE_BARRIER barrier {}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition = {output, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
			commands->ResourceBarrier(1, &barrier);
		}
	}
	Result<void> OpticalBackend::Initialize(void* device, CommandQueue* queue, BindlessDescriptorTable* bindless,
		GraphicsResourceFactory* factory, uint32_t frames, bool supported, const std::filesystem::path& shaders) {
		if(!device || !queue || !bindless || !factory || !frames)
			return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical backend dependencies missing."));
		queue_ = queue; bindless_ = bindless; supported_ = supported; shaders_ = shaders;
		if(!supported_) return {};
		const auto hr = static_cast<ID3D12Device*>(device)->QueryInterface(IID_PPV_ARGS(&device_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical Device5 unavailable."));
		metadata_.resize(frames); hitTables_.resize(frames); activeGenerations_.resize(frames);
        if (OpticalPreparationRequested()) {
            preparationCache_.Configure(frames);
        }
		auto result = factory->CreateConstantBuffer(constants_, sizeof(Constants));
		if(!result) return result;
		result=factory->CreateConstantBuffer(probeConstants_,sizeof(Constants));if(!result) return result;
		result=ddgi_.Initialize(device_.Get(),queue_,bindless_,*factory,shaders_);if(!result) return result;
		result=InitializeTimings(frames);if(!result) return result;
		return scene_.Initialize(device_.Get(), frames);
	}
	Result<void> OpticalBackend::InitializeTimings(uint32_t frames) {
		auto hr=queue_->GetNativeQueue()->GetTimestampFrequency(&timestampFrequency_);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"GPU timestamp frequency unavailable."));
		D3D12_QUERY_HEAP_DESC query{};query.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;query.Count=frames*5;
		hr=device_->CreateQueryHeap(&query,IID_PPV_ARGS(&timingQueries_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"GPU timing query allocation failed."));
		D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;
		D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;desc.Width=frames*5*sizeof(uint64_t);
		desc.Height=1;desc.DepthOrArraySize=1;desc.MipLevels=1;desc.SampleDesc.Count=1;desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		hr=device_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&timingReadback_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"GPU timing readback allocation failed."));
		timingReady_.assign(frames,0);timingRecorded_.assign(frames,0);return {};
	}
	void OpticalBackend::BeginTimings(ID3D12GraphicsCommandList* commands,uint32_t frame) {
		// The frame slot is already fence-complete, like metadata_[frame]. Never wait for profiling.
		if(timingReady_[frame]) {
			const SIZE_T begin=frame*5*sizeof(uint64_t);D3D12_RANGE range{begin,begin+5*sizeof(uint64_t)};
			void* data=nullptr;
			if(SUCCEEDED(timingReadback_->Map(0,&range,&data))) {
				std::array<uint64_t,5> ticks{};std::memcpy(ticks.data(),static_cast<uint8_t*>(data)+begin,sizeof(ticks));
				D3D12_RANGE written{0,0};timingReadback_->Unmap(0,&written);
				for(size_t i=0;i<4;++i) timings_.milliseconds[i]=static_cast<float>(static_cast<double>(ticks[i+1]-ticks[i])*1000.0/static_cast<double>(timestampFrequency_));
				timings_.valid=true;
			}
		}
		timingReady_[frame]=0;timingRecorded_[frame]=0;
		commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,frame*5);
	}
	void OpticalBackend::ResolveTimings(ID3D12GraphicsCommandList* commands,uint32_t frame) {
		commands->ResolveQueryData(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,frame*5,5,timingReadback_.Get(),frame*5*sizeof(uint64_t));
		timingRecorded_[frame]=1;
	}
	Result<void> OpticalBackend::CreatePipeline(const std::vector<std::string>& graphs) {
		Shader shader;
        ShaderCompileDesc compile{shaders_ / L"RayTracing/Optical.hlsl", L"", L"lib_6_6"};
        if (!graphs.empty()) {
            std::ifstream optical(NativeFilePath(compile.sourcePath), std::ios::binary);
            if (!optical) {
                return std::unexpected(Error(ErrorCategory::Graphics, 70, "Could not open the optical shader source."));
            }
            // Graph ごとの補助関数を隔離し、Closest Hit から同じ評価関数を呼び出す。
            auto& source = compile.sourceText;
            source = "#define NEXUS_GRAPH_RAY 1\n#include \"../Primitive/PrimitiveGraphProjection.hlsli\"\n";
            constexpr std::string_view header = "#define NEXUS_GRAPH_PIXEL 1\n";
            constexpr std::string_view projection = "#include \"PrimitiveGraphProjection.hlsli\"\n";
            constexpr std::string_view tail = "\n#include \"Primitive.PS.hlsl\"\n";
            for (size_t index = 0; index < graphs.size(); ++index) {
                auto graph = std::string_view(graphs[index]);
                if (!graph.starts_with(header) || !graph.ends_with(tail)) {
                    return std::unexpected(Error(ErrorCategory::Graphics, 70, "Unrecognized graph shader source."));
                }
                graph.remove_prefix(header.size());
                graph.remove_suffix(tail.size());
                auto body = std::string(graph);
                if (const auto include = body.find(projection); include != std::string::npos) {
                    body.erase(include, projection.size());
                }
                source += std::format("namespace Graph{} {{\n{}\n}}\n", index, body);
            }
            source += "#define NEXUS_RAY_GRAPH_CASES \\\n";
            for (size_t index = 0; index < graphs.size(); ++index) {
                source += std::format("case {}: return Graph{}::NexusEvaluateMaterial(NEXUS_RAY_GRAPH_ARGUMENTS); \\\n", index + 1, index);
            }
            source += "\n";
            source.append(std::istreambuf_iterator<char>(optical), {});
            compile.includeDirectories = {shaders_ / L"RayTracing"};
            compile.cacheAcrossLaunches = true;
        }
		auto result = shader.Initialize(compile, ShaderStage::RayTracingLibrary);
		if(!result) return result;
		for(const auto& binding : shader.GetMetadata().resources) {
			const bool valid = (binding.type == ShaderResourceType::ConstantBuffer && binding.bindPoint == 0 && binding.constantBufferSize <= sizeof(Constants)) ||
				(binding.type == ShaderResourceType::ConstantBuffer && binding.bindPoint == 1 && binding.constantBufferSize <= 16) ||
				(binding.type == ShaderResourceType::AccelerationStructure && binding.bindPoint == 0) ||
				(binding.type == ShaderResourceType::ByteAddressBuffer && (binding.bindPoint == 1 || binding.bindPoint == 2));
			if(!valid || binding.registerSpace != 0 || binding.bindCount != 1)
				return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical shader/root contract mismatch."));
		}
		D3D12_ROOT_PARAMETER1 params[3] {};
		for(uint32_t i = 0; i < 3; ++i) {
			params[i].ParameterType = i == 0 ? D3D12_ROOT_PARAMETER_TYPE_CBV : D3D12_ROOT_PARAMETER_TYPE_SRV;
			params[i].Descriptor.ShaderRegister = i == 0 ? 0 : i - 1;
			params[i].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
		}
		D3D12_VERSIONED_ROOT_SIGNATURE_DESC root {}; root.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
		root.Desc_1_1.NumParameters = 3; root.Desc_1_1.pParameters = params;
		root.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED | D3D12_ROOT_SIGNATURE_FLAG_SAMPLER_HEAP_DIRECTLY_INDEXED;
		Microsoft::WRL::ComPtr<ID3DBlob> serialized, errors;
		auto hr = D3D12SerializeVersionedRootSignature(&root, &serialized, &errors);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical root serialization failed."));
		hr = device_->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&root_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical root creation failed."));
        // Local hit recordは頂点VAと形状番号を保持する。変形頂点はFrame別に切り替わる。
        D3D12_ROOT_PARAMETER1 localParameters[2] {};
        localParameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        localParameters[0].Descriptor = {2, 0, D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE};
        localParameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        localParameters[1].Constants = {1, 0, 1};
        root.Desc_1_1.NumParameters = 2;
        root.Desc_1_1.pParameters = localParameters;
		root.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_LOCAL_ROOT_SIGNATURE;
		hr = D3D12SerializeVersionedRootSignature(&root, &serialized, &errors);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical local root serialization failed."));
		Microsoft::WRL::ComPtr<ID3D12RootSignature> localRoot;
		hr = device_->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&localRoot));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical local root creation failed."));
		const wchar_t* names[] {L"OpticalRaygen", L"OpticalMiss", L"OpticalHit", L"DDGIProbeRaygen", L"OpticalAlphaHit"};
		D3D12_EXPORT_DESC exports[5] {}; for(size_t i = 0; i < 5; ++i) exports[i].Name = names[i];
		const auto bytes = shader.GetBytecode();
		D3D12_DXIL_LIBRARY_DESC library {{bytes.data(), bytes.size()}, 5, exports};
		D3D12_HIT_GROUP_DESC hit {}; hit.HitGroupExport = L"OpticalHitGroup";
		hit.Type = D3D12_HIT_GROUP_TYPE_TRIANGLES; hit.ClosestHitShaderImport = L"OpticalHit";
        hit.AnyHitShaderImport = L"OpticalAlphaHit";
		// raygenで経路を反復する。交差shaderはレイを生成しないため再帰深度は1のまま。
		D3D12_RAYTRACING_SHADER_CONFIG config {108, 8};
		D3D12_RAYTRACING_PIPELINE_CONFIG pipelineConfig {1};
		ID3D12RootSignature* global = root_.Get();
		ID3D12RootSignature* local = localRoot.Get();
		const wchar_t* localExports[] {L"OpticalHitGroup"};
		D3D12_SUBOBJECT_TO_EXPORTS_ASSOCIATION association {}; association.NumExports = 1; association.pExports = localExports;
		D3D12_STATE_SUBOBJECT objects[] {
			{D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &library},
			{D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP, &hit},
			{D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &config},
			{D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global},
			{D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipelineConfig},
			{D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE, &local},
			{D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION, &association}};
		association.pSubobjectToAssociate = &objects[5];
		D3D12_STATE_OBJECT_DESC desc {D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, 7, objects};
		hr = device_->CreateStateObject(&desc, IID_PPV_ARGS(&pipeline_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical DXR StateObject creation failed."));
		Microsoft::WRL::ComPtr<ID3D12StateObjectProperties> props; hr = pipeline_.As(&props);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical StateObject properties unavailable."));
		result = UploadBuffer(device_.Get(), 256, shaderTable_); if(!result) return result;
		void* mapped = nullptr; const D3D12_RANGE noReads {0, 0};
		hr = shaderTable_->Map(0, &noReads, &mapped);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical ShaderTable Map failed."));
		std::memset(mapped, 0, 256);
		const wchar_t* tableNames[] {L"OpticalRaygen", L"OpticalMiss", L"OpticalHitGroup",L"DDGIProbeRaygen"};
		for(size_t i = 0; i < 4; ++i) {
			const void* identifier = props->GetShaderIdentifier(tableNames[i]);
			if(!identifier) { shaderTable_->Unmap(0, nullptr); return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical shader identifier missing.")); }
			// 32byteの識別子を64byte境界へ配置する。raygen・missのレコードは固定し、
			// hit識別子とb1の形状番号はフレーム別テーブルへ複写する。
			std::memcpy(static_cast<uint8_t*>(mapped) + i * 64, identifier, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
			if(i == 2) std::memcpy(hitIdentifier_.data(), identifier, hitIdentifier_.size());
		}
		shaderTable_->Unmap(0, nullptr); pipelineReady_ = true; return {};
	}
	Result<void> OpticalBackend::CreateReflectionFilter() {
		if(filterPipeline_) return {};
		D3D12_ROOT_PARAMETER parameter{};
		parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
		parameter.Constants = {0,0,6};
		D3D12_ROOT_SIGNATURE_DESC desc{1,&parameter,0,nullptr,D3D12_ROOT_SIGNATURE_FLAG_CBV_SRV_UAV_HEAP_DIRECTLY_INDEXED};
		Microsoft::WRL::ComPtr<ID3DBlob> blob,error;
		auto hr = D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error);
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"Reflection filter root serialization failed."));
		hr = device_->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&filterRoot_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"Reflection filter root creation failed."));
		auto code = ShaderCompiler{}.Compile({shaders_/L"RayTracing/ReflectionFilter.CS.hlsl",L"main",L"cs_6_6"});
		if(!code) return std::unexpected(std::move(code.error()));
		D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
		pipeline.pRootSignature=filterRoot_.Get(); pipeline.CS={code->data(),code->size()};
		hr = device_->CreateComputePipelineState(&pipeline,IID_PPV_ARGS(&filterPipeline_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70,hr,"Reflection filter PSO creation failed."));
		return {};
	}
	void OpticalBackend::ReleaseOutput() noexcept {
		for(auto& view : {&outputSrv_, &outputUav_, &giSrv_, &giUav_, &reflectionSrv_, &reflectionUav_, &guideSrv_, &guideUav_}) {
			if(view->IsValid()) { auto result = bindless_->Retire(*view, queue_->GetCompletedFenceValue()); if(!result) NEXUS_LOG_ERROR("Optics", result.error().GetMessageText()); *view = {}; }
		}
		bindless_->CollectGarbage(queue_->GetCompletedFenceValue()); output_.Reset(); giOutput_.Reset(); reflection_.Reset(); reflectionGuide_.Reset();
	}
	Result<void> OpticalBackend::Resize(uint32_t width, uint32_t height) {
		if(output_ && outputSrv_.IsValid() && outputUav_.IsValid() && giOutput_ && giSrv_.IsValid() && giUav_.IsValid() && reflection_ && reflectionGuide_ && reflectionSrv_.IsValid() && reflectionUav_.IsValid() && guideSrv_.IsValid() && guideUav_.IsValid() && output_->GetDesc().Width == width && output_->GetDesc().Height == height) return {};
		auto wait = queue_->WaitForIdle(); if(!wait) return wait;
		ReleaseOutput();
		D3D12_RESOURCE_DESC desc {}; desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = width; desc.Height = height; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; desc.SampleDesc.Count = 1; desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
		D3D12_HEAP_PROPERTIES heap {}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		const auto hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&output_));
		if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical radiance texture allocation failed."));
		state_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
		D3D12_SHADER_RESOURCE_VIEW_DESC srv {}; srv.Format = desc.Format;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = 1;
		auto view = bindless_->CreateShaderResourceView(output_.Get(), srv); if(!view) return std::unexpected(std::move(view.error())); outputSrv_ = *view;
		D3D12_UNORDERED_ACCESS_VIEW_DESC uav {}; uav.Format = desc.Format; uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
		view = bindless_->CreateUnorderedAccessView(output_.Get(), nullptr, uav); if(!view) return std::unexpected(std::move(view.error())); outputUav_ = *view;
		// 二つの出力で画面寸法・遷移・記録破棄時の復元を共有する。
		// 所有者も揃え、GI用のTLAS再生成やScene再走査を増やさない。
		const auto giCreated = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&giOutput_));
		if(FAILED(giCreated)) return std::unexpected(MakeDirectXError(70, giCreated, "Diffuse GI texture allocation failed."));
		view = bindless_->CreateShaderResourceView(giOutput_.Get(), srv); if(!view) return std::unexpected(std::move(view.error())); giSrv_ = *view;
		view = bindless_->CreateUnorderedAccessView(giOutput_.Get(), nullptr, uav); if(!view) return std::unexpected(std::move(view.error())); giUav_ = *view;
		for(uint32_t index=0;index<2;++index) {
			auto& resource=index==0?reflection_:reflectionGuide_;
			desc.Format=index==0?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R32G32B32A32_FLOAT;
			auto created=device_->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&resource));
			if(FAILED(created)) return std::unexpected(MakeDirectXError(70,created,"Reflection filter texture allocation failed."));
			srv.Format=desc.Format; uav.Format=desc.Format;
			view=bindless_->CreateShaderResourceView(resource.Get(),srv);if(!view) return std::unexpected(std::move(view.error()));
			(index==0?reflectionSrv_:guideSrv_)=*view;
			view=bindless_->CreateUnorderedAccessView(resource.Get(),nullptr,uav);if(!view) return std::unexpected(std::move(view.error()));
			(index==0?reflectionUav_:guideUav_)=*view;
		}
		return {};
	}
	Result<OpticalBackend::GeometryViews*> OpticalBackend::GetViews(const MeshResource& mesh) {
		const auto generation = mesh.GetGeometryGeneration();
		if(auto found = views_.find(generation); found != views_.end()) return &found->second;
		if(mesh.vertexBuffer_.GetStride() != sizeof(ModelVertex))
			return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical hit attributes require ModelVertex layout."));
		auto& views = views_[generation];
		views.indices = static_cast<ID3D12Resource*>(mesh.indexBuffer_.GetNativeResource());
		D3D12_SHADER_RESOURCE_VIEW_DESC desc {}; desc.Format = DXGI_FORMAT_R32_TYPELESS;
		desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER; desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
        desc.Buffer.NumElements = static_cast<UINT>(views.indices->GetDesc().Width / 4);
        auto view = bindless_->CreateShaderResourceView(views.indices.Get(), desc);
		if(!view) { ReleaseViews(views); views_.erase(generation); return std::unexpected(std::move(view.error())); } views.indexView = *view;
		return &views;
	}
	Result<ShaderResourceRef> OpticalBackend::Render(GraphicsContext& context, void* nativeCommands, const Matrix4x4& vp,
		const DirectionalLightData& light, std::span<const OpticalDrawItem> draws,
		std::span<const OpticalSurfaceMaterial> materials, const OpticalSettings& settings, const std::array<float, 3>& ambientIrradiance, const EnvironmentDrawData& environment, const GlobalIlluminationSettings& gi, const BakedLightingDrawData& baked, const DDGISettings& ddgi) {
        const uint32_t frame = context.GetFrameIndex();
        const bool cacheRequested = OpticalPreparationRequested();
        const bool cacheCandidate = cacheRequested && supported_ && settings.enabled &&
            settings.metallicReflections && !gi.enabled;
        const auto cpuStart = cacheRequested ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const auto recordPreparation = [&](const char* mode, bool reused, bool rebuilt) {
            if (!cacheRequested) {
                return;
            }
            const double elapsed = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - cpuStart).count();
            preparationCache_.RecordStatistics(reused, rebuilt, elapsed);
            const auto& stats = preparationCache_.GetStatistics();
            if (OpticalPreparationProfileRequested() && (stats.checked == 1 || stats.checked % 120 == 0)) {
                NEXUS_LOG_INFO("Optics.Preparation", std::format(
                    "CPU preparation mode={} checked={} reused={} rebuilt={} bypassed={} last_ms={:.3f}",
                    mode, stats.checked, stats.reused, stats.rebuilt, stats.bypassed, stats.lastCpuMilliseconds));
            }
        };
        auto drawView = [](const OpticalDrawItem& draw) noexcept -> OpticalPreparationDrawView {
            const auto* mesh = draw.geometry.mesh;
            if (!mesh || !mesh->IsInitialized()) {
                return {draw, 0, {}};
            }
            return {draw, mesh->GetGeometryGeneration(), mesh->GetSubmeshes()};
        };
        // Allocator slot の Fence は GraphicsSystem で待機済み。比較中は現在のスロットを読める。
        const auto canReuseSlot = [&] {
            return preparationCache_.SlotReady(frame) && pipelineReady_ &&
                frame < metadata_.size() && metadata_[frame] && hitTables_[frame] && scene_.GetTlasAddress(frame) != 0;
        };
        constexpr uint8_t transformChanged = 1;
        constexpr uint8_t hasSkin = 2;
        std::vector<uint8_t> differences;
        bool matches = cacheCandidate && preparationCache_.MatchesMaterials(draws.size(), materials);
        if (matches) {
            struct DrawRange {
                size_t begin;
                size_t end;
            };
            const auto& cache = preparationCache_;
            const auto& rayScene = scene_;
            const auto matchesRange = [&](const DrawRange& range) noexcept {
                for (size_t i = range.begin; i < range.end; ++i) {
                    const auto& draw = draws[i];
                    if (!cache.MatchesSurface(i, drawView(draw))) {
                        return false;
                    }
                    if (!differences.empty()) {
                        const auto& geometry = draw.geometry;
                        const bool changed = !rayScene.MatchesTransform(frame, i, geometry.world);
                        const bool skinned = !geometry.jointPalette.empty();
                        differences[i] = static_cast<uint8_t>((changed ? transformChanged : 0) | (skinned ? hasSkin : 0));
                    }
                }
                return true;
            };
            if (draws.size() >= 4096 && ParallelOpticalComparisonRequested()) {
                if (canReuseSlot()) {
                    differences.resize(draws.size());
                }
                // 描画入力とキャッシュを読み取るだけの連続範囲を割り当てる。
                // 差分フラグは範囲ごとに独立し、全範囲が一致した場合にだけ使用する。
                std::array<DrawRange, 8> ranges{};
                const size_t chunkSize = draws.size() / ranges.size();
                const size_t remainder = draws.size() % ranges.size();
                size_t begin = 0;
                for (size_t i = 0; i < ranges.size(); ++i) {
                    const size_t end = begin + chunkSize + (i < remainder);
                    ranges[i] = {begin, end};
                    begin = end;
                }
                matches = std::all_of(std::execution::par, ranges.cbegin(), ranges.cend(), matchesRange);
            } else {
                matches = matchesRange({0, draws.size()});
            }
        }
        std::vector<size_t> graphDraws;
        std::vector<std::string_view> graphs;
        const auto graphSource = [](const OpticalDrawItem& draw) -> const std::string& {
            return draw.graph.parameters[3] ? draw.graph.program->dynamicSwitchSource : draw.graph.program->pixelSource;
        };
        const auto collectGraphs = [&] {
            std::unordered_set<const std::string*> seenSources;
            std::unordered_set<std::string_view> uniqueSources;
            for (size_t i = 0; i < draws.size(); ++i) {
                if (draws[i].graph.program) {
                    graphDraws.push_back(i);
                    const auto& source = graphSource(draws[i]);
                    if (seenSources.insert(&source).second && uniqueSources.insert(source).second) {
                        graphs.push_back(source);
                    }
                }
            }
            std::ranges::sort(graphs);
        };
        bool collectedGraphs = false;
        if (matches && !pipelineGraphs_.empty()) {
            collectGraphs();
            collectedGraphs = true;
            // Graphのstate objectが変わると、全スロットのhit identifierを作り直す。
            matches = std::ranges::equal(graphs, pipelineGraphs_);
        }
        if (cacheRequested && !matches) {
            preparationCache_.Invalidate();
        }
        // BLAS/TLAS とヒットテーブルは前回提出したスロットの所有を維持する。
        bool reusePreparation = matches && (!differences.empty() || canReuseSlot());
        // カメラ・照明・DDGI は毎回更新する。形状と材質が一致した場合だけ
        // スロットごとの移動差分を収集し、別スロットで進行中の GPU 入力には触れない。
        std::vector<RayTracingScene::RigidChange> changes;
        std::vector<RayTracingScene::SkinChange> skins;
        if (reusePreparation) {
            for (size_t index = 0; index < draws.size(); ++index) {
                const uint8_t flags = differences.empty() ? 0 : differences[index];
                if (!differences.empty() && flags == 0) {
                    continue;
                }
                const auto& geometry = draws[index].geometry;
                const bool skinned = differences.empty() ? !geometry.jointPalette.empty() : (flags & hasSkin) != 0;
                if (skinned) {
                    if (!scene_.CanUpdateSkin(frame, index)) {
                        reusePreparation = false;
                        changes.clear();
                        skins.clear();
                        break;
                    }
                    skins.push_back({index, &geometry});
                }
                const bool changed = differences.empty() ? !scene_.MatchesTransform(frame, index, geometry.world)
                    : (flags & transformChanged) != 0;
                if (changed) {
                    changes.push_back({index, geometry.world});
                }
            }
        }
        if (!reusePreparation || !changes.empty() || !skins.empty()) {
            // 途中失敗や記録破棄後に部分更新したメタデータを再使用しない。
            preparationCache_.InvalidateSlot(frame);
        }
        bool optical = false;
        bool localReflections = reusePreparation;
        bool canCaptureSnapshot = cacheCandidate && !matches;
        if (!reusePreparation) {
			// Unused materials in the shared asset must not enable a full-screen ray/filter pass.
			for(const auto& draw:draws) {
				if(!draw.geometry.mesh || !draw.geometry.mesh->IsInitialized())
					return std::unexpected(Error(ErrorCategory::Graphics,70,"Optical mesh is invalid."));
                const auto& ranges = draw.geometry.mesh->GetSubmeshes();
                // 既存の材質走査に合わせ、動的な Draw が一つでもあれば CPU キーの
                // スナップショット構築前に止める。静的パスの判定や描画値は変えない。
                if (canCaptureSnapshot && !OpticalPreparationCache::CanCaptureDraw(
                    {draw, draw.geometry.mesh->GetGeometryGeneration(), ranges})) {
                    canCaptureSnapshot = false;
                }
				for(const auto& sub:ranges) {
					if(sub.materialSlot>=materials.size()) return std::unexpected(Error(ErrorCategory::Graphics,70,"Optical material slot out of range."));
					auto m=materials[sub.materialSlot];
                    if (draw.assetSurface.AppliesTo(sub.materialSlot, draw.materialBegin)) {
                        draw.assetSurface.Apply(m.color, m.pbr, m.emissiveOcclusion);
                    }
                    if(draw.material.AppliesTo(sub.materialSlot, draw.materialBegin))
                        draw.material.Apply(m.color, m.pbr, m.emissiveOcclusion);
                    if (draw.slotMaterialOverrides) {
                        const auto layer = draw.slotMaterialOverrides->find(sub.materialSlot - draw.materialBegin);
                        if (layer != draw.slotMaterialOverrides->end()) {
                            layer->second.Apply(m.color, m.pbr, m.emissiveOcclusion);
                        }
                    }
                    if (draw.dynamicMaterial && sub.materialSlot == draw.materialBegin + static_cast<uint32_t>(draw.assetSurface.slot)) {
                        draw.dynamicMaterial->Apply(m.color, m.pbr, m.emissiveOcclusion);
                    }
					localReflections|=settings.enabled && settings.metallicReflections && m.pbr[0]>0 && (m.pbr[1]<.5f || m.metallicRoughnessTexture.IsValid());
					optical|=m.optics.IsOptical();
				}
			}
        }
        const bool hasAuthoredOptics = optical;
		optical|=localReflections;
        if (((!settings.enabled || !optical) && !gi.enabled && !ddgi.enabled) || draws.empty()) {
            recordPreparation("no-optical-pass", false, false);
            return ShaderResourceRef {};
        }
		if(!supported_) {
            recordPreparation("no-dxr", false, false);
			if(!warned_) { NEXUS_LOG_WARNING("Optics", "DXR GI/optical rendering unavailable; using raster/IBL fallback."); warned_ = true; }
			return ShaderResourceRef {};
		}
        // 一致済みのキャッシュ内の材質は初回生成時に全件検証済み。
        if (!reusePreparation) {
			for(const auto& material : materials) {
				const auto& o = material.optics;
				if(!std::isfinite(o.reflectivity) || o.reflectivity < 0 || o.reflectivity > 1 ||
					!std::isfinite(o.transmission) || o.transmission < 0 || o.transmission > 1 ||
					!std::isfinite(o.indexOfRefraction) || o.indexOfRefraction < 1 || o.indexOfRefraction > 3)
					return std::unexpected(Error(ErrorCategory::Graphics, 70, "Invalid optical material coefficients."));
				for(float value : o.absorption) if(!std::isfinite(value) || value < 0)
					return std::unexpected(Error(ErrorCategory::Graphics, 70, "Invalid absorption coefficient."));
			}
        }
		const auto inverse = TryInverse(vp);
		if(!inverse) return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical camera matrix is singular."));
        if (!reusePreparation) {
            if (!collectedGraphs) {
                collectGraphs();
            }
            if (!pipelineReady_ || !std::ranges::equal(graphs, pipelineGraphs_)) {
                preparationCache_.Invalidate();
                if (pipelineReady_) {
                    // 旧 state object とシェーダーテーブルを参照するフレームの完了を待つ。
                    const auto idle = queue_->WaitForIdle();
                    if (!idle) {
                        return std::unexpected(idle.error());
                    }
                }
                pipelineReady_ = false;
                std::vector<std::string> sources;
                sources.reserve(graphs.size());
                for (const auto graph : graphs) {
                    sources.emplace_back(graph);
                }
                auto result = CreatePipeline(sources);
                if (!result) {
                    return std::unexpected(result.error());
                }
                pipelineGraphs_ = std::move(sources);
                if (!pipelineGraphs_.empty()) {
                    NEXUS_LOG_INFO("Optics", "Material Graph evaluators installed in the DXR hit pipeline.");
                }
            }
        }
		const bool screenPass=(settings.enabled && optical) || gi.enabled;
		if(localReflections) {auto filter=CreateReflectionFilter();if(!filter) return std::unexpected(std::move(filter.error()));}
		if(screenPass) {auto resized = Resize(context.GetRenderWidth(), context.GetRenderHeight()); if(!resized) return std::unexpected(std::move(resized.error()));}
		if(ddgi.enabled) {auto prepared=ddgi_.Prepare(ddgi);if(!prepared) return std::unexpected(std::move(prepared.error()));}
        size_t instanceBytes = 0;
        uint64_t hitTableBytes = 0;
        bool hasAlphaGeometry = false;
        const D3D12_RANGE noReads{0, 0};
        void* mapped = nullptr;
        auto& data = metadata_.at(frame);
        auto& hitTable = hitTables_.at(frame);
        const auto setGraphMetadata = [&](GeometryData& geometry, const OpticalDrawItem& draw) {
            const auto entry = std::ranges::lower_bound(pipelineGraphs_, graphSource(draw));
            geometry.graphParameters = draw.graph.parameters;
            geometry.graphParameters[2] = static_cast<uint32_t>(entry - pipelineGraphs_.begin() + 1);
            geometry.graphBaseColor = draw.graph.baseColor;
            geometry.graphPbr = draw.graph.pbr;
            geometry.graphEmissive = draw.graph.emissive;
            geometry.graphCamera = draw.graph.camera;
            geometry.graphTint = draw.tint;
        };
        if (reusePreparation) {
            instanceBytes = preparationCache_.InstanceBytes();
            hitTableBytes = preparationCache_.HitTableBytes();
            hasAlphaGeometry = preparationCache_.HasAlpha();
            if (!graphDraws.empty()) {
                // 現在のスロットのGraph領域だけを上書きし、通常材質とhit tableは保持する。
                const auto hr = data->Map(0, &noReads, &mapped);
                if (FAILED(hr)) {
                    return std::unexpected(MakeDirectXError(70, hr, "Graph optical metadata Map failed."));
                }
                constexpr size_t graphOffset = offsetof(GeometryData, graphParameters);
                for (const size_t drawIndex : graphDraws) {
                    const auto& draw = draws[drawIndex];
                    size_t geometryIndex = preparationCache_.FirstSubmesh(drawIndex);
                    for (const auto& submesh : draw.geometry.mesh->GetSubmeshes()) {
                        const size_t offset = instanceBytes + geometryIndex * sizeof(GeometryData) + graphOffset;
                        ++geometryIndex;
                        if (!draw.assetSurface.AppliesTo(submesh.materialSlot, draw.materialBegin)) {
                            continue;
                        }
                        GeometryData geometry;
                        setGraphMetadata(geometry, draw);
                        if (draw.assetUnlit) {
                            geometry.graphParameters[3] |= 8;
                        }
                        if (draw.geometry.materialSlot == submesh.materialSlot) {
                            if (draw.geometry.alphaBlend) {
                                geometry.graphParameters[3] |= 4;
                            } else if (draw.geometry.alphaCutoff >= 0) {
                                geometry.graphParameters[3] |= 2;
                            }
                        }
                        std::memcpy(static_cast<uint8_t*>(mapped) + offset,
                            reinterpret_cast<const uint8_t*>(&geometry) + graphOffset, sizeof(GeometryData) - graphOffset);
                    }
                }
                data->Unmap(0, nullptr);
            }
        } else {
			instances_.clear(); geometries_.clear(); accelerationDraws_.clear(); hitGroupOffsets_.clear();
			auto& active = activeGenerations_.at(context.GetFrameIndex()); active.clear();
			for(const auto& draw : draws) {
				const auto* mesh = draw.geometry.mesh;
				if(!mesh || !mesh->IsInitialized()) return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical mesh is invalid."));
				const auto worldInverse = TryInverse(draw.geometry.world);
				if(!worldInverse) return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical instance transform is singular."));
				auto views = GetViews(*mesh); if(!views) return std::unexpected(std::move(views.error()));
				active.push_back(mesh->GetGeometryGeneration());
				InstanceData instance; instance.normalTransform = Transpose(*worldInverse);
				hitGroupOffsets_.push_back(static_cast<uint32_t>(geometries_.size()));
				instance.geometryBase[0] = static_cast<uint32_t>(geometries_.size()); instances_.push_back(instance);
				accelerationDraws_.push_back(draw.geometry);
				for(const auto& submesh : mesh->GetSubmeshes()) {
					if(submesh.materialSlot >= materials.size()) return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical material slot out of range."));
					auto m = materials[submesh.materialSlot]; GeometryData geometry;
                    // Rasterと同じCPU値をFrame metadataへコピーし、共有Materialは書き換えない。
                    if (draw.assetSurface.AppliesTo(submesh.materialSlot, draw.materialBegin)) {
                        draw.assetSurface.Apply(m.color, m.pbr, m.emissiveOcclusion);
                        if (draw.graph.program) {
                            setGraphMetadata(geometry, draw);
                        }
                        if (draw.assetUnlit) {
                            geometry.graphParameters[3] |= 8;
                        }
                    }
                    if(draw.material.AppliesTo(submesh.materialSlot, draw.materialBegin))
                        draw.material.Apply(m.color, m.pbr, m.emissiveOcclusion);
                    if (draw.slotMaterialOverrides) {
                        const auto layer = draw.slotMaterialOverrides->find(submesh.materialSlot - draw.materialBegin);
                        if (layer != draw.slotMaterialOverrides->end()) {
                            layer->second.Apply(m.color, m.pbr, m.emissiveOcclusion);
                        }
                    }
                    if (draw.dynamicMaterial && submesh.materialSlot == draw.materialBegin + static_cast<uint32_t>(draw.assetSurface.slot)) {
                        draw.dynamicMaterial->Apply(m.color, m.pbr, m.emissiveOcclusion);
                    }
                    geometry.indices = {static_cast<uint32_t>(instances_.size() - 1), (*views)->indexView.index, mesh->vertexBuffer_.GetStride(),
						mesh->indexBuffer_.GetFormat() == IndexFormat::UInt32 ? 1U : 0U, submesh.firstIndex,
						static_cast<uint32_t>(submesh.vertexOffset), m.texture.index, m.sampler.index};
					for(size_t i = 0; i < 4; ++i) geometry.color[i] = m.color[i] * draw.tint[i];
					geometry.optical = {m.optics.reflectivity, m.optics.transmission, m.optics.indexOfRefraction, 0};
                    if (draw.geometry.materialSlot == submesh.materialSlot) {
                        if (draw.geometry.alphaBlend) {
                            geometry.graphParameters[3] |= 4;
                            hasAlphaGeometry = true;
                        } else if (draw.geometry.alphaCutoff >= 0) {
                            geometry.graphParameters[3] |= 2;
                            geometry.optical[3] = draw.geometry.alphaCutoff;
                            hasAlphaGeometry = true;
                        }
                    }
					geometry.pbr = m.pbr;
                    geometry.pbr[3] = materials[submesh.materialSlot].pbr[3];
                    geometry.uvTransform = draw.uvTransform;
                    geometry.textureProjection = draw.assetSurface.AppliesTo(submesh.materialSlot, draw.materialBegin) && draw.assetProjection[0] > 0 ?
                        draw.assetProjection : draw.textureProjection;
					geometry.emissiveOcclusion = m.emissiveOcclusion;
					geometry.extraMaps = {m.emissiveTexture.index, m.emissiveSampler.index, m.occlusionTexture.index, m.occlusionSampler.index};
					geometry.maps = {m.normalTexture.index, m.normalSampler.index, m.metallicRoughnessTexture.index, m.metallicRoughnessSampler.index};
					std::copy(m.optics.absorption.begin(), m.optics.absorption.end(), geometry.absorption.begin()); geometries_.push_back(geometry);
				}
			}
			instanceBytes = instances_.size() * sizeof(InstanceData);
			const size_t geometryBytes = geometries_.size() * sizeof(GeometryData);
			if(instanceBytes + geometryBytes > (std::numeric_limits<uint32_t>::max)())
				return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical metadata exceeds raw-address range."));
			if(!data || data->GetDesc().Width < instanceBytes + geometryBytes) {
				auto result = UploadBuffer(device_.Get(), instanceBytes + geometryBytes, data);
				if(!result) return std::unexpected(std::move(result.error()));
			}
			const auto hr = data->Map(0, &noReads, &mapped);
			if(FAILED(hr)) return std::unexpected(MakeDirectXError(70, hr, "Optical Frame metadata Map failed."));
			std::memcpy(mapped, instances_.data(), instanceBytes);
			std::memcpy(static_cast<uint8_t*>(mapped) + instanceBytes, geometries_.data(), geometryBytes); data->Unmap(0, nullptr);
			hitTableBytes = geometries_.size() * uint64_t(64);
			if(!hitTable || hitTable->GetDesc().Width < hitTableBytes) {
				auto result = UploadBuffer(device_.Get(), hitTableBytes, hitTable);
				if(!result) return std::unexpected(std::move(result.error()));
			}
			// 実行中の全フレームから参照されなくなった属性viewだけを回収する。
			// 通常更新時にQueueを停止せず、形状の世代交代による使用量を制限する。
			for(auto it = views_.begin(); it != views_.end();) {
				const bool retained = std::any_of(activeGenerations_.begin(), activeGenerations_.end(), [&](const auto& generations) {
					return std::find(generations.begin(), generations.end(), it->first) != generations.end();
				});
				if(!retained) { ReleaseViews(it->second); it = views_.erase(it); } else ++it;
			}
			bindless_->CollectGarbage(queue_->GetCompletedFenceValue());
        }
		Constants constants; constants.environment = environment; constants.inverseViewProjection = *inverse;
        constants.probeTrace[3] = hasAlphaGeometry ? 1U : 0U;
		constants.lightDirection = {light.direction[0], light.direction[1], light.direction[2], light.intensity};
		constants.lightColor = {light.color[0], light.color[1], light.color[2], 0};
		constants.indices = {outputUav_.index, static_cast<uint32_t>(instanceBytes), settings.maxBounces, settings.enabled ? 1U : 0U};
		constants.giOptions = {gi.enabled ? 1U : 0U, gi.samplesPerPixel, gi.maxBounces, giUav_.index};
		constants.giParameters[0] = gi.intensity;
		constants.reflectionTargets={reflectionUav_.index,guideUav_.index,localReflections?1U:0U,0};
		constants.bakedLighting = baked;
		constants.rays = {settings.rayBias, settings.rayDistance, static_cast<float>(settings.reflectionSamples), settings.metallicReflections ? 1.f : 0.f};
		std::copy(ambientIrradiance.begin(), ambientIrradiance.end(), constants.ambient.begin());
		Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> commands;
		const auto queried = static_cast<ID3D12GraphicsCommandList*>(nativeCommands)->QueryInterface(IID_PPV_ARGS(&commands));
		if(FAILED(queried)) return std::unexpected(MakeDirectXError(70, queried, "Optical CommandList4 unavailable."));
		// AS構築・描画より前に失敗し得る割り当てを済ませる。記録が破棄された場合は
		// 完了callbackでCPU状態を復元し、提出した資源はフレームFenceまで保持する。
		initialState_ = state_; recording_ = true;
		const uint32_t timingBase=context.GetFrameIndex()*5;
		BeginTimings(commands.Get(),context.GetFrameIndex());
        if (!changes.empty()) {
            // 法線用の逆転置行列だけを更新し、geometryBase と材質領域は保持する。
            const auto hr = data->Map(0, &noReads, &mapped);
            if (FAILED(hr)) {
                return std::unexpected(MakeDirectXError(70, hr, "Rigid optical metadata Map failed."));
            }
            for (const auto& change : changes) {
                const auto inverseWorld = TryInverse(change.world);
                if (!inverseWorld) {
                    data->Unmap(0, nullptr);
                    return std::unexpected(Error(ErrorCategory::Graphics, 70, "Optical instance transform is singular."));
                }
                const auto normal = Transpose(*inverseWorld);
                const auto offset = change.index * sizeof(InstanceData) + offsetof(InstanceData, normalTransform);
                std::memcpy(static_cast<uint8_t*>(mapped) + offset, &normal, sizeof(normal));
            }
            data->Unmap(0, nullptr);
        }
        if (reusePreparation && (!changes.empty() || !skins.empty())) {
            auto update = scene_.UpdateRigid(commands.Get(), frame, changes, skins);
            if (!update) {
                return std::unexpected(std::move(update.error()));
            }
        }
        if (!reusePreparation) {
			auto update = scene_.Update(commands.Get(), context.GetFrameIndex(), accelerationDraws_, hitGroupOffsets_);
			if(!update) {
                return std::unexpected(std::move(update.error()));
            }
            const auto tableMap = hitTable->Map(0, &noReads, &mapped);
            if(FAILED(tableMap)) {
                return std::unexpected(MakeDirectXError(70, tableMap, "Optical HitTable Map failed."));
            }
            for(uint32_t i = 0; i < geometries_.size(); ++i) {
                auto* record = static_cast<uint8_t*>(mapped) + static_cast<size_t>(i) * 64;
                const auto vertices = scene_.GetVertexAddress(context.GetFrameIndex(), geometries_[i].indices[0]);
                std::memset(record, 0, 64);
                std::memcpy(record, hitIdentifier_.data(), hitIdentifier_.size());
                std::memcpy(record + 32, &vertices, sizeof(vertices));
                std::memcpy(record + 40, &i, sizeof(i));
            }
            hitTable->Unmap(0, nullptr);
        }

        // 新しい値を所有する CPU キーを登録する。確定は録画後かつ提出成功した
        // スロットだけであり、キャンセルや失敗で古い GPU テーブルを有効にしない。
        bool reusableSnapshot = matches;
        if (canCaptureSnapshot && localReflections && !hasAuthoredOptics) {
            try {
                preparationCache_.BeginSnapshot(draws.size(), materials);
                reusableSnapshot = true;
                for (const auto& draw : draws) {
                    if (!preparationCache_.AppendDraw(drawView(draw))) {
                        reusableSnapshot = false;
                        break;
                    }
                }
                if (reusableSnapshot) {
                    preparationCache_.Seal(hasAlphaGeometry, instanceBytes, hitTableBytes);
                }
            } catch (const std::bad_alloc&) {
                // CPU キャッシュの追加メモリを確保できなくても、このフレームは
                // すでに通常経路で記録済みなので光学描画は継続する。
                reusableSnapshot = false;
            }
            if (!reusableSnapshot) {
                preparationCache_.Invalidate();
            }
        }
        const char* cacheMode = !skins.empty() ? "updated-skin" : !changes.empty() ? "updated-rigid" : reusePreparation ? "reused-static" : reusableSnapshot ? "rebuilt-static" :
            !cacheCandidate || hasAuthoredOptics || !pipelineGraphs_.empty() ? "legacy-optical-mode" : "legacy-draw-input";
        recordPreparation(cacheMode, reusePreparation, reusableSnapshot && !reusePreparation);
		commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+1);
		const auto base = shaderTable_->GetGPUVirtualAddress();
		D3D12_DISPATCH_RAYS_DESC probeDispatch {};
		probeDispatch.MissShaderTable={base+64,64,64};probeDispatch.HitGroupTable={hitTable->GetGPUVirtualAddress(),hitTableBytes,64};
		if(ddgi.enabled && ddgi_.NeedsUpdate()) {
			ddgi_.Begin(commands.Get());
			constants.ddgi=ddgi_.GetDrawData();
			constants.probeTrace={ddgi_.RayUav(),ddgi_.Phase(),ddgi.feedback?1U:0U,hasAlphaGeometry?1U:0U};
			auto write=probeConstants_.Write(context.GetFrameIndex(),{reinterpret_cast<const uint8_t*>(&constants),sizeof(constants)});
			if(!write) return std::unexpected(std::move(write.error()));
			commands->SetComputeRootSignature(root_.Get());commands->SetPipelineState1(pipeline_.Get());
			commands->SetComputeRootConstantBufferView(0,probeConstants_.GetGpuAddress(context.GetFrameIndex()));
			commands->SetComputeRootShaderResourceView(1,scene_.GetTlasAddress(context.GetFrameIndex()));
			commands->SetComputeRootShaderResourceView(2,data->GetGPUVirtualAddress());
			probeDispatch.RayGenerationShaderRecord={base+192,64};
			probeDispatch.Width=ddgi.raysPerProbe;probeDispatch.Height=ddgi.counts[0]*ddgi.counts[1]*ddgi.counts[2];probeDispatch.Depth=1;
			commands->DispatchRays(&probeDispatch);
			auto blended=ddgi_.Update(commands.Get(),context.GetFrameIndex());if(!blended) return std::unexpected(std::move(blended.error()));
		}
		commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+2);
		if(!screenPass) {
			commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+3);
			commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+4);
			ResolveTimings(commands.Get(),context.GetFrameIndex());return ShaderResourceRef {};
		}
		constants.ddgi=ddgi.enabled?ddgi_.GetDrawData(ddgi.intensity):DDGIDrawData{};
		auto written=constants_.Write(context.GetFrameIndex(),{reinterpret_cast<const uint8_t*>(&constants),sizeof(constants)});
		if(!written) return std::unexpected(std::move(written.error()));
		OutputBarrier(commands.Get(), output_.Get(), state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		OutputBarrier(commands.Get(), giOutput_.Get(), state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		OutputBarrier(commands.Get(), reflection_.Get(), state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		OutputBarrier(commands.Get(), reflectionGuide_.Get(), state_, D3D12_RESOURCE_STATE_UNORDERED_ACCESS); state_ = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
		commands->SetComputeRootSignature(root_.Get()); commands->SetPipelineState1(pipeline_.Get());
		commands->SetComputeRootConstantBufferView(0, constants_.GetGpuAddress(context.GetFrameIndex()));
		commands->SetComputeRootShaderResourceView(1, scene_.GetTlasAddress(context.GetFrameIndex()));
		commands->SetComputeRootShaderResourceView(2, data->GetGPUVirtualAddress());
		D3D12_DISPATCH_RAYS_DESC dispatch {};
		dispatch.RayGenerationShaderRecord = {base, 64}; dispatch.MissShaderTable = {base + 64, 64, 64};
		dispatch.HitGroupTable = {hitTable->GetGPUVirtualAddress(), hitTableBytes, 64};
		dispatch.Width = context.GetRenderWidth(); dispatch.Height = context.GetRenderHeight(); dispatch.Depth = 1;
		commands->DispatchRays(&dispatch);
		commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+3);
		if(localReflections) {
		OutputBarrier(commands.Get(), reflection_.Get(), state_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		OutputBarrier(commands.Get(), reflectionGuide_.Get(), state_, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		D3D12_RESOURCE_BARRIER ready{};ready.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;ready.UAV.pResource=output_.Get();
		commands->ResourceBarrier(1,&ready);
		const uint32_t filterConstants[]{reflectionSrv_.index,guideSrv_.index,outputUav_.index,dispatch.Width,dispatch.Height,settings.reflectionDenoising?1U:0U};
		commands->SetComputeRootSignature(filterRoot_.Get());commands->SetPipelineState(filterPipeline_.Get());
		commands->SetComputeRoot32BitConstants(0,6,filterConstants,0);
		commands->Dispatch((dispatch.Width+7)/8,(dispatch.Height+7)/8,1);
		commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+4);
		ResolveTimings(commands.Get(),context.GetFrameIndex());
		OutputBarrier(commands.Get(), reflection_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		OutputBarrier(commands.Get(), reflectionGuide_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		} else {
			commands->EndQuery(timingQueries_.Get(),D3D12_QUERY_TYPE_TIMESTAMP,timingBase+4);
			ResolveTimings(commands.Get(),context.GetFrameIndex());
			OutputBarrier(commands.Get(),reflection_.Get(),state_,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
			OutputBarrier(commands.Get(),reflectionGuide_.Get(),state_,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		}
		// UAVからSRVへ遷移し、Rasterが光学出力・GIを読む前に書き込みを完了させる。
		OutputBarrier(commands.Get(), output_.Get(), state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		OutputBarrier(commands.Get(), giOutput_.Get(), state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE); state_ = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        if (reusableSnapshot) {
            preparationCache_.RecordReady(frame);
        }
		return outputSrv_;
	}
	void OpticalBackend::CompleteRecording(void* owner, bool submitted, uint32_t frame) noexcept {
		auto& backend = *static_cast<OpticalBackend*>(owner);
		backend.ddgi_.CompleteRecording(submitted);
        backend.preparationCache_.CompleteRecording(frame, submitted);
		if(backend.recording_ && frame<backend.timingReady_.size())
			backend.timingReady_[frame]=submitted?backend.timingRecorded_[frame]:0;
		if(backend.recording_ && !submitted) { backend.scene_.InvalidateRecording(frame); backend.state_ = backend.initialState_; }
		backend.recording_ = false;
	}
	void OpticalBackend::ReleaseViews(GeometryViews& views) noexcept {
        if(views.indexView.IsValid()) {
            auto result = bindless_->Retire(views.indexView, queue_->GetCompletedFenceValue());
            if(!result) {
                NEXUS_LOG_ERROR("Optics", result.error().GetMessageText());
            }
            views.indexView = {};
        }
	}
	void OpticalBackend::Shutdown() noexcept {
		if(queue_ && supported_) {
			auto result = queue_->WaitForIdle(); if(!result) NEXUS_LOG_ERROR("Optics", result.error().GetMessageText());
			ReleaseOutput(); for(auto& [generation, views] : views_) { (void)generation; ReleaseViews(views); }
			bindless_->CollectGarbage(queue_->GetCompletedFenceValue());
		}
        preparationCache_.Configure(0);
		ddgi_.Shutdown();probeConstants_.Shutdown();
		views_.clear(); metadata_.clear(); hitTables_.clear(); activeGenerations_.clear(); scene_.Shutdown(); constants_.Shutdown();
		shaderTable_.Reset(); pipeline_.Reset(); root_.Reset(); filterPipeline_.Reset();filterRoot_.Reset();device_.Reset(); queue_ = nullptr; bindless_ = nullptr;
		pipelineReady_ = false;
		timingReadback_.Reset();timingQueries_.Reset();timingReady_.clear();timingRecorded_.clear();timings_={};
	}
	void OpticalBackend::ResetGeometry() noexcept {
        preparationCache_.Invalidate();
		for(auto& [generation, views] : views_) { (void)generation; ReleaseViews(views); }
		views_.clear();
		for(auto& active : activeGenerations_) active.clear();
		accelerationDraws_.clear(); instances_.clear(); geometries_.clear(); hitGroupOffsets_.clear();
		scene_.ResetGeometry();
	}
	void OpticalBackend::RetainGeometry(std::span<const uint64_t> generations) {
        preparationCache_.Invalidate();
		for(auto it = views_.begin(); it != views_.end();) {
			if(std::find(generations.begin(), generations.end(), it->first) == generations.end()) {
				ReleaseViews(it->second); it = views_.erase(it);
			} else ++it;
		}
		for(auto& active : activeGenerations_) active.clear();
		accelerationDraws_.clear(); instances_.clear(); geometries_.clear(); hitGroupOffsets_.clear();
		scene_.RetainGeometry(generations);
	}
}
