#include "ConstantBuffer.h"

// c++
#include <cstring>
#include <limits>
#include <new>

// directx
#include <Windows.h>
#include <d3d12.h>
#include <wrl/client.h>

// engine
#include "Foundation/Memory/Alignment.h"

namespace NexusEngine {
	namespace {
		constexpr int32_t kInvalidArgument = 1;
		constexpr int32_t kCreationFailed = 2;
		constexpr int32_t kMapFailed = 3;
		constexpr int32_t kInvalidWrite = 4;
		constexpr size_t kUploadPageSize = 1024 * 1024;
		constexpr size_t kMaxPageAllocation = 64 * 1024;

		bool UploadPagesEnabled() noexcept {
			static const bool enabled = [] {
				wchar_t value[2] = {};
				return GetEnvironmentVariableW(L"NEXUS_TEST_CB_PAGES", value, 2) != 1 || value[0] != L'0';
			}();
			return enabled;
		}
	}

	class ConstantBuffer::Impl final {
	public:
		struct UploadPage {
			Microsoft::WRL::ComPtr<ID3D12Device> device;
			Microsoft::WRL::ComPtr<ID3D12Resource> resource;
			uint8_t* mapped = nullptr;
			size_t nextOffset = 0;
            uint64_t gpuBaseAddress = 0; //< ページ全体の先頭。各 CB の割り当て位置は別に加算する

			~UploadPage() noexcept;
			Result<void> Initialize(ID3D12Device* owner, size_t size);
		};

		// ページの寿命は利用側のCBが保持する。割当済み領域はページ寿命中に再利用しない。
		std::shared_ptr<UploadPage> page;
		size_t offset = 0;
		uint8_t* mappedData = nullptr; //< Resource寿命中維持するCPU書き込み先
		size_t dataSize = 0; //< 呼び出し側が利用できるsliceごとの論理byte数
		size_t alignedSliceSize = 0; //< CBV要件へ切り上げたslice間隔
		uint32_t frameCount = 0; //< 同時利用可能なFrame slice数
	};

	ConstantBuffer::Impl::UploadPage::~UploadPage() noexcept {
		if (mapped != nullptr) {
			resource->Unmap(0, nullptr);
		}
	}

	ConstantBuffer::ConstantBuffer() noexcept = default;
    void* ConstantBuffer::NativeResource() const noexcept {
        return impl_ ? impl_->page->resource.Get() : nullptr;
    }
	size_t ConstantBuffer::GetResourceOffset() const noexcept {
		return impl_ ? impl_->offset : 0;
	}
	ConstantBuffer::~ConstantBuffer() noexcept { Shutdown(); }

	Result<void> ConstantBuffer::Impl::UploadPage::Initialize(ID3D12Device* owner, const size_t size) {
		D3D12_HEAP_PROPERTIES heapProperties = {};
		heapProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = size;
		desc.Height = 1;
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

		HRESULT result = owner->CreateCommittedResource(
			&heapProperties, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
			IID_PPV_ARGS(&resource));
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kCreationFailed, result, "Failed to create constant buffer upload resource."));
		}

		// Upload HeapはCPU書き込み専用として永続Mapする。readRangeを空にしてCPUが読み戻さないことをDriverへ伝える。
		void* address = nullptr;
		const D3D12_RANGE readRange { 0, 0 };
		result = resource->Map(0, &readRange, &address);
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kMapFailed, result, "Failed to map constant buffer upload resource."));
		}

        gpuBaseAddress = resource->GetGPUVirtualAddress();
		device = owner;
		mapped = static_cast<uint8_t*>(address);
		return {};
	}

	Result<void> ConstantBuffer::Initialize(
		void* const nativeDevice,
		const size_t dataSize,
		const uint32_t frameCount) {
		if(nativeDevice == nullptr || dataSize == 0 || frameCount == 0 || impl_) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidArgument, "Constant buffer arguments or state are invalid."));
		}

		const auto alignedSliceSize = TryAlignUp(dataSize, kDataAlignment);
		if(!alignedSliceSize || *alignedSliceSize > (std::numeric_limits<size_t>::max)() / frameCount) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidArgument, "Constant buffer size exceeds the addressable range."));
		}
		const size_t resourceSize = *alignedSliceSize * frameCount;
		auto* const device = static_cast<ID3D12Device*>(nativeDevice);
		auto implementation = std::make_unique<Impl>();
		if (resourceSize <= kMaxPageAllocation && UploadPagesEnabled()) {
			// スレッド内だけで割当位置を変更する。weak参照がDeviceやResourceの終了順序を延ばさない。
			thread_local std::weak_ptr<Impl::UploadPage> currentPage;
			auto page = currentPage.lock();
			if (!page || page->device.Get() != device || resourceSize > kUploadPageSize - page->nextOffset) {
				page.reset();
				try {
					auto replacement = std::make_shared<Impl::UploadPage>();
					if (replacement->Initialize(device, kUploadPageSize)) {
						page = std::move(replacement);
						currentPage = page;
					}
				} catch (const std::bad_alloc&) {
					// 共有ページ用の確保に失敗しても、必要なサイズだけの確保を試みる。
				}
			}
			if (page) {
				// 各割当が256Bの倍数なので、次の先頭と全Frame sliceの境界も整列する。
				implementation->offset = page->nextOffset;
				page->nextOffset += resourceSize;
				implementation->page = std::move(page);
			}
		}
		if (!implementation->page) {
			auto page = std::make_shared<Impl::UploadPage>();
			auto result = page->Initialize(device, resourceSize);
			if (!result) {
				return result;
			}
			implementation->page = std::move(page);
		}

		implementation->mappedData = implementation->page->mapped + implementation->offset;
		implementation->dataSize = dataSize;
		implementation->alignedSliceSize = *alignedSliceSize;
		implementation->frameCount = frameCount;
		// 未使用paddingを含めて0初期化し、小さいdataを書いた際にも過去Frameの値を残さない。
		std::memset(implementation->mappedData, 0, resourceSize);
		impl_ = std::move(implementation);
		return {};
	}

	Result<void> ConstantBuffer::Write(
		const uint32_t frameIndex,
		const std::span<const uint8_t> data) {
		if(!impl_ || frameIndex >= impl_->frameCount || data.size() > impl_->dataSize) {
			return std::unexpected(Error(ErrorCategory::Graphics, kInvalidWrite, "Constant buffer write range is invalid."));
		}

		uint8_t* const destination = impl_->mappedData + impl_->alignedSliceSize * frameIndex;
		if(!data.empty()) {
			std::memcpy(destination, data.data(), data.size());
		}
		// 部分更新APIではなく一つの定数構造を書き換える契約なので、残りを0にして決定的な内容を保つ。
		if(data.size() < impl_->dataSize) {
			std::memset(destination + data.size(), 0, impl_->dataSize - data.size());
		}
		return {};
	}

	void ConstantBuffer::Shutdown() noexcept {
		impl_.reset();
	}

	size_t ConstantBuffer::GetDataSize() const noexcept { return impl_ ? impl_->dataSize : 0; }
	size_t ConstantBuffer::GetAlignedSliceSize() const noexcept { return impl_ ? impl_->alignedSliceSize : 0; }
	uint32_t ConstantBuffer::GetFrameCount() const noexcept { return impl_ ? impl_->frameCount : 0; }
	uint64_t ConstantBuffer::GetGpuAddress(const uint32_t frameIndex) const noexcept {
		if(!impl_ || frameIndex >= impl_->frameCount) {
			return 0;
		}
		return impl_->page->gpuBaseAddress + impl_->offset + impl_->alignedSliceSize * frameIndex;
	}
} // namespace NexusEngine
