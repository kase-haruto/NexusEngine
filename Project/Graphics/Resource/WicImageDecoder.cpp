#include "WicImageDecoder.h"

// c++
#include <limits>
#include <algorithm>

// windows
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace NexusEngine {
	namespace {
		constexpr int32_t kInvalidImage = 1;
		constexpr int32_t kWicFailure = 2;
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// WICを利用してencoded画像をRGBA8へdecodeする
	/////////////////////////////////////////////////////////////////////////////////////////
	Result<DecodedImage> WicImageDecoder::Decode(const std::span<const uint8_t> encodedData) const {
        return DecodeImpl(encodedData, false);
    }

    Result<DecodedImage> WicImageDecoder::DecodePreview(const std::span<const uint8_t> encodedData) const {
        return DecodeImpl(encodedData, true);
    }

    Result<DecodedImage> WicImageDecoder::DecodeImpl(const std::span<const uint8_t> encodedData, bool preview) const {
		if(encodedData.empty() || encodedData.size() > (std::numeric_limits<DWORD>::max)() ||
            (preview && encodedData.size() > 32U * 1024U * 1024U)) {
			return std::unexpected(Error(ErrorCategory::Resource, kInvalidImage,
				"Encoded image data is empty or too large for WIC."));
		}

		const HRESULT initializeResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		const bool ownsComInitialization = initializeResult == S_OK || initializeResult == S_FALSE;
		struct ComScope {
			bool owns = false;
			~ComScope() noexcept { if(owns) CoUninitialize(); }
		} comScope { ownsComInitialization };
		if(FAILED(initializeResult) && initializeResult != RPC_E_CHANGED_MODE) {
			return std::unexpected(MakeDirectXError(kWicFailure, initializeResult,
				"Failed to initialize COM for image decoding."));
		}

		Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
		HRESULT result = CoCreateInstance(
			CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kWicFailure, result,
				"Failed to create WIC imaging factory."));
		}
		Microsoft::WRL::ComPtr<IWICStream> stream;
		result = factory->CreateStream(&stream);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to create WIC stream."));
		result = stream->InitializeFromMemory(
			const_cast<BYTE*>(reinterpret_cast<const BYTE*>(encodedData.data())),
			static_cast<DWORD>(encodedData.size()));
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to initialize WIC memory stream."));

		Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
		result = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to create WIC image decoder."));
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
		result = decoder->GetFrame(0, &frame);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to read WIC image frame."));

		DecodedImage image;
		result = frame->GetSize(&image.width, &image.height);
		if(FAILED(result) || image.width == 0 || image.height == 0 ||
		   image.width > (std::numeric_limits<size_t>::max)() / 4U / image.height) {
			return std::unexpected(Error(ErrorCategory::Resource, kInvalidImage,
				"Decoded image dimensions are invalid."));
		}
        // Do not allocate a full-size texture on the thumbnail worker. Extremely large
        // source images are rejected before WIC pixel decoding, even with the scaler.
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        IWICBitmapSource* source = frame.Get();
        if (preview) {
            constexpr uint32_t maxSide = 256;
            constexpr uint64_t maxSourcePixels = 16ULL * 1024 * 1024;
            if (static_cast<uint64_t>(image.width) * image.height > maxSourcePixels) {
                return std::unexpected(Error(ErrorCategory::Resource, kInvalidImage, "Thumbnail source dimensions exceed the preview budget."));
            }
            const auto extent = (std::max)(image.width, image.height);
            if (extent > maxSide) {
                image.width = (std::max)(1U, static_cast<uint32_t>(static_cast<uint64_t>(image.width) * maxSide / extent));
                image.height = (std::max)(1U, static_cast<uint32_t>(static_cast<uint64_t>(image.height) * maxSide / extent));
                result = factory->CreateBitmapScaler(&scaler);
                if (FAILED(result)) {
                    return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to create thumbnail scaler."));
                }
                result = scaler->Initialize(frame.Get(), image.width, image.height, WICBitmapInterpolationModeFant);
                if (FAILED(result)) {
                    return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to scale thumbnail image."));
                }
                source = scaler.Get();
            }
        }
		Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
		result = factory->CreateFormatConverter(&converter);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to create WIC format converter."));
		result = converter->Initialize(source, GUID_WICPixelFormat32bppRGBA,
			WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to convert image to RGBA8."));

		const uint32_t rowPitch = image.width * 4U;
		image.rgbaPixels.resize(static_cast<size_t>(rowPitch) * image.height);
		result = converter->CopyPixels(nullptr, rowPitch,
			static_cast<UINT>(image.rgbaPixels.size()), image.rgbaPixels.data());
		if(FAILED(result)) return std::unexpected(MakeDirectXError(kWicFailure, result, "Failed to copy decoded RGBA8 pixels."));
		return image;
	}
} // namespace NexusEngine
