#include "EditorPluginLoader.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "ThirdParty/nlohmann/json.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <set>
#include <utility>
#include <stdexcept>

namespace NexusEngine {
namespace {
using Path = std::filesystem::path;
constexpr size_t MaxCandidates = 128, MaxManifest = 65536;
constexpr uint64_t MaxLibrary = 256ull * 1024ull * 1024ull;
Error Failure(std::string message, DWORD code = 0) {
    return Error(ErrorCategory::Resource, 302, std::move(message), code);
}

struct FileLock {
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit FileLock(HANDLE value) : handle(value) {}
    ~FileLock() {
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
    FileLock(FileLock&& other) noexcept : handle(std::exchange(other.handle, INVALID_HANDLE_VALUE)) {}
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
};
using Locks = std::vector<FileLock>;

bool EqualPath(const Path& a, const Path& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool SafeName(std::wstring_view name) {
    if (name.empty() || name == L"." || name == L".." || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L"<>:\"|?*") != std::wstring_view::npos) {
        return false;
    }
    return std::ranges::none_of(name, [](wchar_t value) {
        return value < 32;
    });
}

bool SafeId(std::string_view id) {
    // 小文字ASCII namespace。Windowsのcase aliasや空namespaceを許さない。
    if (id.empty() || id.size() > 64 || id.front() < 'a' || id.front() > 'z' ||
        id.back() == '.' || id.back() == '-' || id.back() == '_' || id.find("..") != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(id, [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
    });
}

bool LocalAbsolute(const Path& path) {
    const auto drive = path.root_name().native();
    return path.is_absolute() && drive.size() == 2 && drive[1] == L':' &&
        ((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z'));
}

Result<Path> NormalRoot(const Path& path) {
    if (!LocalAbsolute(path)) {
        return std::unexpected(Failure("Editor plugin root must be an absolute local drive path."));
    }
    auto normalized = path;
    // 呼出側がdirectory末尾に区切りを付けることは許すが、途中の.や..は拒否する。
    if (normalized != normalized.root_path() && normalized.filename().empty()) {
        normalized = normalized.parent_path();
    }
    for (const auto& part : normalized.relative_path()) {
        if (!SafeName(part.native())) {
            return std::unexpected(Failure("Unsafe project root path."));
        }
    }
    normalized.make_preferred();
    return normalized;
}

/** 最終handle pathを照合。reparse・DOS alias・外部pathへの置換を拒否する。 */
bool FinalPathMatches(HANDLE handle, const Path& expected) {
    std::array<wchar_t, 32768> buffer{};
    const auto length = GetFinalPathNameByHandleW(handle, buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (length == 0 || length >= buffer.size()) {
        return false;
    }
    const std::wstring_view final(buffer.data(), length);
    if (!final.starts_with(L"\\\\?\\") || final.starts_with(L"\\\\?\\UNC\\")) {
        return false;
    }
    return EqualPath(Path(final.substr(4)).make_preferred(), expected);
}

Result<void> OpenChecked(const Path& path, bool directory, Locks& locks, uint64_t maxBytes = 0) {
    const auto handle = CreateFileW(path.c_str(), directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
        directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : FILE_FLAG_SEQUENTIAL_SCAN), nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected(Failure("Cannot lock plugin path.", GetLastError()));
    }
    FileLock lock(handle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory ||
        !FinalPathMatches(handle, path)) {
        return std::unexpected(Failure("Plugin path is a reparse point, alias or wrong file type."));
    }
    if (!directory) {
        const uint64_t size = (static_cast<uint64_t>(info.nFileSizeHigh) << 32u) | info.nFileSizeLow;
        if (size == 0 || size > maxBytes || info.nNumberOfLinks != 1) {
            return std::unexpected(Failure("Plugin file size or hard-link count is outside v1 limits."));
        }
    }
    locks.push_back(std::move(lock));
    return {};
}

Result<void> LockDirectories(const Path& path, Locks& locks) {
    // 各directoryをdeny-deleteで保持し、manifest/libraryの親を検証後に差し替えられないようにする。
    Path current = path.root_path();
    for (const auto& part : path.relative_path()) {
        if (!SafeName(part.native())) {
            return std::unexpected(Failure("Unsafe plugin directory component."));
        }
        current /= part;
        const auto result = OpenChecked(current, true, locks);
        if (!result) {
            return result;
        }
    }
    return {};
}

Result<Path> RelativeLibrary(std::string_view utf8) {
    if (utf8.empty() || utf8.size() > 512 || utf8.find('\0') != std::string_view::npos) {
        return std::unexpected(Failure("Invalid DLL path."));
    }
    const Path path(ConvertString(std::string(utf8)));
    if (path.empty() || path.has_root_path() || path.extension() != L".dll") {
        return std::unexpected(Failure("Plugin library must be a relative .dll path."));
    }
    for (const auto& part : path) {
        if (!SafeName(part.native())) {
            return std::unexpected(Failure("Unsafe relative DLL path component."));
        }
    }
    auto preferred = path;
    preferred.make_preferred();
    return preferred;
}

Result<EditorPluginCandidate> ReadCandidate(const Path& root, const std::string& id, Locks& locks) {
    if (!SafeId(id)) {
        return std::unexpected(Failure("Invalid plugin namespace."));
    }
    const auto pluginDir = root / L"EditorPlugins" / ConvertString(id);
    const auto directoryResult = LockDirectories(pluginDir, locks);
    if (!directoryResult) {
        return std::unexpected(directoryResult.error());
    }
    const auto manifest = pluginDir / L"plugin.json";
    const auto manifestResult = OpenChecked(manifest, false, locks, MaxManifest);
    if (!manifestResult) {
        return std::unexpected(manifestResult.error());
    }
    LARGE_INTEGER length{};
    const auto handle = locks.back().handle;
    if (!GetFileSizeEx(handle, &length) || length.QuadPart <= 0 || static_cast<uint64_t>(length.QuadPart) > MaxManifest) {
        return std::unexpected(Failure("Invalid manifest size."));
    }
    std::string bytes(static_cast<size_t>(length.QuadPart), '\0');
    DWORD read = 0;
    if (!ReadFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size()) {
        return std::unexpected(Failure("Cannot read locked plugin manifest."));
    }
    try {
        std::set<std::string> keys;
        const auto json = nlohmann::json::parse(bytes, [&](int depth, auto event, auto& value) {
            if (depth > 4) {
                throw std::runtime_error("Plugin manifest nesting limit exceeded.");
            }
            if (event == nlohmann::json::parse_event_t::key &&
                !keys.insert(value.template get<std::string>()).second) {
                throw std::runtime_error("Duplicate plugin manifest key.");
            }
            return true;
        });
        if (!json.is_object() || !json.contains("schemaVersion") || !json["schemaVersion"].is_number_integer() ||
            json["schemaVersion"] != 1 || json.at("id").get<std::string>() != id) {
            return std::unexpected(Failure("Plugin manifest schema or namespace mismatch."));
        }
        for (auto entry = json.begin(); entry != json.end(); ++entry) {
            if (entry.key() != "schemaVersion" && entry.key() != "id" && entry.key() != "library" && entry.key() != "name") {
                return std::unexpected(Failure("Unsupported plugin manifest property."));
            }
        }
        const auto name = json.value("name", id);
        if (name.empty() || name.size() > 256 || name.find('\0') != std::string::npos ||
            std::ranges::any_of(name, [](unsigned char c) { return c < 32; })) {
            return std::unexpected(Failure("Invalid plugin display name."));
        }
        const auto relative = RelativeLibrary(json.at("library").get<std::string>());
        if (!relative) {
            return std::unexpected(relative.error());
        }
        const auto library = pluginDir / *relative;
        // nested DLL pathの場合も全親directoryを固定してからファイルを検査する。
        const auto parents = LockDirectories(library.parent_path(), locks);
        if (!parents) {
            return std::unexpected(parents.error());
        }
        const auto libraryResult = OpenChecked(library, false, locks, MaxLibrary);
        if (!libraryResult) {
            return std::unexpected(libraryResult.error());
        }
        auto manifestHash = Sha256Bytes(bytes);
        auto libraryHash = Sha256File(library);
        if (!manifestHash || !libraryHash) {
            return std::unexpected(Failure("Cannot fingerprint plugin manifest/library."));
        }
        return EditorPluginCandidate{id, name, manifest, library, std::move(*manifestHash), std::move(*libraryHash)};
    } catch (const std::exception& e) {
        return std::unexpected(Failure(std::string("Invalid plugin manifest: ") + e.what()));
    }
}

template<typename Callback>
bool CallbackBelongsToModule(Callback callback, HMODULE module) {
    if (!callback) {
        return false;
    }
    const void* address = nullptr;
    static_assert(sizeof(address) == sizeof(callback));
    std::memcpy(&address, &callback, sizeof(address));
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(address, &info, sizeof(info)) != sizeof(info) || info.AllocationBase != module ||
        info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
        return false;
    }
    const auto protection = info.Protect & 0xff;
    return protection == PAGE_EXECUTE || protection == PAGE_EXECUTE_READ ||
        protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
}

bool DescriptorIdMatches(const char* address, std::string_view approved) {
    if (!address) {
        return false;
    }
    // 誤ったnative pointerを直接dereferenceせず、承認済み長さだけ読む。
    for (size_t index = 0; index <= approved.size(); ++index) {
        char value = 0;
        SIZE_T read = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), address + index, &value, 1, &read) || read != 1 ||
            value != (index == approved.size() ? '\0' : approved[index])) {
            return false;
        }
    }
    return true;
}
}

EditorPluginModule::~EditorPluginModule() {
    Reset();
}
EditorPluginModule::EditorPluginModule(EditorPluginModule&& other) noexcept :
    handle_(std::exchange(other.handle_, nullptr)), descriptor_(std::exchange(other.descriptor_, NexusEditorPluginV1{})) {
}
EditorPluginModule& EditorPluginModule::operator=(EditorPluginModule&& other) noexcept {
    if (this != &other) {
        Reset();
        handle_ = std::exchange(other.handle_, nullptr);
        descriptor_ = std::exchange(other.descriptor_, NexusEditorPluginV1{});
    }
    return *this;
}
const NexusEditorPluginV1& EditorPluginModule::Descriptor() const noexcept {
    return descriptor_;
}
EditorPluginModule::operator bool() const noexcept {
    return handle_ != nullptr;
}
void EditorPluginModule::Reset() noexcept {
    if (handle_) {
        FreeLibrary(static_cast<HMODULE>(handle_));
    }
    handle_ = nullptr;
    descriptor_ = {};
}
void EditorPluginModule::Abandon() noexcept {
    // 参照を解放不能とHostが判断した場合、FreeLibraryしない。
    handle_ = nullptr;
    descriptor_ = {};
}

Result<EditorPluginDiscovery> EditorPluginLoader::Discover(const Path& projectRoot) {
    const auto root = NormalRoot(projectRoot);
    if (!root) {
        return std::unexpected(root.error());
    }
    Locks rootLocks;
    const auto locked = LockDirectories(*root, rootLocks);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    const auto dir = *root / L"EditorPlugins";
    const auto attributes = GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) {
        return EditorPluginDiscovery{};
    }
    const auto pluginDir = OpenChecked(dir, true, rootLocks);
    if (!pluginDir) {
        return std::unexpected(pluginDir.error());
    }
    EditorPluginDiscovery result;
    std::error_code error;
    std::filesystem::directory_iterator iterator(dir, error), end;
    size_t scanned = 0;
    while (!error && iterator != end) {
        if (++scanned > MaxCandidates) {
            result.warnings.push_back("EditorPlugins directory entry limit exceeded (128).");
            break;
        }
        const auto id = ConvertString(iterator->path().filename().wstring());
        Locks locks;
        const auto candidate = ReadCandidate(*root, id, locks);
        if (candidate) {
            result.candidates.push_back(*candidate);
        } else {
            result.warnings.push_back(id + ": " + candidate.error().GetMessageText());
        }
        iterator.increment(error);
    }
    if (error) {
        return std::unexpected(Failure("Cannot enumerate EditorPlugins.", static_cast<DWORD>(error.value())));
    }
    std::ranges::sort(result.candidates, {}, &EditorPluginCandidate::id);
    return result;
}

Result<EditorPluginModule> EditorPluginLoader::LoadApproved(const Path& projectRoot,
    const EditorPluginCandidate& approved, const NexusEditorImGuiLayoutV1& expectedLayout) {
    const auto root = NormalRoot(projectRoot);
    if (!root) {
        return std::unexpected(root.error());
    }
    // 承認値は単なるpathとして信用せず、manifestの標準位置から再構築する。
    // 全親directoryと実ファイルをロード完了まで保持し、書込・削除共有を拒否。
    Locks locks;
    const auto current = ReadCandidate(*root, approved.id, locks);
    if (!current || *current != approved) {
        return std::unexpected(Failure("Plugin differs from approved manifest/library fingerprint. Inspect and approve again."));
    }
    if (GetModuleHandleW(current->library.c_str())) {
        return std::unexpected(Failure("Plugin DLL is already loaded."));
    }

    // Native extensionはsandboxではない。複数の未承認DLLを暗黙に隣から探さない。
    // 依存はv1ではSystem32/KnownDLLおよびOSの既ロードmoduleに限定する。
    auto* module = LoadLibraryExW(current->library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) {
        return std::unexpected(Failure("Cannot load approved plugin DLL.", GetLastError()));
    }
    EditorPluginModule loaded;
    loaded.handle_ = module;
    std::array<wchar_t, 32768> actual{};
    const auto chars = GetModuleFileNameW(module, actual.data(), static_cast<DWORD>(actual.size()));
    if (chars == 0 || chars >= actual.size() || !EqualPath(Path(std::wstring_view(actual.data(), chars)), current->library)) {
        return std::unexpected(Failure("Loaded module path does not match approved DLL."));
    }
    const auto address = GetProcAddress(module, NEXUS_EDITOR_PLUGIN_ENTRY);
    NexusGetEditorPluginFn entry = nullptr;
    static_assert(sizeof(address) == sizeof(entry));
    std::memcpy(&entry, &address, sizeof(entry));
    if (!entry) {
        return std::unexpected(Failure("Missing NexusGetEditorPlugin export."));
    }
    loaded.descriptor_.structSize = static_cast<uint32_t>(sizeof(NexusEditorPluginV1));
    NexusEditorStatus status = NEXUS_EDITOR_FAILED;
    try {
        status = entry(NEXUS_EDITOR_PLUGIN_ABI, &loaded.descriptor_);
    } catch (...) {
        return std::unexpected(Failure("Native plugin entry threw across the C ABI."));
    }
    const auto& descriptor = loaded.descriptor_;
    if (status != NEXUS_EDITOR_OK || descriptor.abiVersion != NEXUS_EDITOR_PLUGIN_ABI ||
        descriptor.structSize != sizeof(NexusEditorPluginV1) || !DescriptorIdMatches(descriptor.id, approved.id) ||
        !CallbackBelongsToModule(descriptor.initialize, module) || !CallbackBelongsToModule(descriptor.shutdown, module) ||
        std::memcmp(&descriptor.imgui, &expectedLayout, sizeof(expectedLayout)) != 0) {
        return std::unexpected(Failure("Plugin ABI, namespace, ImGui layout or required callbacks are incompatible."));
    }
    return loaded;
}
}
