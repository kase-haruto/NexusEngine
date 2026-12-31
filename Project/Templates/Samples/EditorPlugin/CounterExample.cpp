#include <Nexus/EditorPlugin.h>
#include <imgui_internal.h>
#include <imgui.h>
#include <cstring>
#include <new>
#include <vector>

namespace {
constexpr char PluginId[] = "counterexample";
NexusEditorImGuiLayoutV1 Layout() {
    constexpr uint32_t debug =
#ifdef _DEBUG
        1u;
#else
        0u;
#endif
    return {IMGUI_VERSION_NUM, sizeof(ImGuiIO), sizeof(ImGuiStyle), sizeof(ImVec2), sizeof(ImVec4),
        sizeof(ImDrawVert), sizeof(ImDrawIdx), sizeof(ImTextureID), sizeof(ImGuiContext), debug};
}
struct State {
    const NexusEditorHostV1* api = nullptr;
    uint32_t count = 0;
};
NexusEditorStatus NEXUS_EDITOR_CALL Open(void* user) {
    try {
        auto& state = *static_cast<State*>(user);
        return state.api->openPanel(state.api->host, "counter");
    } catch (...) {
        return NEXUS_EDITOR_FAILED;
    }
}
NexusEditorStatus NEXUS_EDITOR_CALL Draw(void* user) {
    try {
        auto& state = *static_cast<State*>(user);
        const auto* api = state.api;
        // Host owns Begin/End and frame. Never create a second context/backend.
        if (ImGui::Button("Increment using ImGui")) {
            ++state.count;
        }
        ImGui::Text("Counter: %u", state.count);
        if (api->sectionHeading(api->host, "Selected entity", "") != NEXUS_EDITOR_OK) {
            return NEXUS_EDITOR_FAILED;
        }
        NexusEditorEntityV1 selected{};
        if (api->getPrimarySelection(api->host, &selected) != NEXUS_EDITOR_OK) {
            ImGui::TextDisabled("Select an entity in the Outliner.");
            return NEXUS_EDITOR_OK;
        }
        uint32_t size = 0;
        api->readEntityName(api->host, selected, nullptr, 0, &size);
        if (size > 0 && size <= 16384) {
            std::vector<char> name(size);
            if (api->readEntityName(api->host, selected, name.data(), size, &size) == NEXUS_EDITOR_OK) {
                ImGui::TextUnformatted(name.data());
            }
        }
        NexusEditorVec3 translation{};
        if (api->getLocalTranslation(api->host, selected, &translation) == NEXUS_EDITOR_OK) {
            ImGui::Text("Local position: %.3f, %.3f, %.3f", translation.x, translation.y, translation.z);
            uint32_t clicked = 0;
            if (api->button(api->host, "moveX", "Translate X +1 (Undo supported)", &clicked) == NEXUS_EDITOR_OK && clicked) {
                translation.x += 1.0f;
                if (api->setLocalTranslation(api->host, selected, translation) != NEXUS_EDITOR_OK) {
                    ImGui::TextUnformatted("Edit unavailable.");
                }
            }
        }
        return NEXUS_EDITOR_OK;
    } catch (...) {
        return NEXUS_EDITOR_FAILED;
    }
}
NexusEditorStatus NEXUS_EDITOR_CALL Initialize(const NexusEditorHostV1* api, void** stateOut) {
    try {
        if (!api || !stateOut || api->abiVersion != NEXUS_EDITOR_PLUGIN_ABI ||
            api->structSize < sizeof(NexusEditorHostV1) || !api->imguiContext || !api->imguiAlloc || !api->imguiFree) {
            return NEXUS_EDITOR_INVALID_ARGUMENT;
        }
        const auto layout = Layout();
        if (std::memcmp(&layout, &api->imgui, sizeof(layout)) != 0) {
            return NEXUS_EDITOR_INCOMPATIBLE;
        }
        ImGui::SetAllocatorFunctions(api->imguiAlloc, api->imguiFree, api->imguiAllocatorUser);
        ImGui::SetCurrentContext(static_cast<ImGuiContext*>(api->imguiContext));
        auto* state = new (std::nothrow) State{api, 0};
        if (!state) {
            return NEXUS_EDITOR_FAILED;
        }
        // Host calls shutdown on partial initialization as well.
        *stateOut = state;
        const NexusEditorPanelV1 panel{sizeof(NexusEditorPanelV1), "counter", "Counter Example", state, Draw, 1};
        const NexusEditorCommandV1 command{sizeof(NexusEditorCommandV1), "openCounter", state, Open, nullptr};
        if (api->registerPanel(api->host, &panel) != NEXUS_EDITOR_OK ||
            api->registerCommand(api->host, &command) != NEXUS_EDITOR_OK ||
            api->registerTool(api->host, "Open Counter Example", "openCounter") != NEXUS_EDITOR_OK ||
            api->registerToolbarButton(api->host, "counterButton", "Counter", "openCounter") != NEXUS_EDITOR_OK) {
            return NEXUS_EDITOR_FAILED;
        }
        return NEXUS_EDITOR_OK;
    } catch (...) {
        return NEXUS_EDITOR_FAILED;
    }
}
NexusEditorStatus NEXUS_EDITOR_CALL Shutdown(void* state) {
    try {
        delete static_cast<State*>(state);
        // Only clear the private module's pointer; the Host owns/destructs the context.
        ImGui::SetCurrentContext(nullptr);
        return NEXUS_EDITOR_OK;
    } catch (...) {
        return NEXUS_EDITOR_FAILED;
    }
}
}
extern "C" __declspec(dllexport) NexusEditorStatus NEXUS_EDITOR_CALL NexusGetEditorPlugin(
    uint32_t requestedAbi, NexusEditorPluginV1* output) {
    if (!output || requestedAbi != NEXUS_EDITOR_PLUGIN_ABI || output->structSize < sizeof(NexusEditorPluginV1)) {
        return NEXUS_EDITOR_INCOMPATIBLE;
    }
    *output = {NEXUS_EDITOR_PLUGIN_ABI, sizeof(NexusEditorPluginV1), PluginId, Layout(), Initialize, Shutdown};
    return NEXUS_EDITOR_OK;
}
