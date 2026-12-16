#include "ShaderCompiler.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <ObjIdl.h>
#include <OleAuto.h>
#include <Unknwn.h>
#include <dxcapi.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <map>
#include <mutex>
#include <tuple>
#include <cstdlib>
#include <fstream>
#include <memory>

#include "Foundation/Logging/Logger.h"
#include "Platform/FileSystem/AtomicFile.h"

namespace NexusEngine {
	namespace {
		constexpr int32_t kDxcCreationFailed = 1;
		constexpr int32_t kSourceLoadFailed = 2;
		constexpr int32_t kCompileFailed = 3;
		constexpr int32_t kObjectAcquisitionFailed = 4;
		constexpr size_t kDiskShaderLimit = 4 * 1024 * 1024;
		constexpr size_t kSha256Length = 64;

        // パッケージに含まれる同一entry/profileのDXILを読む。開発ツリーでは通常のDXC経路を使う。
        std::vector<uint8_t> ReadCookedShader(const ShaderCompileDesc& desc) {
            const auto token = [](std::wstring_view value) {
                return value.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") ==
                    std::wstring_view::npos;
            };
            if (!desc.optimize || !desc.includeDirectories.empty() || !token(desc.entryPoint) || !token(desc.targetProfile)) {
                return {};
            }
            auto file = desc.sourcePath;
            file += L"." + desc.entryPoint + L"." + desc.targetProfile + L".dxil";
            std::ifstream input(NativeFilePath(file), std::ios::binary | std::ios::ate);
            const auto size = input ? input.tellg() : std::streampos(-1);
            if (size < std::streampos(4) || size > std::streampos(kDiskShaderLimit)) {
                return {};
            }
            std::vector<uint8_t> result(static_cast<size_t>(size));
            input.seekg(0);
            if (!input.read(reinterpret_cast<char*>(result.data()), result.size()) ||
                result[0] != 'D' || result[1] != 'X' || result[2] != 'B' || result[3] != 'C') {
                return {};
            }
            return result;
        }

		std::filesystem::path StartupShaderCacheFile() {
			wchar_t* local = nullptr;
			size_t length = 0;
			_wdupenv_s(&local, &length, L"LOCALAPPDATA");
			const std::unique_ptr<wchar_t, decltype(&std::free)> owner(local, &std::free);
			const std::filesystem::path root(owner ? owner.get() : L"");
			return root.is_absolute() ? root / "NexusEngine/Cache/StartupShader-v1.bin" : std::filesystem::path{};
		}

		std::string DxcFingerprint() {
			const auto module = GetModuleHandleW(L"dxcompiler.dll");
			std::wstring path(32768, L'\0');
			const auto length = module ? GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())) : 0;
			if(length == 0 || length >= path.size()) {
				return {};
			}
			path.resize(length);
			// 検証器が遅延ロードされる場合はコンパイラと同じディレクトリを確認する。
            const auto compiler = Sha256File(path);
            const auto validator = GetModuleHandleW(L"dxil.dll");
            auto file = std::filesystem::path(path).parent_path() / L"dxil.dll";
            if(validator) {
                path.resize(32768);
                const auto count = GetModuleFileNameW(validator, path.data(), static_cast<DWORD>(path.size()));
                if(!count || count >= path.size()) {
                    return {};
                }
                path.resize(count);
                file = path;
            }
            const auto dxil = Sha256File(file);
            return compiler && dxil ? *compiler + *dxil : std::string{};
		}

		std::string StartupShaderKey(IDxcCompiler3& compiler, const DxcBuffer& source,
			const std::vector<LPCWSTR>& arguments, IDxcIncludeHandler& includes) {
			static const auto dxc = DxcFingerprint();
			if(dxc.empty()) {
				return {};
			}
			// DXC自身でincludeを展開し、推移的なincludeや探索順の変更もキャッシュキーに含める。
			auto preprocess = arguments;
			preprocess.push_back(L"-P");
			Microsoft::WRL::ComPtr<IDxcResult> result;
			Microsoft::WRL::ComPtr<IDxcBlob> text;
			HRESULT status{};
			if(FAILED(compiler.Compile(&source, preprocess.data(), static_cast<uint32_t>(preprocess.size()),
				&includes, IID_PPV_ARGS(&result))) || FAILED(result->GetStatus(&status)) || FAILED(status) ||
				FAILED(result->GetOutput(DXC_OUT_HLSL, IID_PPV_ARGS(&text), nullptr)) || !text) {
				return {};
			}
			std::string key = dxc;
			for(const auto* argument : arguments) {
				const std::wstring_view value(argument);
				key.append(reinterpret_cast<const char*>(value.data()), value.size() * sizeof(wchar_t));
				key.append(sizeof(wchar_t), '\0');
			}
			key.append(static_cast<const char*>(text->GetBufferPointer()), text->GetBufferSize());
			return Sha256Bytes(key).value_or("");
		}

		std::vector<uint8_t> ReadStartupShader(const std::filesystem::path& file, const std::string& key) {
			constexpr auto headerSize = 2 * kSha256Length;
			std::ifstream stream(NativeFilePath(file), std::ios::binary | std::ios::ate);
			const auto size = stream ? stream.tellg() : std::streampos(-1);
			if(size <= std::streamoff(headerSize) || size > std::streamoff(headerSize + kDiskShaderLimit)) {
				return {};
			}
			std::string stored(static_cast<size_t>(size), '\0');
			stream.seekg(0);
			if(!stream.read(stored.data(), static_cast<std::streamsize>(stored.size())) ||
				stored.compare(0, kSha256Length, key) != 0) {
				return {};
			}
			const auto payload = std::string_view(stored).substr(headerSize);
			const auto checksum = Sha256Bytes(payload);
			if(!checksum || *checksum != std::string_view(stored).substr(kSha256Length, kSha256Length)) {
				return {};
			}
			return {payload.begin(), payload.end()};
		}

		struct SourceStamp {
			std::filesystem::path path;
			std::filesystem::file_time_type modified;
			uintmax_t size;
		};
		bool Stamp(const std::filesystem::path& path, SourceStamp& stamp) {
			std::error_code error;
			stamp.path = std::filesystem::weakly_canonical(path, error);
			if(error) return false;
			stamp.modified = std::filesystem::last_write_time(stamp.path, error);
			if(error) return false;
			stamp.size = std::filesystem::file_size(stamp.path, error);
			return !error;
		}
		struct CachedShader {
			std::vector<uint8_t> bytecode;
			std::vector<SourceStamp> sources;
			bool IsCurrent() const {
				for(const auto& source : sources) {
					SourceStamp current;
					if(!Stamp(source.path, current) || current.modified != source.modified || current.size != source.size) return false;
				}
				return true;
			}
		};
		// DXC reports every include it actually opens, including transitive includes.
		// Keep using its default resolver so relative include semantics stay unchanged.
		class TrackingIncludes final : public Microsoft::WRL::RuntimeClass<
			Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IDxcIncludeHandler> {
		public:
			Microsoft::WRL::ComPtr<IDxcIncludeHandler> fallback;
			std::vector<SourceStamp> sources;
			bool cacheable = true;
			HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR filename, IDxcBlob** source) override {
				SourceStamp stamp;
				const bool stamped = Stamp(filename, stamp);
				const HRESULT result = fallback->LoadSource(filename, source);
				if(SUCCEEDED(result)) {
					if(stamped) sources.push_back(std::move(stamp));
					else cacheable = false;
				}
				return result;
			}
		};
	}

	/////////////////////////////////////////////////////////////////////////////////////////
	// DXCでHLSLファイルをDXILへCompileする
	/////////////////////////////////////////////////////////////////////////////////////////
	Result<std::vector<uint8_t>> ShaderCompiler::Compile(const ShaderCompileDesc& desc) const {
		using Microsoft::WRL::ComPtr;
        const bool generated = !desc.sourceText.empty();
        if (!generated) {
            if (auto cooked = ReadCookedShader(desc); !cooked.empty()) {
                return cooked;
            }
        }
		// Renderer replacement and camera previews reuse the same device-independent DXIL.
		// Failed compiles are never cached; source/include edits invalidate successful ones.
        using CacheKey = std::tuple<std::filesystem::path, std::wstring, std::wstring, bool, std::vector<std::filesystem::path>, std::string>;
		static std::mutex cacheMutex;
		static std::map<CacheKey, CachedShader> cache;
		static size_t cachedBytes = 0;
		constexpr size_t kCacheByteBudget = 64 * 1024 * 1024;
		std::unique_lock lock(cacheMutex);
		SourceStamp sourceStamp;
		const bool cacheable = generated || Stamp(desc.sourcePath, sourceStamp);
        std::vector<std::filesystem::path> includes;
        for(const auto& directory : desc.includeDirectories) {
            std::error_code error;
            auto absolute = std::filesystem::absolute(directory, error);
            if(error) return std::unexpected(Error(ErrorCategory::Graphics, kSourceLoadFailed, "Invalid shader include directory."));
            includes.push_back(absolute.lexically_normal());
        }
        const CacheKey key{cacheable && !generated ? sourceStamp.path : desc.sourcePath, desc.entryPoint,
            desc.targetProfile, desc.optimize, includes, desc.sourceText};
		if(auto found = cache.find(key); found != cache.end()) {
			if(found->second.IsCurrent()) return found->second.bytecode;
			cachedBytes -= found->second.bytecode.size() + std::get<5>(found->first).size();
			cache.erase(found);
		}

		lock.unlock(); // 初回コンパイル中も、描画スレッドによるキャッシュ参照を妨げない。
		const auto remember = [&](const std::vector<uint8_t>& bytecode, TrackingIncludes& tracked) {
			if(!cacheable || !tracked.cacheable || bytecode.size() + desc.sourceText.size() > kCacheByteBudget) {
				return;
			}
			std::lock_guard guard(cacheMutex);
			if (!generated) {
                tracked.sources.push_back(sourceStamp);
            }
			// プレビュー用の再初期化も、同じプロセスではメモリ内のDXILを再利用する。
			if(cache.size() >= 256 || cachedBytes + bytecode.size() + desc.sourceText.size() > kCacheByteBudget) {
				cache.clear();
				cachedBytes = 0;
			}
			if(cache.emplace(key, CachedShader{bytecode, std::move(tracked.sources)}).second) {
				cachedBytes += bytecode.size() + desc.sourceText.size();
			}
		};
		// Compilerとファイル読込UtilityはCompile処理だけで使用し、Shaderへ所有権を持ち越さない。
		ComPtr<IDxcUtils> utils;
		ComPtr<IDxcCompiler3> compiler;
		HRESULT result = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils));
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kDxcCreationFailed, result, "Failed to create DXC utilities."));
		}
		result = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kDxcCreationFailed, result, "Failed to create DXC compiler."));
		}

		ComPtr<IDxcBlobEncoding> source;
        if (!generated) {
            result = utils->LoadFile(desc.sourcePath.c_str(), nullptr, &source);
            if (FAILED(result)) {
                return std::unexpected(MakeDirectXError(kSourceLoadFailed, result, "Failed to load HLSL source: " + desc.sourcePath.string()));
            }
        }
        const DxcBuffer sourceBuffer{generated ? static_cast<const void*>(desc.sourceText.data()) : source->GetBufferPointer(),
            generated ? desc.sourceText.size() : source->GetBufferSize(), DXC_CP_UTF8};
		std::vector<LPCWSTR> arguments = {
			desc.sourcePath.c_str(), L"-T", desc.targetProfile.c_str(),
			L"-HV", L"2021", L"-Werror"
		};
		// DXR libraries export several entry functions; they have no single -E entry point.
		// Use the same include/diagnostic/optimization path as raster and compute shaders.
		if(!desc.entryPoint.empty()) {
			arguments.push_back(L"-E");
			arguments.push_back(desc.entryPoint.c_str());
		}
#if defined(_DEBUG) || defined(NEXUS_DEVELOP)
		arguments.push_back(L"-Zi");
		arguments.push_back(L"-Qembed_debug");
#endif
		arguments.push_back(desc.optimize ? L"-O3" : L"-Od");
        for(const auto& directory : includes) {
            arguments.push_back(L"-I"); arguments.push_back(directory.c_str());
        }

		// 標準Include HandlerによりShaderファイルからの相対#includeをDXCへ解決させる。
		ComPtr<IDxcIncludeHandler> includeHandler;
		result = utils->CreateDefaultIncludeHandler(&includeHandler);
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kDxcCreationFailed, result, "Failed to create DXC include handler."));
		}
		auto trackingIncludes = Microsoft::WRL::Make<TrackingIncludes>();
		trackingIncludes->fallback = includeHandler;
		auto diskFile = desc.cacheAcrossLaunches ? StartupShaderCacheFile() : std::filesystem::path{};
		const auto diskKey = diskFile.empty() ? std::string{} :
			StartupShaderKey(*compiler.Get(), sourceBuffer, arguments, *trackingIncludes.Get());
		if(!diskKey.empty()) {
			diskFile.replace_filename("StartupShader-" + diskKey + ".bin");
			auto saved = ReadStartupShader(diskFile, diskKey);
			if(!saved.empty()) {
				remember(saved, *trackingIncludes.Get());
				return saved;
			}
		}
		trackingIncludes->sources.clear();
		trackingIncludes->cacheable = true;
		ComPtr<IDxcResult> compileResult;
		result = compiler->Compile(&sourceBuffer, arguments.data(), static_cast<uint32_t>(arguments.size()), trackingIncludes.Get(), IID_PPV_ARGS(&compileResult));
		if(FAILED(result)) {
			return std::unexpected(MakeDirectXError(kCompileFailed, result, "DXC invocation failed."));
		}

		ComPtr<IDxcBlobUtf8> diagnostics;
		static_cast<void>(compileResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&diagnostics), nullptr));
		if(diagnostics && diagnostics->GetStringLength() > 0) {
			NEXUS_LOG_WARNING("Shader", diagnostics->GetStringPointer());
		}
		HRESULT compileStatus = S_OK;
		result = compileResult->GetStatus(&compileStatus);
		if(FAILED(result) || FAILED(compileStatus)) {
			return std::unexpected(MakeDirectXError(kCompileFailed, FAILED(result) ? result : compileStatus, "HLSL compilation failed: " + desc.sourcePath.string()));
		}

		ComPtr<IDxcBlob> object;
		result = compileResult->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
		if(FAILED(result) || !object) {
			return std::unexpected(MakeDirectXError(kObjectAcquisitionFailed, result, "Failed to acquire compiled DXIL."));
		}
		const auto* begin = static_cast<const uint8_t*>(object->GetBufferPointer());
		std::vector<uint8_t> bytecode(begin, begin + object->GetBufferSize());
		// 警告付きの結果は次回も通常の診断を出す。includeの変更がコンパイルをまたいだ場合も保存しない。
		if(!diskKey.empty() && bytecode.size() <= kDiskShaderLimit &&
			(!diagnostics || diagnostics->GetStringLength() == 0) &&
			diskKey == StartupShaderKey(*compiler.Get(), sourceBuffer, arguments, *includeHandler.Get())) {
			const std::string_view payload(reinterpret_cast<const char*>(bytecode.data()), bytecode.size());
			if(const auto checksum = Sha256Bytes(payload)) {
				std::string stored = diskKey + *checksum;
				stored.append(payload);
				// 単一ファイルをatomicに置換し、並行起動や書込失敗時も通常コンパイルへ戻せるようにする。
				std::error_code error;
				std::filesystem::create_directories(diskFile.parent_path(), error);
				if(!error) {
					static_cast<void>(WriteFileAtomically(diskFile, stored));
				}
			}
		}
		remember(bytecode, *trackingIncludes.Get());
		return bytecode;
	}

} // namespace NexusEngine
