#include <map>
#include "RayTracingScene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Resource/MeshResource.h"
#include "Foundation/Logging/Logger.h"

namespace NexusEngine {
	namespace {
		constexpr int32_t kInvalidInput = 40;
		constexpr int32_t kAsAllocationFailed = 41;
		constexpr int32_t kAsMapFailed = 42;

		Result<void> CreateBuffer(ID3D12Device* device, uint64_t size, D3D12_HEAP_TYPE heapType,
			D3D12_RESOURCE_STATES state, Microsoft::WRL::ComPtr<ID3D12Resource>& resource) {
			D3D12_HEAP_PROPERTIES heap {};
			heap.Type = heapType;
			D3D12_RESOURCE_DESC desc {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = size;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			// Build result/scratchはUAV書込み対象。Upload InstanceはCPU書込み専用。
			desc.Flags = heapType == D3D12_HEAP_TYPE_DEFAULT ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
			const HRESULT result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
				&desc, state == D3D12_RESOURCE_STATE_UNORDERED_ACCESS ? D3D12_RESOURCE_STATE_COMMON : state,
				nullptr, IID_PPV_ARGS(&resource));
			if(FAILED(result)) {
				NEXUS_LOG_ERROR("RayTracing", "Failed to allocate acceleration structure result/scratch/instance buffer.");
				return std::unexpected(MakeDirectXError(kAsAllocationFailed, result, "AS buffer allocation failed."));
			}
			return {};
		}
		void UavBarrier(ID3D12GraphicsCommandList* commands, ID3D12Resource* resource) {
			// AS ResourceはRAYTRACING_ACCELERATION_STRUCTUREから遷移しない。
			// UAV orderingでBuild書込みがTLAS Build/DispatchRaysの読みに先行することを保証する。
			D3D12_RESOURCE_BARRIER barrier {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
			barrier.UAV.pResource = resource;
			commands->ResourceBarrier(1, &barrier);
		}
		void ScratchBarrier(ID3D12GraphicsCommandList* commands, ID3D12Resource* resource, bool begin) {
			// Modern runtimes create ordinary Buffers in COMMON regardless of InitialState.
			// Explicitly bracket Build scratch usage and return to COMMON, so the next slot
			// reuse does not depend on implicit promotion/decay behavior of GPU VA accesses.
			D3D12_RESOURCE_BARRIER barrier {};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = begin ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
			barrier.Transition.StateAfter = begin ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_COMMON;
			commands->ResourceBarrier(1, &barrier);
		}
	}

	Result<void> RayTracingScene::Initialize(ID3D12Device* device, const uint32_t frameCount) {
		if(device == nullptr || frameCount == 0 || device_) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid ray tracing scene initialization."));
		}
		const HRESULT result = device->QueryInterface(IID_PPV_ARGS(&device_));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kInvalidInput, result, "ID3D12Device5 is unavailable."));
		frames_.resize(frameCount);
		return {};
	}

	Result<std::shared_ptr<RayTracingScene::Blas>> RayTracingScene::GetOrCreateBlas(const MeshResource& mesh, const bool deformed) {
		const uint64_t generation = mesh.GetGeometryGeneration();
		if(!deformed) {
            if(const auto found = cache_.find(generation); found != cache_.end()) {
                return found->second;
            }
        }
		if(!mesh.IsInitialized() || generation == 0 || mesh.vertexBuffer_.GetStride() < sizeof(float) * 3) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "BLAS requires a valid triangle Mesh with float3 position at offset zero."));
		}
		auto blas = std::make_shared<Blas>();
		// Copying COM ownership is essential: a Scene snapshot is non-owning, but the GPU may
		// still read these Buffers after an Asset is replaced on the CPU.
		blas->generation = generation;
        if(deformed) {
            auto result = CreateBuffer(device_.Get(), static_cast<uint64_t>(mesh.vertexBuffer_.GetVertexCount()) * mesh.vertexBuffer_.GetStride(),
                D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, blas->vertices);
            if(!result) {
                return std::unexpected(std::move(result.error()));
            }
        } else {
            blas->vertices = static_cast<ID3D12Resource*>(mesh.vertexBuffer_.GetNativeResource());
        }
		blas->indices = static_cast<ID3D12Resource*>(mesh.indexBuffer_.GetNativeResource());
		for(const SubmeshRange& range : mesh.submeshes_) {
			if(range.indexCount % 3 != 0 || range.vertexOffset < 0 ||
				static_cast<uint32_t>(range.vertexOffset) >= mesh.vertexBuffer_.GetVertexCount()) {
				return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "BLAS submesh must contain triangles and a valid non-negative vertex offset."));
			}
			D3D12_RAYTRACING_GEOMETRY_DESC geometry {};
			geometry.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
			// Current Material pipeline is opaque. Alpha test/procedural hit evaluation requires
			// a separate future geometry classification, not silent treatment as opaque foliage.
			geometry.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
			geometry.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
			geometry.Triangles.VertexCount = mesh.vertexBuffer_.GetVertexCount() - static_cast<uint32_t>(range.vertexOffset);
			geometry.Triangles.VertexBuffer.StartAddress = blas->vertices->GetGPUVirtualAddress() +
				static_cast<uint64_t>(range.vertexOffset) * mesh.vertexBuffer_.GetStride();
			geometry.Triangles.VertexBuffer.StrideInBytes = mesh.vertexBuffer_.GetStride();
			const bool wideIndex = mesh.indexBuffer_.GetFormat() == IndexFormat::UInt32;
			geometry.Triangles.IndexFormat = wideIndex ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
			geometry.Triangles.IndexCount = range.indexCount;
			geometry.Triangles.IndexBuffer = blas->indices->GetGPUVirtualAddress() +
				static_cast<uint64_t>(range.firstIndex) * (wideIndex ? 4U : 2U);
			blas->geometries.push_back(geometry);
		}
		D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs {};
		inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
		inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
		inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
		inputs.NumDescs = static_cast<UINT>(blas->geometries.size());
		inputs.pGeometryDescs = blas->geometries.data();
		D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes {};
		device_->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
		if(sizes.ResultDataMaxSizeInBytes == 0 || sizes.ScratchDataSizeInBytes == 0) {
			return std::unexpected(Error(ErrorCategory::Graphics, kAsAllocationFailed, "BLAS prebuild sizes are zero; geometry or device support is invalid."));
		}
		auto result = CreateBuffer(device_.Get(), sizes.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
			D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, blas->result);
		if(!result) return std::unexpected(std::move(result.error()));
		result = CreateBuffer(device_.Get(), sizes.ScratchDataSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
			D3D12_RESOURCE_STATE_UNORDERED_ACCESS, blas->scratch);
		if(!result) return std::unexpected(std::move(result.error()));
		if(!deformed) {
            cache_.emplace(generation, blas);
        }
		return blas;
	}

    Result<void> RayTracingScene::WriteDeformedVertices(Blas& blas, const ShadowDrawItem& draw) {
        const auto* source = draw.deformationSource;
        const size_t vertexCount = draw.mesh->vertexBuffer_.GetVertexCount();
        if(!source || draw.mesh->vertexBuffer_.GetStride() != sizeof(ModelVertex) ||
            source->vertexStride != sizeof(ModelVertex) || source->vertexData.size() != vertexCount * sizeof(ModelVertex) ||
            source->morphDeltas.size() != vertexCount * source->morphTargetCount ||
            (draw.deformation.jointCount && draw.jointPalette.size() != draw.deformation.jointCount)) {
            return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid DXR deformation input."));
        }
        void* mapped = nullptr;
        const D3D12_RANGE noReads { 0, 0 };
        const HRESULT hr = blas.vertices->Map(0, &noReads, &mapped);
        if(FAILED(hr)) {
            return std::unexpected(MakeDirectXError(kAsMapFailed, hr, "DXR deformation upload Map failed."));
        }

        // Forwardと同じくモーフを先に適用し、スキンはモデル空間で合成する。
        // 位置だけでなく法線・接線も書き込み、GIのヒット属性と交差形状を一致させる。
        const size_t targetCount = (std::min)(static_cast<size_t>(source->morphTargetCount), draw.morphWeights.size());
        const Matrix4x4 identity;
        auto* destination = static_cast<uint8_t*>(mapped);
        for(size_t index = 0; index < vertexCount; ++index) {
            ModelVertex vertex;
            const size_t vertexOffset = index * sizeof(vertex);
            std::memcpy(&vertex, source->vertexData.data() + vertexOffset, sizeof(vertex));
            for(size_t target = 0; target < targetCount; ++target) {
                const float weight = draw.morphWeights[target];
                const auto& delta = source->morphDeltas[target * vertexCount + index];
                for(size_t axis = 0; axis < 3; ++axis) {
                    vertex.position[axis] += delta.position[axis] * weight;
                    vertex.normal[axis] += delta.normal[axis] * weight;
                    vertex.tangent[axis] += delta.tangent[axis] * weight;
                }
            }
            if(!draw.jointPalette.empty()) {
                float position[3]{}, normal[3]{}, tangent[3]{};
                for(size_t influence = 0; influence < 4; ++influence) {
                    const float weight = vertex.jointWeights[influence];
                    if(weight == 0) {
                        continue;
                    }
                    const float joint = vertex.jointIndices[influence];
                    const auto& matrix = joint >= 0 && joint < draw.jointPalette.size()
                        ? draw.jointPalette[static_cast<size_t>(joint)] : identity;
                    for(size_t axis = 0; axis < 3; ++axis) {
                        position[axis] += matrix.At(3, axis) * weight;
                        for(size_t component = 0; component < 3; ++component) {
                            const float weighted = matrix.At(component, axis) * weight;
                            position[axis] += vertex.position[component] * weighted;
                            normal[axis] += vertex.normal[component] * weighted;
                            tangent[axis] += vertex.tangent[component] * weighted;
                        }
                    }
                }
                std::copy_n(position, 3, vertex.position);
                std::copy_n(normal, 3, vertex.normal);
                std::copy_n(tangent, 3, vertex.tangent);
            }
            std::memcpy(destination + vertexOffset, &vertex, sizeof(vertex));
        }
        blas.vertices->Unmap(0, nullptr);
        blas.jointPalette.assign(draw.jointPalette.begin(), draw.jointPalette.end());
        blas.morphWeights.assign(draw.morphWeights.begin(), draw.morphWeights.end());
        blas.built = false;
        return {};
    }

    RayTracingScene::StaticHitGeometry RayTracingScene::GetStaticHitGeometry(const ShadowDrawItem& draw) noexcept {
        if (!draw.mesh || !draw.mesh->IsInitialized() || draw.mesh->submeshes_.size() != 1 ||
            !draw.jointPalette.empty() || draw.deformation.jointCount ||
            (draw.deformation.targetCount && draw.deformation.weightCount) ||
            draw.mesh->vertexBuffer_.GetStride() != sizeof(ModelVertex))
            return {};
        const auto& section = draw.mesh->submeshes_.front();
        const uint32_t indexCount = draw.mesh->indexBuffer_.GetIndexCount();
        if (section.materialSlot != draw.materialSlot || section.vertexOffset < 0 || section.indexCount == 0 ||
            section.indexCount % 3 != 0 || section.firstIndex > indexCount || section.indexCount > indexCount - section.firstIndex)
            return {};
        auto* vertices = static_cast<ID3D12Resource*>(draw.mesh->vertexBuffer_.GetNativeResource());
        auto* indices = static_cast<ID3D12Resource*>(draw.mesh->indexBuffer_.GetNativeResource());
        if (!vertices || !indices) return {};
        static_assert(offsetof(ModelVertex, normal) == 12 && offsetof(ModelVertex, texcoord) == 24 &&
            offsetof(ModelVertex, color) + 3 * sizeof(float) == 44 && sizeof(ModelVertex) == 104);
        return {vertices->GetGPUVirtualAddress(), indices->GetGPUVirtualAddress(),
            section.firstIndex, static_cast<uint32_t>(section.vertexOffset),
            draw.mesh->indexBuffer_.GetFormat() == IndexFormat::UInt32 ? 4U : 2U, sizeof(ModelVertex)};
    }

	Result<void> RayTracingScene::Update(ID3D12GraphicsCommandList4* commands, const uint32_t frameIndex,
		const std::span<const ShadowDrawItem> instances, const std::span<const uint32_t> hitGroupOffsets,
        const std::span<const uint8_t> forceNonOpaqueInstances) {
		if(!device_ || commands == nullptr || frameIndex >= frames_.size() || instances.size() > 0xFFFFFFU ||
            (!forceNonOpaqueInstances.empty() && forceNonOpaqueInstances.size() != instances.size())) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid TLAS command context or instance count."));
		}
		auto& frame = frames_[frameIndex];
		// The caller waited this slot's Fence, so the previous TLAS and its BLAS references
		// are no longer executing. Other slots keep their own shared references independently.
		frame.current.clear();
		frame.references.clear();
		frame.pendingBuilds.clear();
		frame.pendingBuilds.reserve(instances.size());
		frame.references.reserve(instances.size());
		frame.current.reserve(instances.size());
        frame.deformed.resize(instances.size());
        // 同じフレーム内の同一形状とポーズだけを共有。共有先のslotには保持せず次フレームの上書きを防ぐ。
        std::map<const MeshResource*, std::vector<size_t>> poses;
        bool geometryChanged = false;
		for(const auto& instance : instances) {
            if(!instance.mesh) {
                return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "RT Geometry requires a Mesh."));
            }
			for(const float value : instance.world.elements) {
				if(!std::isfinite(value)) return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "TLAS instance transform is not finite."));
			}
			const bool deformed = !instance.jointPalette.empty() || instance.deformation.jointCount ||
                (instance.deformation.targetCount && instance.deformation.weightCount);
            auto& slot = frame.deformed[frame.current.size()];
            std::shared_ptr<Blas> shared;
            if(deformed) {
                auto& candidates = poses[instance.mesh];
                for(const auto index : candidates) {
                    const auto& previous = instances[index];
                    if(previous.deformationSource == instance.deformationSource &&
                        previous.deformation.jointCount == instance.deformation.jointCount &&
                        std::ranges::equal(previous.jointPalette, instance.jointPalette, {}, &Matrix4x4::elements, &Matrix4x4::elements) &&
                        std::ranges::equal(previous.morphWeights, instance.morphWeights)) {
                        shared = frame.references[index];
                        break;
                    }
                }
                if(!shared) {
                    candidates.push_back(frame.current.size());
                }
            }
            if(!deformed || shared) {
                slot.reset();
            }
            // 他のフレームが使うBLASは書き換えない。このスロットはFence待機済み。
            auto blas = shared ? Result<std::shared_ptr<Blas>>{shared} : deformed && slot && slot->generation == instance.mesh->GetGeometryGeneration()
                ? Result<std::shared_ptr<Blas>>{slot} : GetOrCreateBlas(*instance.mesh, deformed);
            if(!blas) {
                return std::unexpected(std::move(blas.error()));
            }
            if(deformed && !shared) {
                auto& geometry = **blas;
                // 停止中も毎フレームポーズは渡される。同じ頂点を再生成せず、BLASとTLASを再利用する。
                const bool samePose = geometry.built &&
                    std::ranges::equal(geometry.jointPalette, instance.jointPalette, {}, &Matrix4x4::elements, &Matrix4x4::elements) &&
                    std::ranges::equal(geometry.morphWeights, instance.morphWeights);
                if(!samePose) {
                    auto written = WriteDeformedVertices(geometry, instance);
                    if(!written) {
                        return written;
                    }
                    geometryChanged = true;
                }
                slot = *blas;
            }
			D3D12_RAYTRACING_INSTANCE_DESC desc {};
			// Engine uses row-vector matrices. DXR consumes a row-major 3x4 column-vector
			// affine transform, so transpose the upper three output coordinates including translation.
			for(size_t row = 0; row < 3; ++row) {
				for(size_t column = 0; column < 4; ++column) desc.Transform[row][column] = instance.world.At(column, row);
			}
			desc.InstanceID = static_cast<UINT>(frame.current.size());
			// Material-aware passes map each BLAS geometry to a local ShaderTable record.
			// Shadows leave offsets empty and reuse their single occlusion hit group.
			if(!hitGroupOffsets.empty()) {
				if(hitGroupOffsets.size() != instances.size() || hitGroupOffsets[frame.current.size()] > 0xFFFFFFU)
					return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid material hit-group offsets."));
				desc.InstanceContributionToHitGroupIndex = hitGroupOffsets[frame.current.size()];
			}
			desc.InstanceMask = 0xFF;
			desc.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE;
            if (!forceNonOpaqueInstances.empty() && forceNonOpaqueInstances[frame.current.size()])
                desc.Flags |= D3D12_RAYTRACING_INSTANCE_FLAG_FORCE_NON_OPAQUE;
			desc.AccelerationStructure = (*blas)->result->GetGPUVirtualAddress();
			frame.current.push_back(desc);
			frame.references.push_back(*blas);
		}
		statistics_.tlasInstanceCount = static_cast<uint32_t>(frame.current.size());
		if(frame.current.empty()) {
			frame.previous.clear();
			frame.built = false;
			cache_.clear(); // Other frame references retain BLAS until their own Fence completes.
			statistics_.blasCount = 0;
			return {};
		}
        return BuildScene(commands, frame, geometryChanged);
    }

    // 直前の CPU フレームではなく、今回のフェンス完了済みスロットの GPU 入力と比較する。
    bool RayTracingScene::MatchesTransform(uint32_t slot, size_t index, const Matrix4x4& world) const noexcept {
        if (slot >= frames_.size() || !frames_[slot].built || index >= frames_[slot].previous.size()) {
            return false;
        }
        const auto& desc = frames_[slot].previous[index];
        for (size_t row = 0; row < 3; ++row) {
            for (size_t column = 0; column < 4; ++column) {
                const float value = world.At(column, row);
                if (std::memcmp(&value, &desc.Transform[row][column], sizeof(float)) != 0) {
                    return false;
                }
            }
        }
        return true;
    }

    bool RayTracingScene::CanUpdateSkin(uint32_t slot, size_t index) const noexcept {
        if (slot >= frames_.size()) {
            return false;
        }
        const auto& frame = frames_[slot];
        if (!frame.built || index >= frame.deformed.size() || index >= frame.references.size()) {
            return false;
        }
        const auto& blas = frame.deformed[index];
        if (!blas || blas != frame.references[index]) {
            return false;
        }
        // 専有時は deformed と references が所有する。前回の記録で Build した場合は
        // pendingBuilds も次の更新まで所有するため、その参照だけを除外して判定する。
        const auto owners = blas.use_count();
        return owners == 2 || (owners == 3 &&
            std::ranges::find(frame.pendingBuilds, blas) != frame.pendingBuilds.end());
    }

    // 同じ BLAS を参照したまま移動とスキンを反映し、ヒットテーブルの頂点 VA を維持する。
    Result<void> RayTracingScene::UpdateRigid(ID3D12GraphicsCommandList4* commands,
        uint32_t slot, std::span<const RigidChange> changes, std::span<const SkinChange> skins) {
        if (!commands || slot >= frames_.size() || !frames_[slot].built) {
            return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Missing rigid TLAS slot."));
        }
        auto& frame = frames_[slot];
        frame.pendingBuilds.clear();
        frame.current = frame.previous;
        for (const auto& change : changes) {
            if (change.index >= frame.current.size()) {
                return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid rigid TLAS index."));
            }
            auto& desc = frame.current[change.index];
            for (size_t row = 0; row < 3; ++row) {
                for (size_t column = 0; column < 4; ++column) {
                    const float value = change.world.At(column, row);
                    if (!std::isfinite(value)) {
                        return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid rigid transform."));
                    }
                    desc.Transform[row][column] = value;
                }
            }
        }
        for (const auto& skin : skins) {
            if (!CanUpdateSkin(slot, skin.index) || !skin.draw) {
                return std::unexpected(Error(ErrorCategory::Graphics, kInvalidInput, "Invalid retained skin BLAS."));
            }
            auto written = WriteDeformedVertices(*frame.deformed[skin.index], *skin.draw);
            if (!written) {
                return written;
            }
        }
        // ポーズだけが変わった場合も BLAS の境界を TLAS に反映する。
        return BuildScene(commands, frame, !skins.empty());
    }

    // 通常構築と剛体移動で同じバリア・更新条件・GPU リソース寿命を使う。
    Result<void> RayTracingScene::BuildScene(ID3D12GraphicsCommandList4* commands, Frame& frame, bool geometryChanged) {
		const bool sameCount = frame.previous.size() == frame.current.size();
		bool topologyUnchanged = sameCount;
		if(sameCount) {
			for(size_t index = 0; index < frame.current.size(); ++index) {
				if(frame.previous[index].AccelerationStructure != frame.current[index].AccelerationStructure) topologyUnchanged = false;
			}
		}
		const bool unchanged = !geometryChanged && frame.built && sameCount && std::memcmp(frame.previous.data(), frame.current.data(),
			frame.current.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC)) == 0;
		if(!unchanged) {
			D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs {};
			inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
			inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
			inputs.NumDescs = static_cast<UINT>(frame.current.size());
			inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
				D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
			D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO sizes {};
			device_->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &sizes);
			const uint64_t scratchSize = (std::max)(sizes.ScratchDataSizeInBytes, sizes.UpdateScratchDataSizeInBytes);
			if(sizes.ResultDataMaxSizeInBytes == 0 || scratchSize == 0) {
				return std::unexpected(Error(ErrorCategory::Graphics, kAsAllocationFailed, "TLAS prebuild returned invalid sizes."));
			}
			const uint64_t uploadSize = frame.current.size() * sizeof(D3D12_RAYTRACING_INSTANCE_DESC);
			bool reallocated = false;
			if(!frame.result || frame.result->GetDesc().Width < sizes.ResultDataMaxSizeInBytes) {
				auto result = CreateBuffer(device_.Get(), sizes.ResultDataMaxSizeInBytes, D3D12_HEAP_TYPE_DEFAULT,
					D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, frame.result);
				if(!result) return result;
				reallocated = true;
			}
			if(!frame.scratch || frame.scratch->GetDesc().Width < scratchSize) {
				auto result = CreateBuffer(device_.Get(), scratchSize, D3D12_HEAP_TYPE_DEFAULT,
					D3D12_RESOURCE_STATE_UNORDERED_ACCESS, frame.scratch);
				if(!result) return result;
			}
			if(!frame.instances || frame.instances->GetDesc().Width < uploadSize) {
				auto result = CreateBuffer(device_.Get(), uploadSize, D3D12_HEAP_TYPE_UPLOAD,
					D3D12_RESOURCE_STATE_GENERIC_READ, frame.instances);
				if(!result) return result;
			}
			void* mapped = nullptr;
			const D3D12_RANGE noCpuReads { 0, 0 };
			const HRESULT mapResult = frame.instances->Map(0, &noCpuReads, &mapped);
			if(FAILED(mapResult)) return std::unexpected(MakeDirectXError(kAsMapFailed, mapResult, "TLAS instance upload Map failed."));
			std::memcpy(mapped, frame.current.data(), static_cast<size_t>(uploadSize));
			frame.instances->Unmap(0, nullptr);

			// Allocate all dependencies before issuing any Build. Once a command refers to a
			// Resource, the Frame/cache retains it even if subsequent shadow recording fails.
			for(auto& blas : frame.references) {
				if(blas->built) continue;
				D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build {};
				build.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
				build.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
				build.Inputs.NumDescs = static_cast<UINT>(blas->geometries.size());
				build.Inputs.pGeometryDescs = blas->geometries.data();
				build.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;
				build.DestAccelerationStructureData = blas->result->GetGPUVirtualAddress();
				build.ScratchAccelerationStructureData = blas->scratch->GetGPUVirtualAddress();
				ScratchBarrier(commands, blas->scratch.Get(), true);
				commands->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
				ScratchBarrier(commands, blas->scratch.Get(), false);
				UavBarrier(commands, blas->result.Get());
				blas->built = true;
				frame.pendingBuilds.push_back(blas);
				++statistics_.blasBuildCount;
			}
			D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC build {};
			build.Inputs = inputs;
			build.Inputs.InstanceDescs = frame.instances->GetGPUVirtualAddress();
			build.DestAccelerationStructureData = frame.result->GetGPUVirtualAddress();
			build.ScratchAccelerationStructureData = frame.scratch->GetGPUVirtualAddress();
			if(frame.built && topologyUnchanged && !reallocated) {
				// ALLOW_UPDATE was set on the original build. Updating in-place is safe only
				// because this FrameContext's previous GPU work has completed.
				build.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
				build.SourceAccelerationStructureData = build.DestAccelerationStructureData;
				++statistics_.tlasUpdateCount;
			} else {
				++statistics_.tlasBuildCount;
			}
			ScratchBarrier(commands, frame.scratch.Get(), true);
			commands->BuildRaytracingAccelerationStructure(&build, 0, nullptr);
			ScratchBarrier(commands, frame.scratch.Get(), false);
			UavBarrier(commands, frame.result.Get());
			frame.previous.assign(frame.current.begin(), frame.current.end());
			frame.built = true;
		}
		// Remove unused cache entries without deleting BLAS still referenced by in-flight
		// TLAS slots. Avoid rescanning Scene; current Frame references are the authoritative set.
		for(auto it = cache_.begin(); it != cache_.end();) {
			if(it->second.use_count() == 1) it = cache_.erase(it);
			else ++it;
		}
		statistics_.blasCount = static_cast<uint32_t>(cache_.size()) + static_cast<uint32_t>(std::count_if(
            frame.deformed.begin(), frame.deformed.end(), [](const auto& entry) { return static_cast<bool>(entry); }));
		return {};
	}

	void RayTracingScene::InvalidateRecording(const uint32_t frameIndex) noexcept {
		if(frameIndex >= frames_.size()) return;
		auto& frame = frames_[frameIndex];
		for(auto& blas : frame.pendingBuilds) blas->built = false;
		frame.pendingBuilds.clear();
		frame.built = false;
	}
	D3D12_GPU_VIRTUAL_ADDRESS RayTracingScene::GetTlasAddress(const uint32_t frameIndex) const noexcept {
		return frameIndex < frames_.size() && frames_[frameIndex].built && frames_[frameIndex].result
			? frames_[frameIndex].result->GetGPUVirtualAddress() : 0;
	}
    D3D12_GPU_VIRTUAL_ADDRESS RayTracingScene::GetVertexAddress(const uint32_t frameIndex, const size_t instance) const noexcept {
        return frames_[frameIndex].references[instance]->vertices->GetGPUVirtualAddress();
    }

	ShadowStatistics RayTracingScene::GetStatistics() const noexcept { return statistics_; }
	void RayTracingScene::Shutdown() noexcept {
		frames_.clear();
		cache_.clear();
		device_.Reset();
		statistics_ = {};
	}
	void RayTracingScene::ResetGeometry() noexcept {
		for(auto& frame : frames_) frame = Frame{};
		cache_.clear();
		statistics_ = {};
	}
	void RayTracingScene::RetainGeometry(std::span<const uint64_t> generations) {
		for(auto& frame : frames_) {
			frame.deformed.clear(); frame.references.clear(); frame.pendingBuilds.clear(); frame.previous.clear(); frame.current.clear(); frame.built = false;
		}
		std::erase_if(cache_, [&](const auto& entry) {
			return std::find(generations.begin(), generations.end(), entry.first) == generations.end();
		});
		statistics_.blasCount = static_cast<uint32_t>(cache_.size());
	}
}
