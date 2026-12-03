# VS CodeでのC#補完・診断・ブレークポイント

## 編集の準備

1. 対応SDKでゲームのEditorをビルドする。補完は Debug、Develop、Release の各構成で利用できる。
2. ゲーム直下へ生成された `Nexus.CSharp.code-workspace` をVS Codeで開く。
3. **C#** 拡張 (`ms-dotnettools.csharp`) を有効にする。Mono のブレークポイントを使う場合は **Mono Debug** (`ms-vscode.mono-debug`) も使う。
4. 制限モードではプロジェクト解析に必要な機能が制限される。フォルダーの内容を確認し、信頼できる場合は Workspace Trust で信頼を設定してウィンドウを再読み込みする。

ワークスペースは全C#モジュールを `.vscode/NexusScripts.sln` にまとめ、エンジンAPIへの参照を言語サーバーへ渡す。これによりNexus.Managedの補完・引数情報・型検査と、構文エラーの赤い波線を利用できる。追加モジュール後は再Buildする。APIを追加した場合もエンジンとゲームを再Buildする。

生成される SDK 形式の Mono/net48 プロジェクトは、C# 拡張単体の Roslyn 言語サーバーを使う。Visual Studio 2026 の MSBuild 18.12 と従来の OmniSharp 1.39.14 の組み合わせでは、プロジェクト読み込み時に `TypeInitializationException` が発生した。実際のビルドには .NET Framework 4.8 の参照アセンブリも必要。`.cs` 単体を開いた場合はゲームのワークスペースを開き直す。DLL と同じ場所に生成される `Nexus.Managed.xml` はホバーでの API 説明に使われる。

生成するものは専用workspace、C#専用solution、`.vscode/Nexus.CSharp.code-snippets`、`Nexus.CSharp.props` とその `Directory.Build.props` へのImport。既存の `.vscode/settings.json` / `launch.json` / `tasks.json` は変更しない。専用生成ファイルは次のBuildで更新されるので、個人用設定は別workspaceへ保存する。

既存のビルド済みゲームにも手動で設定を生成できる。

```powershell
& '<修正版SDK>/Tools/Project/Configure-CSharpWorkspace.ps1' `
  -ProjectFile '<ゲーム>/Game.nxproject' `
  -EngineManifest '<Engine>/NexusEngine.nxengine' -Configuration Release
```

ゲームの初回ビルド前は同じコマンドに `-PrepareApi` を追加できる。選択した SDK の API だけを `Intermediate/IDE` に生成する。ゲームをビルドした後は、実行に使う DLL を参照するようワークスペースが更新される。

## C# スニペット

C# ファイルで次の入力候補を選ぶと宣言を挿入できる。挿入後は Tab で入力欄を移動する。公開プロパティは `using Nexus.Managed;` を使う。

| 入力 | 挿入する宣言 |
|---|---|
| `nxprop` | 自動実装プロパティ |
| `nxpropi` | 初期値付きの自動実装プロパティ |
| `nxexpose` | プロパティ名を保存IDと表示名に使う公開プロパティ |
| `nxexposeid` | 指定した保存IDを表示名にも使う公開プロパティ |
| `nxexposelabel` | 保存IDと表示名を個別に指定する公開プロパティ |
| `nxserialize` | 初期値付きの保存対象 private フィールド |
| `nxrange` | Details でスライダーとして編集する公開プロパティ |
| `nxupdate` | `ScriptBehaviour.OnUpdate` のオーバーライド |

## コンパイル失敗箇所

EditorのOutput Logに `Player.cs(12,7): error CS1002: ...` のように、ソース・行・列・エラーコード・説明を出力する。通常Build、Play前Compile、Reload C#の失敗が対象。長いBuild進捗よりcompiler診断を優先し、表示量には上限を設ける。全文は従来のログファイルに残す。VS Codeの `Nexus: Build Editor` タスクでは `$msCompile` によってProblemsパネルにも位置を反映する。

## Monoのブレークポイント

1. 通常起動のEditorを閉じ、VS Codeの「タスクの実行」から **Nexus: Start Editor for C# Debug** を実行する。
2. C#の実行される行にブレークポイントを設定し、Editorの **Play** を押す。
3. Monoの初回起動が接続待ちになる。VS Codeの「実行とデバッグ」から **Nexus: Attach C# (Mono)** を選び、F5で接続する。
4. 対象行で停止する。F5で続行し、接続解除後もEditorは継続する。

接続先はloopbackの55555。並行して複数のゲームをデバッグするときは、設定生成時に `-DebugPort 55556` などを渡す。[Mono Debugの公式attach設定](https://marketplace.visualstudio.com/items?itemName=ms-vscode.mono-debug)と同じSoft Debugger経路を使う。`coreclr` デバッガーではMono上のScriptへ接続できない。

Editor を操作しながら別プロセスのゲームを止めたい場合は、対応する SDK で Runtime をビルドし、**Nexus: Start Runtime for C# Debug** を使う。ゲーム側は最初の Managed 実行前から接続を待つ。この Runtime の停止は Runtime ウィンドウから行う。

## CoreCLR のブレークポイント

ホストでゲームを開始し、**Nexus: Attach C# (CoreCLR)** で Managed コードを実行中のプロセスを選ぶ。Editor 内 Play ならゲームの Editor プロセス、別プロセス実行なら Runtime を選ぶ。アタッチ前に実行済みの初期化コールバックを止めるには再実行が必要。Reload 後は IDE の Modules とブレークポイント表示で、現行の DLL と Portable PDB の読み込みを確認する。

デバッグ起動の子プロセスに `NEXUS_MONO_DEBUG_PORT` と `NEXUS_MONO_DEBUG_WAIT=1` を渡す。Release でもこの明示起動時だけループバックで接続を受け付ける。Release の最適化は維持されるため、一部のローカル変数や行での停止が制限されることがある。Editor 内 Play のブレーク中は Editor のメインスレッドも止まる。Reload で DLL と PDB が更新されたら、ブレークポイントは新しい Domain で再解決する。

既存CoreCLR Projectは変換しない。C#参照・専用solution生成の対象だが、Mono用デバッグタスクは生成しない。

## 検証

- `CSharpWorkspace.Tests.ps1`: 日本語・空白を含むパスで、専用solution、既存設定保持、再生成の同一性、実Nexus.Managed参照、正常コンパイル、Portable PDB、文法エラーの行・列を確認。
- `NexusMonoGameplayTests`: 長いBuildログの後方にあるcompiler診断を保持し、既存Mono実行・Domain unload・Reload・複数Scriptの状態復元を確認。
- `MonoDebugger.Tests.ps1`: 実 Mono Soft Debugger で `OnCreate` と `OnUpdate` に停止し、引数取得、コールスタック、Step Over、切断後の再開と Domain Reload を確認。
- 同じ VS Code 拡張の Roslyn 言語サーバーを使い、通常の .NET プロジェクトと NexusEngine の net48 プロジェクトを比較した。型とメンバーの候補、NexusEngine での引数情報、XML ホバー、ゲーム側のシンボル定義、構文・型・不明メンバー診断と修正後の更新をプロトコル応答で確認した。VS Code ウィンドウ上での候補ポップアップや赤い波線は未確認。
- 新規の検証用 Installed SDK から Release の Managed Runtime をビルドした。ワークスペースと XML 説明の生成、通常起動、明示アタッチでの実停止と再開を確認した。
- CoreCLR はエンジンの起動・実行・Reload 回帰を確認した。CoreCLR の IDE アタッチ、Reload 後のブレークポイント再解決、複数 IDE の操作確認は未実施。
- 新規Managed GameplayのRuntime / EditorをDebugでBuildし、通常のBuild経路からworkspaceが生成されることを確認。Windows PowerShell 5.1での設定生成と、MSBuild経由の日本語コンパイラー出力のUTF-8保持も確認。
