#pragma once
#include <stddef.h>
#include <stdint.h>

/* Editor-only C ABI. All pointers are borrowed unless expressly documented.
 * A plugin is trusted native code, not a sandbox. Link neither NexusRuntime nor
 * NexusEditorSupport. Rebuild against the exact host's SDK for every ABI change. */
#define NEXUS_EDITOR_PLUGIN_ABI 1u
#define NEXUS_EDITOR_PLUGIN_ENTRY "NexusGetEditorPlugin"
#if defined(_WIN32)
#define NEXUS_EDITOR_CALL __cdecl
#else
#define NEXUS_EDITOR_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif
#pragma pack(push, 8)
typedef int32_t NexusEditorStatus;
enum {
    NEXUS_EDITOR_OK = 0,
    NEXUS_EDITOR_INVALID_ARGUMENT = 1,
    NEXUS_EDITOR_UNAVAILABLE = 2,
    NEXUS_EDITOR_INCOMPATIBLE = 3,
    NEXUS_EDITOR_FAILED = 4
};

/* Exact bundled ImGui configuration. buildFlags: bit 0 = debug CRT. The SDK
 * compiler props fix the remaining flags. The plugin must not override imconfig. */
typedef struct NexusEditorImGuiLayoutV1 {
    uint32_t versionNum, ioSize, styleSize, vec2Size, vec4Size, drawVertSize;
    uint32_t drawIdxSize, textureIdSize, contextSize, buildFlags;
} NexusEditorImGuiLayoutV1;

typedef struct NexusEditorEntityV1 {
    uint64_t epoch, high, low;
} NexusEditorEntityV1;
typedef struct NexusEditorVec3 {
    float x, y, z;
} NexusEditorVec3;

typedef NexusEditorStatus (NEXUS_EDITOR_CALL *NexusEditorCallbackV1)(void* user);
typedef uint32_t (NEXUS_EDITOR_CALL *NexusEditorCanExecuteV1)(void* user);

/* All descriptors are copied on successful registration. `user` belongs to
 * the plugin until shutdown. IDs are local ASCII identifiers; titles are UTF-8
 * literals and must not contain ImGui ## delimiters. Host owns window Begin/End. */
typedef struct NexusEditorPanelV1 {
    uint32_t structSize;
    const char* id;
    const char* title;
    void* user;
    NexusEditorCallbackV1 draw;
    uint32_t initiallyOpen;
} NexusEditorPanelV1;
typedef struct NexusEditorCommandV1 {
    uint32_t structSize;
    const char* id;
    void* user;
    NexusEditorCallbackV1 execute;
    NexusEditorCanExecuteV1 canExecute;
} NexusEditorCommandV1;

/* Host table is stable through shutdown. Registration is initialize-only.
 * All other services require the UI thread and an active plugin callback;
 * input/edit widgets require a panel draw callback. Do not retain Entity refs
 * across document epochs (the host rejects stale refs). No exceptions may
 * cross this ABI. Host API failures are reported as status codes. */
typedef struct NexusEditorHostV1 {
    uint32_t abiVersion, structSize;
    void* host;
    NexusEditorImGuiLayoutV1 imgui;
    void* imguiContext;
    void* (NEXUS_EDITOR_CALL *imguiAlloc)(size_t size, void* user);
    void (NEXUS_EDITOR_CALL *imguiFree)(void* ptr, void* user);
    void* imguiAllocatorUser;
    NexusEditorStatus (NEXUS_EDITOR_CALL *registerPanel)(void* host, const NexusEditorPanelV1* panel);
    NexusEditorStatus (NEXUS_EDITOR_CALL *registerCommand)(void* host, const NexusEditorCommandV1* command);
    NexusEditorStatus (NEXUS_EDITOR_CALL *registerTool)(void* host, const char* title, const char* commandId);
    NexusEditorStatus (NEXUS_EDITOR_CALL *registerToolbarButton)(void* host, const char* id, const char* title, const char* commandId);
    NexusEditorStatus (NEXUS_EDITOR_CALL *openPanel)(void* host, const char* panelId);
    NexusEditorStatus (NEXUS_EDITOR_CALL *getPrimarySelection)(void* host, NexusEditorEntityV1* entity);
    /* requiredBytes includes NUL. When buffer is too small, returns
     * INVALID_ARGUMENT and writes no partial text; null buffer + capacity zero queries size. */
    NexusEditorStatus (NEXUS_EDITOR_CALL *readEntityName)(void* host, NexusEditorEntityV1 entity, char* utf8, uint32_t capacity, uint32_t* requiredBytes);
    NexusEditorStatus (NEXUS_EDITOR_CALL *getLocalTranslation)(void* host, NexusEditorEntityV1 entity, NexusEditorVec3* value);
    /* One explicit command, one Undo transaction. Not a continuous drag API. */
    NexusEditorStatus (NEXUS_EDITOR_CALL *setLocalTranslation)(void* host, NexusEditorEntityV1 entity, NexusEditorVec3 value);
    NexusEditorStatus (NEXUS_EDITOR_CALL *sectionHeading)(void* host, const char* label, const char* icon);
    NexusEditorStatus (NEXUS_EDITOR_CALL *button)(void* host, const char* id, const char* label, uint32_t* clicked);
} NexusEditorHostV1;

typedef struct NexusEditorPluginV1 {
    uint32_t abiVersion, structSize;
    const char* id;
    NexusEditorImGuiLayoutV1 imgui;
    /* Initialize may return partial state on failure; shutdown must accept it.
     * On shutdown stop/join every worker and release all plugin allocations.
     * A failed shutdown keeps the library resident until process exit. */
    NexusEditorStatus (NEXUS_EDITOR_CALL *initialize)(const NexusEditorHostV1* host, void** state);
    NexusEditorStatus (NEXUS_EDITOR_CALL *shutdown)(void* state);
} NexusEditorPluginV1;
/* Export the function with C linkage and __declspec(dllexport). It only
 * supplies metadata; do not register or access the scene until initialize. */
typedef NexusEditorStatus (NEXUS_EDITOR_CALL *NexusGetEditorPluginFn)(uint32_t requestedAbi, NexusEditorPluginV1* output);
#pragma pack(pop)
#ifdef __cplusplus
}
static_assert(sizeof(NexusEditorImGuiLayoutV1) == 40);
static_assert(sizeof(NexusEditorEntityV1) == 24);
static_assert(sizeof(NexusEditorVec3) == 12);
#endif
