#include "EditorPluginService.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Gui/Panels/PanelRegistry.h"
#include "Editor/Gui/MainMenuBar.h"
#include "Editor/Gui/EditorToolbarRegistry.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/Components/NameComponent.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <set>
#include <thread>

namespace NexusEngine {
namespace {
constexpr size_t kMaxRegistrations = 64;
enum class Phase { Idle, Initialize, Draw, Command, Check, Shutdown };

std::optional<std::string> CheckedText(const char* source, size_t max, bool identifier) {
    if (!source) {
        return std::nullopt;
    }
    size_t length = 0;
    while (length <= max && source[length] != '\0') {
        ++length;
    }
    if (length == 0 || length > max) {
        return std::nullopt;
    }
    std::string value(source, length);
    if (identifier) {
        for (const unsigned char c : value) {
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-')) {
                return std::nullopt;
            }
        }
    } else {
        if (value.find("##") != std::string::npos || std::ranges::any_of(value, [](unsigned char c) {
                return c < 32 || c == 127;
            }) || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                static_cast<int>(value.size()), nullptr, 0) == 0) {
            return std::nullopt;
        }
    }
    return value;
}

std::string Label(const std::string& title, const std::string& id) {
    return title + (title.back() == '#' ? " ###" : "###") + id;
}

// A failed shutdown indicates a native module may still own threads/callbacks.
// Do not unload it or give the same module ID a second live instance this process.
std::set<std::string>& AbandonedPlugins() {
    static std::set<std::string> ids;
    return ids;
}

class PluginPanel final : public IEditorPanel {
public:
    PluginPanel(std::string id, std::string title, std::function<void(const EditorContext&)> draw)
        : id_(std::move(id)), title_(std::move(title)), draw_(std::move(draw)) {}
    std::string_view Id() const noexcept override { return id_; }
    std::string_view TitleKey() const noexcept override { return title_; }
    void Draw(const EditorContext& context) override { draw_(context); }
private:
    std::string id_, title_;
    std::function<void(const EditorContext&)> draw_;
};
}

struct EditorPluginService::Impl {
    struct Panel {
        std::string id, title;
        void* user;
        NexusEditorCallbackV1 draw;
        bool initiallyOpen;
    };
    struct Command {
        std::string id;
        void* user;
        NexusEditorCallbackV1 execute;
        NexusEditorCanExecuteV1 canExecute;
    };
    struct Tool { std::string title, command; };
    struct Toolbar { std::string id, title, command; };
    struct Record {
        Impl* owner;
        const std::thread::id thread = std::this_thread::get_id();
        std::string id;
        EditorPluginModule module;
        NexusEditorHostV1 host{};
        void* state = nullptr;
        Phase phase = Phase::Idle;
        bool initialized = false, rejectedRegistration = false, faulted = false;
        std::vector<Panel> panels;
        std::vector<Command> commands;
        std::vector<Tool> tools;
        std::vector<Toolbar> toolbar;
        std::vector<std::string> placedPanels, placedCommands, placedTools, placedToolbar;
        std::optional<std::string> openNext;

        Record(Impl& value, std::string identifier, EditorPluginModule loaded)
            : owner(&value), id(std::move(identifier)), module(std::move(loaded)) {}
        std::string Global(const std::string& local) const { return "EditorPlugin." + id + "." + local; }
    };
    struct Scope {
        Record& record;
        explicit Scope(Record& value, Phase requested) : record(value) { record.phase = requested; }
        ~Scope() { record.phase = Phase::Idle; }
    };

    std::filesystem::path root;
    EditorSession& session;
    PropertyEditService& properties;
    PanelRegistry& panels;
    EditorCommandRegistry& commands;
    MainMenuBar& menu;
    EditorToolbarRegistry& toolbar;
    std::function<bool()> canEdit;
    EditorPluginDiscovery discovery;
    std::vector<std::unique_ptr<Record>> loaded;
    std::optional<EditorPluginCandidate> pending;
    std::set<std::string> attempted;
    std::string status;
    bool scanned = false, stopping = false;

    Impl(std::filesystem::path project, EditorSession& s, PropertyEditService& p, PanelRegistry& registry,
        EditorCommandRegistry& c, MainMenuBar& m, EditorToolbarRegistry& t, std::function<bool()> allow)
        : root(std::move(project)), session(s), properties(p), panels(registry), commands(c), menu(m), toolbar(t),
          canEdit(std::move(allow)) {}

    bool Callable() const {
        return !stopping && !session.IsPlaying() && !session.HasAnimationPreview();
    }
    bool Editable() const {
        return Callable() && session.GetLevel() &&
            (!canEdit || canEdit());
    }
    static Record* RecordIn(void* context, Phase phase) noexcept {
        auto* record = static_cast<Record*>(context);
        if (!record || record->thread != std::this_thread::get_id() || !record->owner || record->phase != phase) {
            return nullptr;
        }
        return record;
    }
    static Record* Active(void* context, bool drawingOnly = false) noexcept {
        auto* record = static_cast<Record*>(context);
        if (!record || record->thread != std::this_thread::get_id() || !record->owner || record->faulted) {
            return nullptr;
        }
        if (record->phase != Phase::Draw && (drawingOnly || record->phase != Phase::Command)) {
            return nullptr;
        }
        return record;
    }
    static NexusEditorStatus Reject(Record* record) noexcept {
        if (record) {
            record->rejectedRegistration = true;
        }
        return NEXUS_EDITOR_INVALID_ARGUMENT;
    }
    template<class Callback>
    static NexusEditorStatus Register(void* context, Callback&& action) noexcept {
        auto* record = RecordIn(context, Phase::Initialize);
        if (!record) {
            return NEXUS_EDITOR_UNAVAILABLE;
        }
        try {
            if (record->panels.size() + record->commands.size() + record->tools.size() + record->toolbar.size() >= kMaxRegistrations || !action(*record)) {
                return Reject(record);
            }
            return NEXUS_EDITOR_OK;
        } catch (...) {
            record->rejectedRegistration = true;
            return NEXUS_EDITOR_FAILED;
        }
    }
    template<class Callback>
    static NexusEditorStatus Use(void* context, Callback&& action, bool drawOnly = false) noexcept {
        auto* record = Active(context, drawOnly);
        if (!record) {
            return NEXUS_EDITOR_UNAVAILABLE;
        }
        try {
            return action(*record);
        } catch (...) {
            return NEXUS_EDITOR_FAILED;
        }
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL RegisterPanel(void* context, const NexusEditorPanelV1* value) noexcept {
        return Register(context, [&](Record& r) {
            if (!value || value->structSize != sizeof(*value) || !value->draw || value->initiallyOpen > 1) {
                return false;
            }
            auto id = CheckedText(value->id, 64, true);
            auto title = CheckedText(value->title, 256, false);
            if (!id || !title || std::ranges::any_of(r.panels, [&](const auto& item) { return item.id == *id; })) {
                return false;
            }
            r.panels.push_back({std::move(*id), std::move(*title), value->user, value->draw, value->initiallyOpen != 0});
            return true;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL RegisterCommand(void* context, const NexusEditorCommandV1* value) noexcept {
        return Register(context, [&](Record& r) {
            if (!value || value->structSize != sizeof(*value) || !value->execute) {
                return false;
            }
            auto id = CheckedText(value->id, 64, true);
            if (!id || std::ranges::any_of(r.commands, [&](const auto& item) { return item.id == *id; })) {
                return false;
            }
            r.commands.push_back({std::move(*id), value->user, value->execute, value->canExecute});
            return true;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL RegisterTool(void* context, const char* label, const char* commandId) noexcept {
        return Register(context, [&](Record& r) {
            auto title = CheckedText(label, 256, false);
            auto command = CheckedText(commandId, 64, true);
            if (!title || !command || std::ranges::any_of(r.tools, [&](const auto& item) { return item.command == *command; })) {
                return false;
            }
            r.tools.push_back({std::move(*title), std::move(*command)});
            return true;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL RegisterToolbar(void* context, const char* localId, const char* label, const char* commandId) noexcept {
        return Register(context, [&](Record& r) {
            auto id = CheckedText(localId, 64, true);
            auto title = CheckedText(label, 256, false);
            auto command = CheckedText(commandId, 64, true);
            if (!id || !title || !command || std::ranges::any_of(r.toolbar, [&](const auto& item) { return item.id == *id; })) {
                return false;
            }
            r.toolbar.push_back({std::move(*id), std::move(*title), std::move(*command)});
            return true;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL OpenPanel(void* context, const char* localId) noexcept {
        return Use(context, [&](Record& r) -> NexusEditorStatus {
            auto id = CheckedText(localId, 64, true);
            if (!id || !std::ranges::any_of(r.panels, [&](const auto& item) { return item.id == *id; })) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            r.openNext = r.Global(*id);
            return NEXUS_EDITOR_OK;
        });
    }
    Entity Resolve(NexusEditorEntityV1 ref) {
        if (!Editable() || ref.epoch != session.Generation() || (!ref.high && !ref.low)) {
            return {};
        }
        return session.GetLevel()->FindEntity({ref.high, ref.low});
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL GetPrimary(void* context, NexusEditorEntityV1* out) noexcept {
        if (out) {
            *out = {};
        }
        return Use(context, [&](Record& r) -> NexusEditorStatus {
            if (!out) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            auto& self = *r.owner;
            const auto id = self.session.Selection().Primary();
            const NexusEditorEntityV1 ref{self.session.Generation(), id.high, id.low};
            if (!self.Resolve(ref).IsAlive()) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            *out = ref;
            return NEXUS_EDITOR_OK;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL ReadName(void* context, NexusEditorEntityV1 ref, char* out,
        uint32_t capacity, uint32_t* required) noexcept {
        if (required) {
            *required = 0;
        }
        return Use(context, [&](Record& r) -> NexusEditorStatus {
            if (!required || (!out && capacity != 0)) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            auto entity = r.owner->Resolve(ref);
            const auto* name = entity.GetComponent<NameComponent>();
            if (!name) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            if (name->name.size() >= UINT32_MAX) {
                return NEXUS_EDITOR_FAILED;
            }
            *required = static_cast<uint32_t>(name->name.size() + 1);
            if (!out && capacity == 0) {
                return NEXUS_EDITOR_OK;
            }
            if (capacity < *required) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            std::memcpy(out, name->name.c_str(), *required);
            return NEXUS_EDITOR_OK;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL GetTranslation(void* context, NexusEditorEntityV1 ref, NexusEditorVec3* out) noexcept {
        if (out) {
            *out = {};
        }
        return Use(context, [&](Record& r) -> NexusEditorStatus {
            if (!out) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            auto entity = r.owner->Resolve(ref);
            if (!entity.IsAlive()) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            const auto value = r.owner->properties.Read({{ref.high, ref.low}, "Transform", "translation"});
            const auto* xyz = value ? std::get_if<std::array<float, 3>>(&*value) : nullptr;
            if (!xyz) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            *out = {(*xyz)[0], (*xyz)[1], (*xyz)[2]};
            return NEXUS_EDITOR_OK;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL SetTranslation(void* context, NexusEditorEntityV1 ref, NexusEditorVec3 value) noexcept {
        return Use(context, [&](Record& r) -> NexusEditorStatus {
            if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            auto& owner = *r.owner;
            const PersistentId id{ref.high, ref.low};
            // A cached handle must not move another selection, document, or play world.
            if (!owner.Resolve(ref).IsAlive() || owner.session.Selection().Primary() != id || owner.properties.HasPendingChanges()) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            const PropertyHandle handle{id, "Transform", "translation"};
            if (!owner.properties.Read(handle)) {
                return NEXUS_EDITOR_UNAVAILABLE;
            }
            owner.properties.Begin(handle);
            if (!owner.properties.Preview(handle, std::array<float, 3>{value.x, value.y, value.z})) {
                static_cast<void>(owner.properties.Cancel());
                return NEXUS_EDITOR_FAILED;
            }
            owner.properties.Commit();
            return NEXUS_EDITOR_OK;
        });
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL Heading(void* context, const char* label, const char* icon) noexcept {
        return Use(context, [&](Record&) -> NexusEditorStatus {
            const auto title = CheckedText(label, 256, false);
            const auto iconKey = icon && *icon ? CheckedText(icon, 128, false) : std::optional<std::string>(std::string{});
            if (!title || !iconKey) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            UI::IconSectionHeading(*iconKey, *title);
            return NEXUS_EDITOR_OK;
        }, true);
    }
    static NexusEditorStatus NEXUS_EDITOR_CALL Button(void* context, const char* id, const char* label, uint32_t* clicked) noexcept {
        if (clicked) {
            *clicked = 0;
        }
        return Use(context, [&](Record&) -> NexusEditorStatus {
            const auto key = CheckedText(id, 64, true);
            const auto title = CheckedText(label, 256, false);
            if (!key || !title || !clicked) {
                return NEXUS_EDITOR_INVALID_ARGUMENT;
            }
            *clicked = UI::EditorIconButton("", Label(*title, *key).c_str()) ? 1u : 0u;
            return NEXUS_EDITOR_OK;
        }, true);
    }
    void Fault(Record& r, const char* reason) {
        r.faulted = true;
        status = r.id + ": " + reason;
        NEXUS_LOG_WARNING("EditorPlugin", status);
    }
    void Invoke(Record& r, NexusEditorCallbackV1 fn, void* user, Phase phase) {
        if (r.faulted || !fn || r.phase != Phase::Idle || !Callable() || !ImGui::GetCurrentContext() || !ImGui::GetCurrentContext()->WithinFrameScope) {
            return;
        }
        Scope scope(r, phase);
        ImGuiErrorRecoveryState recovery{};
        ImGui::ErrorRecoveryStoreState(&recovery);
        NexusEditorStatus result = NEXUS_EDITOR_FAILED;
        try {
            result = fn(user);
        } catch (...) {
            // Native plug-ins must catch their own exceptions. This is a final guard,
            // not a guarantee of recovery from access violations/memory corruption.
        }
        ImGui::ErrorRecoveryTryToRecoverState(&recovery);
        if (result != NEXUS_EDITOR_OK) {
            Fault(r, "Callback failed; restart the editor to retry.");
        }
    }
    bool CanCommand(Record& r, const Command& command) {
        if (r.faulted || r.phase != Phase::Idle || !Callable()) {
            return false;
        }
        if (!command.canExecute) {
            return true;
        }
        Scope scope(r, Phase::Check);
        try {
            return command.canExecute(command.user) != 0;
        } catch (...) {
            Fault(r, "Command predicate failed; restart the editor to retry.");
            return false;
        }
    }
    bool Install(Record& r) {
        const auto hasCommand = [&](const std::string& id) {
            return std::ranges::any_of(r.commands, [&](const auto& item) { return item.id == id; });
        };
        if (r.panels.empty() || std::ranges::any_of(r.tools, [&](const auto& t) { return !hasCommand(t.command); }) ||
            std::ranges::any_of(r.toolbar, [&](const auto& t) { return !hasCommand(t.command); })) {
            return false;
        }
        for (const auto& command : r.commands) {
            const std::string id = r.Global(command.id);
            r.placedCommands.push_back(id);
            if (!commands.Register(id, {[this, &r, command] { Invoke(r, command.execute, command.user, Phase::Command); },
                [this, &r, command] { return CanCommand(r, command); }})) {
                r.placedCommands.pop_back();
                return false;
            }
        }
        for (const auto& panel : r.panels) {
            const std::string id = r.Global(panel.id);
            r.placedPanels.push_back(id);
            if (!panels.Register(std::make_unique<PluginPanel>(id, panel.title, [this, &r, panel](const EditorContext& context) {
                    if (r.faulted) {
                        ImGui::TextWrapped("%s", context.text.Text("plugins.callbackFailed").c_str());
                    } else if (!Callable()) {
                        ImGui::TextWrapped("%s", context.text.Text("plugins.editOnly").c_str());
                    } else {
                        Invoke(r, panel.draw, panel.user, Phase::Draw);
                    }
                }), panel.initiallyOpen)) {
                r.placedPanels.pop_back();
                return false;
            }
        }
        for (const auto& item : r.toolbar) {
            const auto id = r.Global(item.id);
            r.placedToolbar.push_back(id);
            if (!toolbar.RegisterButton(id, item.title, r.Global(item.command))) {
                r.placedToolbar.pop_back();
                return false;
            }
        }
        for (const auto& tool : r.tools) {
            const auto id = r.Global(tool.command);
            r.placedTools.push_back(id);
            menu.RegisterTool({tool.title, id});
        }
        return true;
    }
    void Unregister(Record& r) noexcept {
        for (const auto& id : r.placedTools) {
            menu.UnregisterTool(id);
        }
        for (const auto& id : r.placedToolbar) {
            toolbar.Unregister(id);
        }
        for (const auto& id : r.placedCommands) {
            commands.Unregister(id);
        }
        for (const auto& id : r.placedPanels) {
            panels.Unregister(id);
        }
        r.placedTools.clear();
        r.placedToolbar.clear();
        r.placedCommands.clear();
        r.placedPanels.clear();
    }
    void Retire(std::unique_ptr<Record> r) noexcept {
        // Destroy every host-side callback, factory, panel and command before
        // plugin state is freed. No unload/reload is performed inside a frame.
        Unregister(*r);
        NexusEditorStatus result = NEXUS_EDITOR_FAILED;
        if (r->initialized) {
            Scope scope(*r, Phase::Shutdown);
            try {
                result = r->module.Descriptor().shutdown(r->state);
            } catch (...) {}
        } else {
            result = NEXUS_EDITOR_OK;
        }
        if (result != NEXUS_EDITOR_OK) {
            NEXUS_LOG_WARNING("EditorPlugin", "Plugin shutdown failed; retaining DLL until process exit.");
            try { AbandonedPlugins().insert(r->id); } catch (...) {}
            r->owner = nullptr;
            r->module.Abandon();
            // Preserve the disabled host token as well as code for a misbehaving
            // plugin thread. Its API calls can no longer reach editor state.
            static_cast<void>(r.release());
        } else {
            r->module.Reset();
        }
    }
    void Load(const EditorPluginCandidate& candidate) {
        if (!ImGui::GetCurrentContext() || !Callable() || attempted.contains(candidate.id) || AbandonedPlugins().contains(candidate.id)) {
            status = "Plugin load unavailable in the current editor state; restart if already attempted.";
            return;
        }
        attempted.insert(candidate.id);
        auto module = EditorPluginLoader::LoadApproved(root, candidate, EditorPluginService::ImGuiLayout());
        if (!module) {
            status = candidate.id + ": " + module.error().GetMessageText();
            NEXUS_LOG_WARNING("EditorPlugin", status);
            return;
        }
        auto r = std::make_unique<Record>(*this, candidate.id, std::move(*module));
        ImGuiMemAllocFunc allocate = nullptr;
        ImGuiMemFreeFunc release = nullptr;
        void* allocatorUser = nullptr;
        ImGui::GetAllocatorFunctions(&allocate, &release, &allocatorUser);
        r->host = {NEXUS_EDITOR_PLUGIN_ABI, sizeof(NexusEditorHostV1), r.get(), EditorPluginService::ImGuiLayout(),
            ImGui::GetCurrentContext(), allocate, release, allocatorUser,
            RegisterPanel, RegisterCommand, RegisterTool, RegisterToolbar, OpenPanel, GetPrimary, ReadName,
            GetTranslation, SetTranslation, Heading, Button};
        NexusEditorStatus result = NEXUS_EDITOR_FAILED;
        r->initialized = true;
        {
            Scope scope(*r, Phase::Initialize);
            try {
                result = r->module.Descriptor().initialize(&r->host, &r->state);
            } catch (...) {}
        }
        bool installed = false;
        // Ensure moving the final owning pointer cannot fail after callbacks are registered.
        try {
            loaded.reserve(loaded.size() + 1);
            installed = result == NEXUS_EDITOR_OK && !r->rejectedRegistration && Install(*r);
        } catch (...) {}
        if (!installed) {
            status = candidate.id + ": initialization or registration failed; restart to retry.";
            NEXUS_LOG_WARNING("EditorPlugin", status);
            Retire(std::move(r));
            return;
        }
        status = candidate.id + ": loaded for this session.";
        NEXUS_LOG_INFO("EditorPlugin", status);
        loaded.push_back(std::move(r));
    }
};

EditorPluginService::EditorPluginService(std::filesystem::path root, EditorSession& session, PropertyEditService& properties,
        PanelRegistry& panels, EditorCommandRegistry& commands, MainMenuBar& menu, EditorToolbarRegistry& toolbar,
        std::function<bool()> canEdit)
    : impl_(std::make_unique<Impl>(std::move(root), session, properties, panels, commands, menu, toolbar, std::move(canEdit))) {}
EditorPluginService::~EditorPluginService() { Shutdown(); }
NexusEditorImGuiLayoutV1 EditorPluginService::ImGuiLayout() noexcept {
#ifdef _DEBUG
    constexpr uint32_t debug = 1;
#else
    constexpr uint32_t debug = 0;
#endif
    return {IMGUI_VERSION_NUM, sizeof(ImGuiIO), sizeof(ImGuiStyle), sizeof(ImVec2), sizeof(ImVec4),
        sizeof(ImDrawVert), sizeof(ImDrawIdx), sizeof(ImTextureID), sizeof(ImGuiContext), debug};
}
void EditorPluginService::RegisterManager() {
    impl_->panels.Register(std::make_unique<PluginPanel>("EditorPluginManager", "plugins.title",
        [this](const EditorContext& context) { DrawManager(context); }), false);
    impl_->commands.Register("help.editorPlugins", {[this] { impl_->panels.Open("EditorPluginManager"); }});
}
void EditorPluginService::Refresh() {
    impl_->scanned = true;
    auto result = EditorPluginLoader::Discover(impl_->root);
    if (!result) {
        impl_->discovery = {};
        impl_->status = result.error().GetMessageText();
    } else {
        impl_->discovery = std::move(*result);
        impl_->status.clear();
    }
}
bool EditorPluginService::QueueApproved(const EditorPluginCandidate& candidate) {
    if (impl_->stopping || !impl_->Callable() || impl_->pending || impl_->attempted.contains(candidate.id) ||
        AbandonedPlugins().contains(candidate.id) ||
        std::ranges::find(impl_->discovery.candidates, candidate) == impl_->discovery.candidates.end()) {
        return false;
    }
    impl_->pending = candidate;
    return true;
}
void EditorPluginService::ProcessPending() {
    if (impl_->pending) {
        const auto candidate = std::move(*impl_->pending);
        impl_->pending.reset();
        impl_->Load(candidate);
    }
    for (auto& r : impl_->loaded) {
        if (r->openNext) {
            impl_->panels.Open(*r->openNext);
            r->openNext.reset();
        }
    }
}
void EditorPluginService::DrawManager(const EditorContext& context) {
    if (!impl_->scanned) {
        Refresh();
    }
    const auto& text = context.text;
    UI::IconSectionHeading("settings", text.Text("plugins.title"));
    ImGui::TextWrapped("%s", text.Text("plugins.trustWarning").c_str());
    ImGui::TextWrapped("%s", text.Text("plugins.folder").c_str());
    if (ImGui::Button(text.Label("plugins.scan", "Scan").c_str())) {
        Refresh();
    }
    if (impl_->discovery.candidates.empty()) {
        ImGui::TextDisabled("%s", text.Text("plugins.empty").c_str());
    }
    for (const auto& warning : impl_->discovery.warnings) {
        ImGui::TextWrapped("%s", warning.c_str());
    }
    if (!impl_->status.empty()) {
        ImGui::TextWrapped("%s", impl_->status.c_str());
    }
    for (const auto& candidate : impl_->discovery.candidates) {
        ImGui::PushID(candidate.id.c_str());
        ImGui::Separator();
        ImGui::TextUnformatted(candidate.name.c_str());
        ImGui::TextDisabled("%s", candidate.id.c_str());
        const auto path = candidate.library.u8string();
        ImGui::TextWrapped("%s", reinterpret_cast<const char*>(path.c_str()));
        ImGui::TextWrapped("SHA256: %s", candidate.librarySha256.c_str());
        const auto loaded = std::ranges::find_if(impl_->loaded, [&](const auto& r) { return r->id == candidate.id; });
        if (loaded != impl_->loaded.end()) {
            ImGui::TextUnformatted(text.Text((*loaded)->faulted ? "plugins.callbackFailed" : "plugins.loaded").c_str());
        } else if (impl_->attempted.contains(candidate.id) || AbandonedPlugins().contains(candidate.id)) {
            ImGui::TextDisabled("%s", text.Text("plugins.restart").c_str());
        } else {
            ImGui::BeginDisabled(!impl_->Callable() || impl_->pending.has_value());
            if (ImGui::Button(text.Label("plugins.approve", "Approve").c_str())) {
                QueueApproved(candidate);
            }
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
}
void EditorPluginService::Shutdown() noexcept {
    if (!impl_ || impl_->stopping) {
        return;
    }
    impl_->stopping = true;
    impl_->pending.reset();
    while (!impl_->loaded.empty()) {
        auto item = std::move(impl_->loaded.back());
        impl_->loaded.pop_back();
        impl_->Retire(std::move(item));
    }
    impl_->commands.Unregister("help.editorPlugins");
    impl_->panels.Unregister("EditorPluginManager");
}
size_t EditorPluginService::LoadedCount() const noexcept { return impl_->loaded.size(); }
const EditorPluginDiscovery& EditorPluginService::Discovery() const noexcept { return impl_->discovery; }
const std::string& EditorPluginService::Status() const noexcept { return impl_->status; }
}
