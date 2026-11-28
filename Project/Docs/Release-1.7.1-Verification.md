# NexusEngine 1.7.1 検証記録

2026-11-27 / Windows x64 / Release / MT / MSVC v145。

## ビルド入力

ユーザーの `feature/animation` 作業内容を独立した `feature/release171` へ複製し、公開済み1.7.0を含む `origin/feature/physics`（`b3af9e6`）を統合。入力・C#・ログの変更を保持した統合コミットは `43bc1a9`。元の作業ツリーと既存プロジェクトの関連付けは変更していません。公開タグは成果物バッチを識別します。GitHubの自動Source code ZIPはこのSDKのビルド入力を表すものではありません。

## 実施済み

- `Publish-Engine.ps1`: Runtime / EditorSupport、Installed汎用Runtime / Editorをビルドし、両ホストのCPU起動検査が成功。
- マージ後の `NexusEditorTests`: Output LogのCtrl+F検索、大小文字、複数行、全件・結果・選択のクリップボード、選択保持・消去を含め成功。Source Browser・Component・Undo/Redoなども成功。
- `InstalledEngine.Tests.ps1`: 配布SDKのEngine実装非混入、所有ファイル検査、改変・不足・追加ファイルの拒否、既存配置の上書き拒否に成功。
- `ProjectWorkflow.Tests.ps1`: Blank / Basic Level、日本語・空白パス、ゲーム型Reflection、Runtime / Editor、繰り返しビルド、Engine関連付け・stamp検査に成功。
- Installed Release SDKからManaged GameplayのRuntime / Editorをビルド。Editorをhiddenで3フレーム起動し正常終了。
- Mono Soft Debuggerから配布Releaseゲームの `Game.PlayerController.OnUpdate`（PlayerController.cs:18）に実ブレークポイントを設定して停止。detach後の続行・正常終了に成功。デバッグ用C#ビルドは最適化無効、Portable PDBを使用。
- Installed Release SDKからHybrid GameplayのNative / C#モジュールとRuntimeをビルドし、CPU起動検査に成功。
- `CSharpWorkspace.Tests.ps1`: 既存VS Code設定保持、日本語・空白パス、API参照解決、Portable PDB、構文エラーの行・列の診断に成功。
- Websiteの6件のテストに成功。旧1.5.5のIDE配布タグも公開済みアセットとして認識する回帰ケースを追加。
- Launcher 1.3.3をself-containedでビルド。同梱ProjectToolと共有Inputアセットを更新。
- Launcher Distribution回帰テスト成功。子Windows PowerShell 5.1用にPSModulePathをWindows標準のモジュールディレクトリへ設定して実施。

## 制約

VS Code上の候補表示・赤い波線そのものの手動UI確認は未実施です。言語サーバー用参照とコンパイラー診断を検証しました。Inputの全パッド実機・長時間動作は未検証です。旧Input Mapの互換読込・自動移行はありません。

## 公開

公開処理の完了後に、この節へ配布物のハッシュと公開URLからの検証結果を記録します。
