# VS CodeでのC#補完・診断・ブレークポイント

2026-11-27の開発ソースに追加。配布済みSDKへ自動では反映されない。

## 編集の準備

1. 修正版SDKでゲームのEditorを **DebugまたはDevelop** でBuildする。
2. ゲーム直下へ生成された `Nexus.CSharp.code-workspace` をVS Codeで開く。
3. 推奨拡張の **C#** (`ms-dotnettools.csharp`) と、Mono Projectでは **Mono Debug** (`ms-vscode.mono-debug`) をインストールする。
4. VS Codeのウィンドウを再読み込みし、C#プロジェクトの読み込みとrestoreの完了を待つ。

ワークスペースは全C#モジュールを `.vscode/NexusScripts.sln` にまとめ、エンジンAPIへの参照を言語サーバーへ渡す。これによりNexus.Managedの補完・引数情報・型検査と、構文エラーの赤い波線を利用できる。追加モジュール後は再Buildする。APIを追加した場合もエンジンとゲームを再Buildする。

Mono/net48ではC#拡張のOmniSharp経路を指定する。Microsoftの[C#拡張の.NET Framework対応手順](https://marketplace.visualstudio.com/items?itemName=ms-dotnettools.csharp)に従い、`dotnet.server.useOmnisharp=true`、`omnisharp.useModernNet=false` を使用する。Visual StudioのMSBuildと.NET Framework 4.8の開発ツールも必要。`.cs` 単体を開いただけのウィンドウでは、必ずゲームのワークスペースを開き直す。

生成するものは専用workspace、C#専用solution、`Nexus.CSharp.props` とその `Directory.Build.props` へのImport。既存の `.vscode/settings.json` / `launch.json` / `tasks.json` は変更しない。専用生成ファイルは次のBuildで更新されるので、個人用設定は別workspaceへ保存する。

既存のビルド済みゲームにも手動で設定を生成できる。

```powershell
& '<修正版SDK>/Tools/Project/Configure-CSharpWorkspace.ps1' `
  -ProjectFile '<ゲーム>/Game.nxproject' `
  -EngineManifest '<Engine>/Engine.nxengine' -Configuration Debug
```

## コンパイル失敗箇所

EditorのOutput Logに `Player.cs(12,7): error CS1002: ...` のように、ソース・行・列・エラーコード・説明を出力する。通常Build、Play前Compile、Reload C#の失敗が対象。長いBuild進捗よりcompiler診断を優先し、表示量には上限を設ける。全文は従来のログファイルに残す。VS Codeの `Nexus: Build Editor` タスクでは `$msCompile` によってProblemsパネルにも位置を反映する。

## Monoのブレークポイント

1. 通常起動のEditorを閉じ、VS Codeの「タスクの実行」から **Nexus: Start Editor for C# Debug** を実行する。
2. C#の実行される行にブレークポイントを設定し、Editorの **Play** を押す。
3. Monoの初回起動が接続待ちになる。VS Codeの「実行とデバッグ」から **Nexus: Attach C# (Mono)** を選び、F5で接続する。
4. 対象行で停止する。F5で続行し、接続解除後もEditorは継続する。

接続先はloopbackの55555。並行して複数のゲームをデバッグするときは、設定生成時に `-DebugPort 55556` などを渡す。[Mono Debugの公式attach設定](https://marketplace.visualstudio.com/items?itemName=ms-vscode.mono-debug)と同じSoft Debugger経路を使う。`coreclr` デバッガーではMono上のScriptへ接続できない。

デバッグ起動の子Editorへだけ `NEXUS_MONO_DEBUG_PORT` と `NEXUS_MONO_DEBUG_WAIT=1` を渡す。通常起動ではデバッグsocketを開かない。Releaseホストではデバッグを有効にしない。ブレーク中はエンジンのメインThreadも止まるため、Editor操作の前に続行する。コード変更後のReloadではDLLとPDBが更新され、ブレークポイントは新しいDomainへ再設定される必要がある。

既存CoreCLR Projectは変換しない。C#参照・専用solution生成の対象だが、Mono用デバッグタスクは生成しない。

## 検証

- `CSharpWorkspace.Tests.ps1`: 日本語・空白を含むパスで、専用solution、既存設定保持、再生成の同一性、実Nexus.Managed参照、正常コンパイル、Portable PDB、文法エラーの行・列を確認。
- `NexusMonoGameplayTests`: 長いBuildログの後方にあるcompiler診断を保持し、既存Mono実行・Domain unload・Reload・複数Scriptの状態復元を確認。
- `MonoDebugger.Tests.ps1`: 実Mono Soft Debuggerから `Probe.cs` の `OnUpdate` にブレークポイントを設定して停止を確認。接続解除後のゲーム処理・Reload・正常終了も確認。
- DebugのエンジンEditorとManaged API / BootstrapをBuild。VS Code上の候補表示・赤い波線の手動UI確認、Releaseホスト、配布SDKの再発行は未実施。
- 新規Managed GameplayのRuntime / EditorをDebugでBuildし、通常のBuild経路からworkspaceが生成されることを確認。Windows PowerShell 5.1での設定生成と、MSBuild経由の日本語コンパイラー出力のUTF-8保持も確認。
