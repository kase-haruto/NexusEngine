# NexusEngine Launcher 1.5.0 配信検証

- 配信日: 2026-12-12
- 構成: Windows x64、Release、.NET 10 自己完結型セットアップ。既存の Launcher 1.4.3 の Project Tool を再利用。
- ビルド元: `0e2b875` を基点に、作業ツリーのアカウント・開発者配布機能と Launcher 1.5.0 の設定を含めた。GitHub の配布タグは基点のコミットを指す。
- セットアップ: `Generated/LauncherDistribution/Launcher-1.5.0/Setup/launcherSetup.exe`
- サイズ: 215286860 bytes
- SHA-256: `3c086dedc5cf7cd4f5e8260d9ad8d504e571d166c7fad0cc71d89da979dfa071`
- [GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-db59e0c36728)
- [公式サイト](https://nexus-engine.nexus-engine-website.workers.dev/)

## 検証結果

- ランチャー配布テスト81件、サイトテスト9件が通過。
- 配布ビルドで未ログイン、一般ユーザー、開発者の表示を確認。開発者の状態でのみ SDK 配布ボタンが表示される。
- 公開カタログで新旧ランチャー13件、エンジンSDK 37件を確認。旧ランチャーと既存SDKの版、URL、サイズ、SHA-256、変更点が配信前の公開カタログと一致した。GitHubのリポジトリ全体のLatest設定も配信前と同じ。
- GitHub Releases の実ファイルをダウンロードし、セットアップのサイズと SHA-256 が一致した。
- インストール済み Launcher 1.4.3 の更新クライアントで 1.5.0 を検出し、セットアップを取得・検証できた。
- 認証のロール判定とブラウザーからの認証結果の引き渡しは自動テストで確認。実メールの PIN 入力を含む本番ログインは今回の配信検証の対象外。

Cloudflare のデプロイ ID は `31a16177-8b24-4b03-a3c1-43c570f6f436`。
配信ログと比較に使ったカタログは `Generated/ReleaseWork/Launcher-1.5.0/` に保存した。
