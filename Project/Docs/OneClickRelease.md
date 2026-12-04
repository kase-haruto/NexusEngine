# ワンボタンで新版を配布する

リポジトリ直下の `Publish-Release.cmd` をダブルクリックします。
バージョンと変更点を入力して **ビルド・検証して公開** を押します。
別ウィンドウに進捗と結果が表示されます。初期値は公開一覧とローカル一覧の最新版の次のpatchです。
公開一覧に接続できない場合はローカル一覧を使い、画面にその旨を表示します。
新機能追加はminor、互換性破壊はmajorへ手動で変更してください。

Release CLIのビルド → Installed SDK生成とホスト起動検証 → SDK整合性テスト →
テンプレートのビルド・起動テスト → ZIP生成・SHA-256照合 → 旧版を保持した統合カタログ更新 →
GitHub Releases公開 → 無料Cloudflareサイト更新 → 公開URLからの取得検証を順に実行します。
エンジンのみの更新用です。公開済みハッシュと一致する既存ランチャーを再利用します。
公開済みの旧SDKとLauncherは、公開カタログのURL・サイズ・SHA-256を引き継ぎます。新規SDKだけをアップロードし、公開URLから実ファイルを取得して検証します。
ランチャー自体の更新は従来の個別手順を使います。

初回にはVisual StudioのC++ v145、Windows SDK、Node.js、Mono同梱ファイル、
有効なGitHub / Cloudflare CLI認証が必要です。`Project/Website` で `npm.cmd ci` を実行しておきます。
Mono x64を別の場所に用意した場合は、ユーザー環境変数 `NEXUS_MONO_ROOT` にそのルートを設定します。
SDK生成時はプロセス、ユーザー、システムの設定を順に参照し、設定がなければソースSDK内の同梱Runtimeを探します。
公開先・方針は `release-policy.json` を参照します。R2や課金サービスは追加しません。

**ローカルのビルド・検証・ZIP生成まで** にチェックすると公開工程を実行しません。
このモードでもSDK・ZIP・リリースノートとローカル統合カタログを作ります。
GUI操作を伴うGPU検証や変更固有の動作確認は自動検査に含まれません。
変更点には事前に確認した結果と既知の問題を書いてください。

## コマンドから使う

```powershell
& .\Publish-Release.cmd `
  -Version 1.5.5 -ChangesFile Project/Docs/Release-1.5.5.md
```

`-CheckOnly` は設定・既存版・配布環境の事前確認のみ、`-PrepareOnly` はローカル生成までです。
ログと更新前のカタログは `Generated/ReleaseWork/<version>-<id>/` に残ります。
二重実行や既存版の置換は拒否し、検証失敗後は後続工程へ進みません。

中断時の自動再実行・ロールバックは行いません。ローカル生成後に公開で失敗した場合はログ、
`Generated/EngineReleases/releases.local.json`、GitHubの下書き・公開状態を確認し、
検証済みSDKを再生成せず `Project/Website/scripts/Publish-Website.cmd -PublishVersion <対象版>`
で公開部分を再実行します。元の出力や旧公開版を削除・上書きしないでください。
