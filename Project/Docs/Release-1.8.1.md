# NexusEngine 1.8.1

Windows x64 / Release / MSVC v145。

- C# の VS Code ワークスペースを Release ビルドでも生成し、SDK 形式の Mono プロジェクトで Roslyn の型候補と診断を有効にしました。
- コンテンツブラウザーと Details から C# を開く際に、生成済みワークスペースがあれば VS Code に渡します。エンジン API の XML 説明も DLL と一緒に生成します。
- 初回のゲームビルド前に、`-PrepareApi` で補完用の参照を準備できます。
- Mono のデバッグ用タスクから Editor または別プロセスの Runtime を起動できます。明示的にデバッグ起動した場合のみ、ループバックで接続を受け付けます。

既存プロジェクトで使う場合は 1.8.1 SDK に切り替え、プロジェクトを再ビルドしてください。VS Code の信頼設定は各ユーザーが管理します。[C# の設定と確認範囲](CSharpVSCode.md)
