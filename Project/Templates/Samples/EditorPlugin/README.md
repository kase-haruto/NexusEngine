# Editor Plugin SDK v1: CounterExample

Copy only the contents of this sample to your game project's `EditorPlugins/counterexample/`.
The plugin is an opt-in trusted native C++ DLL, not sandboxed code. No game/engine-library link, no own ImGui renderer or context.
Build against the exact same installed or development Engine manifest and x64 Debug/Release variant that the Editor runs.

```powershell
& "<SDK>/Tools/Project/Build-EditorPlugin.ps1" -ProjectFile "<Game>/Game.nxproject" -EngineManifest "<Engine>/NexusEngine.Debug.nxengine" -PluginId counterexample -Configuration Debug
```

This builds `EditorPlugins/counterexample/bin/CounterExample.dll` as declared in plugin.json.
To build Release supply the corresponding Release engine manifest and configuration. Do not mix build variants.
Open Help > Editor Plugins (or Window > Editor Plugins), inspect the canonical DLL path/SHA256 and click Trust and load for this session only if you trust your own build. Then open Window > Counter Example, Tools > Open Counter Example, or the Counter toolbar button. Never build or load unknown native code: the DLL and project build scripts are not sandboxed. Restart the Editor to unload/reload it before rebuilding the locked DLL. Approval is required in every new session.
The example registers a panel, a Tools menu command and a toolbar command. It uses regular ImGui widgets in the host context, shared heading/button APIs, selected entity names and translation editing.
Select an editable entity, then press Translate X +1 once and use Undo to restore it. The sample never edits a scene every frame.
The game packaging allowlist excludes EditorPlugins. Neither the DLL nor its SDK belongs to the runtime package.
