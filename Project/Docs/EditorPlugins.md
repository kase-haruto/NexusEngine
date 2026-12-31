# Editor Plugin SDK v1 (Windows x64)

## Quick start

The editor can be extended from a game project without adding engine source files or linking the plugin to NexusRuntime or NexusEditorSupport. Plugins are **trusted native code**, not sandboxed scripts. The host does not automatically execute DLLs from a project.

1. Copy the contents of `Templates/Samples/EditorPlugin/` from the exact SDK/development Engine into `<Game>/EditorPlugins/counterexample/`. Keep that directory separate from `Assets`, `Source` (game modules), and game `Bin`.
2. Use the manifest of the SDK/Editor you actually use. Debug and Release are separate ABI variants. Build the DLL with:

```powershell
& "<EngineRoot>/Tools/Project/Build-EditorPlugin.ps1" `
  -ProjectFile "<Game>/Game.nxproject" `
  -EngineManifest "<EngineManifest>.nxengine" `
  -PluginId counterexample -Configuration Release
```

The `EditorPlugins/counterexample/plugin.json` example:

```json
{
  "schemaVersion": 1,
  "id": "counterexample",
  "name": "Counter Example",
  "library": "bin/CounterExample.dll"
}
```

IDs are unique lowercase ASCII names (letters/digits, dot, hyphen, underscore). The folder name is exactly the ID. `library` is a relative `.dll` path within this folder. Each plugin may use its own `Plugin.vcxproj` importing `Nexus.EditorPlugin.props`. The build tool checks project/engine manifest/configuration and output location. The sample DLL contains only its private plugin state and the SDK's matching ImGui core.

3. Run the matching Editor. Open **Help > Editor Plugins** (also available in Window). The panel lists the canonical DLL path and SHA256. If you built a new DLL while the panel was open, click Rescan. Only click **Trust and load for this session** if you wrote or verified that native DLL and its source/dependencies. Approval is not persisted; another project or another session requires explicit approval. No DLL is executed merely by opening a project or this list.
4. Open **Window > Counter Example**, **Tools > Open Counter Example**, or the Counter toolbar button. Drag the panel tab into a dock area; close/reopen it without destroying plugin state. Click Increment, select an entity in Scene workspace, then click Translate X +1. Undo/Redo uses the normal Editor history. The sample changes a value in the edit world only, never the Play world.
5. To unload or rebuild a loaded DLL, restart the Editor. v1 has no DLL hot reload. Do not force-close a user document with unsaved changes.

## Public API and ownership

See `Public/Nexus/EditorPlugin.h` for the complete C layout, function pointer signatures, status values, and lifetimes. ABI1 requires exact descriptor size and a matching ImGui layout; build against the exact SDK, never share a C++ STL container/class across the DLL boundary.

| API | Meaning |
|---|---|
| `NexusGetEditorPlugin(abi, output)` | Sole C export; return ID, ABI, ImGui layout, initialize/shutdown. Metadata only. |
| `initialize(host, &state)` | Bind the host ImGui context and host allocator to the plugin's private ImGui library. Allocate own state. Register descriptors, not windows. The host table lives until shutdown. |
| `registerPanel` | ID, UTF-8 title, own user pointer, draw callback, initiallyOpen. The host creates/docks/owns window Begin/End. |
| `registerCommand`, `registerTool`, `registerToolbarButton` | Declare plugin-local IDs, execution/pure predicate, Tools menu entry, toolbar button. Host namespaces each ID as `EditorPlugin.<manifest-id>.<local-id>`. Only own commands may be referenced. |
| `openPanel` | Request own panel visibility at a frame boundary. |
| `getPrimarySelection`, `readEntityName`, `getLocalTranslation` | Query actual Scene edit world and primary selected entity using a copied persistent ID + document epoch. Caller-owned UTF-8 buffer; null/0 queries required byte count including NUL. |
| `setLocalTranslation` | Finite XYZ only, current Scene edit world and current primary ID only, rejects stale/deleted or unavailable target, pending edit, Play/animation preview, and other workspaces. Commits one existing PropertyEditService transaction for Undo/Redo. Call once on explicit Apply, not every drag frame. |
| `sectionHeading`, `button` | Host-rendered shared Widget for consistent Editor theme and DPI (panel draw callback only). Regular ImGui controls can also be drawn. |
| `shutdown(state)` | Stop/join threads, release all plugin allocations and plugin references. Clear only the private ImGui global context pointer; never destroy host context. |

Registration is initialization-only; host copies descriptor strings and does not borrow plugin container allocations. Host actions require UI thread and Draw/Command callback (command predicates only query their own state in v1). Unknown IDs, malformed layout and duplicate registrations are rejected. Failed registration rolls back all inserted entries before calling shutdown. Failed callback stops subsequent plugin callbacks until restart. Shutdown removes menu, toolbar, commands and panels before the DLL is released; a failed shutdown deliberately keeps the module and an inactive host token resident to avoid dangling code pointers. Editor workspace reconstruction retires plugins too and does not auto-reload them.

## ImGui compatibility

The SDK pins ImGui **1.92.9b / 19291**, matching `imconfig.h`, v145 x64, core source and MT/MTd variant. The descriptor compares exact sizes of IO, Style, ImVec2/4, ImDrawVert, ImDrawIdx, ImTextureID, ImGuiContext and build flags. `Nexus.EditorPlugin.props` compiles exactly `imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp` in the DLL with the same SDK config. No backend, renderer, context creation or custom `imconfig` flags are supported. SetCurrentContext to the host context and SetAllocatorFunctions to its allocator pair, so ImGui state memory isn't released by a different CRT. Do not use `NewFrame`, `Render`, `DestroyContext`, backend registration, independent context, retained host pointers, ImGui context hooks, arbitrary retained callbacks/draw callbacks, or unmatched Begin/End and Push/Pop. A plugin is native code and can still crash/corrupt the process if it violates this contract. Host calls use status results, not exceptions across C ABI. Synchronous UI callbacks must return promptly; worker code may not call the host API.

## Security and distribution

Only one level of `EditorPlugins` manifests is discovered; manifest and library have bounded sizes, IDs and relative paths are verified, reparse points/alias paths/hardlinks are rejected. Explicit loading recomputes fingerprints while protecting the file paths; changed files require a fresh approval after restart. The OS loader uses a restricted System32 search (plus Windows existing module rules). No arbitrary DLL discovery or project runtime module autoload is added. These checks prevent accidental execution, not malicious code behavior. Never trust an unknown DLL based only on its filename/hash.

The Editor SDK staging includes the public API, plugin props/build tool, matching ImGui core source and license/sample. The game runtime module ABI and library stay independent and `Package-Game.ps1` excludes the developer plugin subtree from distribution. This feature does not publish an SDK version automatically. Build only against installed releases that actually include this SDK API.

## v1 limitations

Local C++ native DLLs only, Windows x64 Debug/Release, no C#/Rust plugin API, no auto load or live DLL reload, no arbitrary ECS pointer/renderer access. Panel registration, Tools/Window/toolbar, shared widget basics, primary selection and translation are public today. Multi-entity transactions, arbitrary component editing and custom property kinds are future API additions. Undo history retains host-owned snapshots, not plugin code. No loading/rendering of plugins in a packaged game.
