# VS CodeでのC#補完・診断・ブレークポイント

## 編集の準備

1. v1.8.2 のエンジンを選んで C# プロジェクトを作成する。
2. ゲーム直下の `Nexus.CSharp.code-workspace` を VS Code で開く。
3. Microsoft の **C#** 拡張 (`ms-dotnettools.csharp`) をインストールし、プロジェクトの読み込みと復元の完了を待つ。Mono でデバッグする場合は **Mono Debug** (`ms-vscode.mono-debug`) も使用する。

ワークスペースは全C#モジュールを `.vscode/NexusScripts.sln` にまとめる。補完・引数情報・型検査には、エンジンがゲームの `SDK/Managed` に配置する DLL と XML を使う。新規作成時に配置され、初回ビルド前と `Build` 削除後にも利用できる。

SDK 形式の Mono/net48 プロジェクトは 1.8.1 と同じく C# 拡張の Roslyn 言語サーバーを使う。ビルドには .NET Framework 4.8 の参照アセンブリが必要。Content Browser、Details、Tools の「Open game in IDE」からゲームのワークスペースを開ける。

VS Code の Output で **C#** を選び、プロジェクトの読み込み状態を確認する。`activated in limited mode due to workspace trust not being granted` が出ている間は、プロジェクト解析が制限される。自分のゲームで内容を確認できる場合は、VS Code の **Workspaces: Manage Workspace Trust** から現在のワークスペースを信頼して再読み込みする。エンジンが以前に生成した OmniSharp 用フォルダー設定は再生成時に移行する。

C# スニペットは .vscode/Nexus.CSharp.code-snippets に生成される。

ゲームルートを直接開く場合は、生成時に用意される `.vscode/settings.json` が C# 専用 Solution を指定する。既存の設定がある場合は `Nexus.CSharp.code-workspace` を開く。Mono の `net48` は Microsoft C# 拡張で読み込む。CoreCLR は `net10.0` を使用する。[C# Dev Kit FAQ](https://code.visualstudio.com/docs/csharp/cs-dev-kit-faq)

既存ゲームはランチャーで v1.8.2 への移行を適用すると、開発用 DLL とプロジェクト参照が同期される。DLL の欠落を修復する場合は、ゲームが参照する v1.8.2 のマニフェストを指定して同じ処理を実行できる。

```powershell
& '<修正版SDK>/Tools/Project/Configure-CSharpWorkspace.ps1' `
  -ProjectFile '<ゲーム>/Game.nxproject' `
  -EngineManifest '<Engine>/NexusEngine.nxengine'
```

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

別プロセスのゲームを停止して調べるには、Runtime をビルドしてから **Nexus: Start Runtime for C# Debug** を使う。Mono は Debug、Develop、Release で明示的なデバッグ起動が使える。CoreCLR プロジェクトは **Nexus: Attach C# (CoreCLR)** からゲームのプロセスを選ぶ。

デバッグ起動タスクは対象ホストのビルドに成功してから起動する。明示的に起動した子プロセスへだけ `NEXUS_MONO_DEBUG_PORT` と `NEXUS_MONO_DEBUG_WAIT=1` を渡す。通常起動ではデバッグソケットを開かない。Editor 内 Play を止めると Editor のメインスレッドも止まる。Editor を操作しながら調べるときは別プロセスの Runtime を選ぶ。コード変更後の Reload では DLL と PDB が更新され、デバッガは新しい Domain でブレークポイントを解決する。

既存CoreCLR Projectは変換しない。C#参照・専用solution生成の対象だが、Mono用デバッグタスクは生成しない。

## 検証

- `CSharpWorkspace.Tests.ps1`: 日本語・空白を含むパスで、専用solution、既存設定保持、再生成の同一性、実Nexus.Managed参照、正常コンパイル、Portable PDB、文法エラーの行・列を確認。
- `NexusMonoGameplayTests`: 長いBuildログの後方にあるcompiler診断を保持し、既存Mono実行・Domain unload・Reload・複数Scriptの状態復元を確認。
- `MonoDebugger.Tests.ps1`: 実Mono Soft Debuggerから `Probe.cs` の `OnUpdate` にブレークポイントを設定して停止を確認。接続解除後のゲーム処理・Reload・正常終了も確認。
- DebugのエンジンEditorとManaged API / BootstrapをBuild。VS Code上の候補表示・赤い波線の手動UI確認、Releaseホスト、配布SDKの再発行は未実施。
- 新規Managed GameplayのRuntime / EditorをDebugでBuildし、通常のBuild経路からworkspaceが生成されることを確認。Windows PowerShell 5.1での設定生成と、MSBuild経由の日本語コンパイラー出力のUTF-8保持も確認。
