# NexusEngine 1.5.0 検証記録

2026-11-19 / Windows x64 / Release / MT / v145。

## ソースと旧版の保持

HEAD a2b82b8の作業treeを使用します。前回公開1.4.2の保存済みsource-inputs-r2.json、SDK inventory、公開カタログと現在のfirst-party入力を照合します。今回のC#入門ガイドとWebsite更新も含みます。既存の未commit変更を保持し、ソースのreset／一括commit／pushは行いません。配布タグを各SDKの正確なsource commitとは説明しません。

証跡はGenerated/Release150Checksへ保存します。SDK内の文書は発行時点のsnapshotです。公開後の検証結果は作業treeと配布サイトへ追記します。

## 実施済み

- Debug NexusEditorTestsのビルド・全体実行成功。Content Browserの実UI、Collection競合、OS変更通知、idle時の走査抑止、metadata、Import／Reimport、依存を伴う移動、Undo／Redo、payload検証を含みます。Input Map、Component Browser、Sourceアタッチ、既存編集・物理・音の回帰も成功しました。
- ContentSourceExtended.Tests.ps1成功。既存のHybrid生成回帰に加え、Namespace、Module内の階層、Class／Header／Source生成、C++／C#複製、Module外path拒否を確認しました。
- C#入門ガイドのWebsiteビルドと6件のテスト、17件の目次リンク照合、本番ページの表示を確認しました。ゲームコード例自体の全実行を検証した記録ではありません。

## SDK・配布検証

初回candidateでは、Source生成の新しい依存ファイルSource-Identifiers.ps1のSDK同梱漏れを検出しました。初回candidateは公開せず、Publish-Engine.ps1へ明示copyを追加し、別のEngine-r2を発行します。初回candidateのInstalled Editor／RuntimeはGPU初期化・3frame・正常終了を通過し、inventory 2,063件、旧版共存・破損拒否検査も成功しています。C#入門の完全例を抽出したManaged Gameもコンパイル・起動・3frame実行に成功しました。修正版の結果は以下へ追記します。

以下では配布前検証と公開後検証を区別します。配布対象は修正版Engine-r2です。SDK内文書は発行時点のsnapshotのため、その後の結果は本ページの追記を参照してください。

## 配布前の修正版検証

- Engine-r2を配布対象として採用。Release NexusRuntime／NexusEditorSupportとInstalled Runtime／Editorのビルド・CPU起動チェックが成功しました。
- SDK inventory全2,064ファイルのSHA-256と、余分なファイルがないことを照合しました。first-party入力1,166件はビルド・検証の前後で一致しています。公開用文書の結果追記はこの照合後です。
- SDK内PowerShellの既知の隣接スクリプト参照19件を照合。SDKだけからC++／C#のNamespace付きBehaviour作成・複製・通常Class生成を行い、そのソースを含むゲームのコンパイルが成功しました。
- 本番Launcher 1.3.2同梱のProjectToolを使用し、日本語・空白を含むpathのC++／C#／Hybrid projectを生成。修正版SDKで全3 projectのEditor／RuntimeをReleaseビルドし、全6 hostのCPU起動チェックが成功しました。
- SDKのC#入門からPlayerMoverの完全例を抽出してManaged Gameへ追加・アタッチし、Mono上で初期化・入力API・Transform書戻しを含む3 GPU frameと正常終了が成功しました。実キー操作による移動の目視確認や、本書の全断片例の実行を網羅したものではありません。
- Installed汎用Editor／RuntimeのAnimationCurveDemoでGPU初期化・3frame・正常終了を確認しました。
- Installed SDKの専用コピーで改ざん・欠落・未登録ファイル・上書き拒否、旧1.4.2との共存と移行互換性検査が成功しました。Engine実装cppの混入拒否を維持しています。
- ZIPのSHA-256・サイズ、全エントリのCRC、ZIP内manifestの版とBuild ID、Source生成補助スクリプトの収録を照合しました。初回candidateと旧公開版は置換していません。

Build ID: `537e3d0f-2ab2-4de8-924a-c97b63ee6820`。
Manifest SHA-256: `b4a1b8cd6972e025fa1db020b5a5ee4f90a81021445af4dae571988a92710a48`。
ZIP: `197091764` bytes / SHA-256 `cf17fbfc9b47a22bade34fd3ab2294747224d75307ea44cc2d0017e75ec4c1b9`。

Launcher setup 1.3.2を再利用します。177588390 bytes / SHA-256 `0e13aa2cc5c5b8b29965d77db95361984baec588250551758710ec2711fe5a77`。公開後のcatalog取得・SDK download結果は以下へ追記します。

証跡: Generated/Release150Checks内のpublish-engine-r2.log、editor-tests.log、source-generation-tests.log、installed-templates-r2.log、installed-tests-r2.log、installed-gpu-r2.log、sdk-identity.json、package-identity.json。

## 公開完了（2026-11-19 JST）

[配布サイト](https://nexus-engine.nexus-engine-website.workers.dev/)と[GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-dc06bdb7d1ef)へSDK 1.5.0を公開しました。配布サイトとランチャーのcatalogで1.5.0が最新版として表示されます。

公開URLからSDK全10版とLauncher setup 1.3.2の計11ファイルを取得し、すべてサイズ・SHA-256が一致しました。旧9版のサイズとhashは公開前と同一で、旧Releaseも保持しています。二つのSDK catalog、新旧一覧、配布リンクの一致を確認しました。

本番Launcher 1.3.2の実assemblyを使用し、公開catalog10版の読込と、GitHub HTTPS転送を含むSDK 1.5.0の取得を実行しました。197091764 bytesとSHA-256一致を確認。setupは再発行・差し替えせず再利用しました。ユーザー環境へのインストールや既存Projectの関連付け変更は行っていません。

トップページ、1.5.0変更点・検証記録、C#入門、Content Browserガイドが生成内容と一致することを実公開URLで確認しました。無料のCloudflare Workers Static AssetsとGitHub Releasesを継続し、R2・有料プラン・従量課金は追加していません。

公開証跡: Generated/Release150Checks/publish-website.log、launcher-public.log、public-releases.json、public-data-catalog.json、public-site.json。公開後の記録追記は静的サイトへ反映し、配布ZIPの内容は保持します。
