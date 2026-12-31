#pragma once
#include "Foundation/Error/Result.h"
#include "Public/Nexus/EditorPlugin.h"
#include <filesystem>
#include <string>
#include <vector>

namespace NexusEngine {
struct EditorPluginCandidate {
    std::string id, name;
    std::filesystem::path manifest, library;
    std::string manifestSha256, librarySha256;
    bool operator==(const EditorPluginCandidate&) const = default;
};
struct EditorPluginDiscovery {
    std::vector<EditorPluginCandidate> candidates;
    std::vector<std::string> warnings;
};

/** 承認済みDLLの寿命だけを所有する。Hostはcallback解除・shutdownを先に行う。 */
class EditorPluginModule final {
public:
    EditorPluginModule() = default;
    ~EditorPluginModule();
    EditorPluginModule(EditorPluginModule&& other) noexcept;
    EditorPluginModule& operator=(EditorPluginModule&& other) noexcept;
    EditorPluginModule(const EditorPluginModule&) = delete;
    EditorPluginModule& operator=(const EditorPluginModule&) = delete;
    const NexusEditorPluginV1& Descriptor() const noexcept;
    explicit operator bool() const noexcept;
    void Reset() noexcept;
    /** shutdown失敗時、参照が残るnative codeを解放しない。プロセス終了まで保持。 */
    void Abandon() noexcept;
private:
    friend class EditorPluginLoader;
    void* handle_ = nullptr;
    NexusEditorPluginV1 descriptor_{};
};

/** 直下のEditorPluginsだけを検出し、明示承認のfingerprintと一致したDLLのみロード。 */
class EditorPluginLoader final {
public:
    static Result<EditorPluginDiscovery> Discover(const std::filesystem::path& projectRoot);
    static Result<EditorPluginModule> LoadApproved(const std::filesystem::path& projectRoot,
        const EditorPluginCandidate& approved, const NexusEditorImGuiLayoutV1& expectedLayout);
};
}
