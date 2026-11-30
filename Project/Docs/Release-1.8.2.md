# NexusEngine 1.8.2

## Fixed

- C#のIntelliSenseが利用できない問題を修正。
- Managed SDKの参照不足を修正。
- 初回ビルド前のC#開発環境を改善。
- ビルド構成によるSDK参照依存を解消。
- 外部IDEとのプロジェクト連携を改善。
- プロジェクトのビルドエラーがコンテンツブラウザーに重ねて表示される問題を修正。診断は Output Log とビルドログに記録されます。

Mono プロジェクトは `net48`、CoreCLR プロジェクトは `net10.0` を継続します。
開発用 DLL と XML ドキュメントはゲームの `SDK/Managed` に配置されます。
エンジンの更新と既存プロジェクトの修復方法は [VS Codeガイド](CSharpVSCode.md) を参照してください。
