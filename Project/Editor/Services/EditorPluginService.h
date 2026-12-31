#pragma once
#include "EditorPluginLoader.h"
#include <functional>
#include <memory>
#include <optional>

namespace NexusEngine {
class EditorSession;
class PropertyEditService;
class PanelRegistry;
class EditorCommandRegistry;
class MainMenuBar;
class EditorToolbarRegistry;
struct EditorContext;

/** Editor-only plugin host. Discovery is inert; only a queued explicit approval
 * loads a module, at the next frame boundary outside registry iteration. */
class EditorPluginService final {
public:
    EditorPluginService(std::filesystem::path root, EditorSession& session, PropertyEditService& properties,
        PanelRegistry& panels, EditorCommandRegistry& commands, MainMenuBar& menu,
        EditorToolbarRegistry& toolbar, std::function<bool()> canEdit);
    ~EditorPluginService();
    EditorPluginService(const EditorPluginService&) = delete;
    EditorPluginService& operator=(const EditorPluginService&) = delete;
    void RegisterManager();
    void DrawManager(const EditorContext& context);
    void Refresh();
    bool QueueApproved(const EditorPluginCandidate& candidate);
    void ProcessPending();
    void Shutdown() noexcept;
    [[nodiscard]] size_t LoadedCount() const noexcept;
    [[nodiscard]] const EditorPluginDiscovery& Discovery() const noexcept;
    [[nodiscard]] const std::string& Status() const noexcept;
    static NexusEditorImGuiLayoutV1 ImGuiLayout() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
