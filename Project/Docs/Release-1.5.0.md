# NexusEngine 1.5.0

2026-11-19 / Windows x64 / Release / MT / v145。

## 追加・改善

- Content Browserを拡張。Content／Source／Levels／ConfigとEngine／Pluginの参照root、Breadcrumb、Grid／List／Details、並べ替え、複数選択とType Filterを使用できます。Toolsから最大4ウィンドウを開き、それぞれ別の場所を表示できます。
- Local／Sharedコレクション、最近開いた項目・最近変更された項目、Saved Searchを追加。名前・型・拡張子・pathに加え、サイズ・更新日・三角形数で検索できます。再帰検索は非同期indexを使います。
- ファイルのImport／Reimportに、依存ファイルの調査、追加・置換の事前確認、取消、GUIDの維持、Undo／Redoを追加。Import元は利用者別設定に保持します。
- Asset InspectorでGUID・型・サイズ、Texture／Model／Sourceの情報を確認できます。依存関係と参照元を非同期で調べ、ファイルやフォルダーの改名・移動では既知の参照を合わせて更新します。
- 複製、新規GUIDの発行、削除先の.nexus-trashへの退避、複数項目のDrag & Dropを追加。ファイル操作は確認と共通Undo／Redoを使い、dirty文書や一般的な外部変更との競合を検査します。
- Source作成でNamespace、基底クラス、Module内の保存フォルダー、Behaviour／Class／Header／Sourceを指定できます。C#／C++の複製、同一Module内のSource移動・改名と対応include／登録情報の更新に対応します。
- Windowsの変更通知をまとめて閲覧cacheへ反映し、安定したframeの繰り返しfolder走査を抑制。通知過多や遅いrootでは手動Refreshへ切り替えます。サムネイルは必要なものを非同期で準備します。
- Content Browser用の操作・型・状態アイコン56種を透過PNGへ整備。既存のTheme／DPI／GPU資源の寿命に従います。
- C#スクリプト入門・APIガイドをSDKへ追加。必要なusing、Lifecycle、移動・入力・物理・音などの書き方、BuildからEntityへのアタッチまでをまとめています。配布サイトの学習ページからも利用できます。

操作と制約の詳細は[Content Browser](ContentBrowser.md)、[アイコン一覧](ContentBrowserIconList.md)、[C#スクリプト入門](CSharpScriptingGuide.md)を参照してください。

## 互換性・移行

既存ProjectのEngine関連付けは自動変更しません。1.5.0へ明示的に移行した後、Project host／Native Game Module／GameScriptsを通常Buildしてください。Editor側公開ヘッダーと実装が更新されています。旧SDKと旧配布物は保持します。

Project schemaVersion 1、Level読込v1～15を維持します。新規保存のLevel形式は1.4.2と同じv15です。古いEngineへ戻す場合のために、移行前のProjectとLevelを保持してください。

SharedコレクションはProjectのConfig/ContentCollections.json、Local設定・Import元は利用者別設定へ保存します。移動・削除の所有archiveはProject内に残ります。Undo用archiveを使う操作の後は、不要と判断する前に参照関係と復元の必要性を確認してください。

Launcher 1.3.2の本番setupを再利用します。新しいインストーラーは発行しません。Windows x64、DirectX 12対応GPU、Visual Studio C++ v145、Windows SDK、.NET SDKと.NET Framework 4.8参照Assemblyが必要です。Mono RuntimeはSDKへ同梱します。

## 制約・未検証範囲

- Engine／Plugin／Config rootは閲覧専用です。Engine／PluginのModelをViewportへ配置する場合は、先にProjectへImportしてください。
- 再帰indexは最大100,000項目。Importは初期256ファイル・依存込み1,024ファイル・読込とbackup合計128MiB、移動は4,096ファイル・書換128MiBが上限です。
- 静的な参照調査は既知形式・既知IDが対象です。実行時生成path、任意C++の意味を保つ汎用refactor、別ModuleへのABI移行まで自動化しません。Class作成だけではComponentへ登録されません。
- ファイル操作はfilesystem全体のACID transactionではありません。I/O障害時の復元に失敗した場合は、エラーと所有archiveを確認してください。archiveの自動物理削除は行いません。
- OS通知が使えないroot、過剰な通知、遅いrootは手動Refreshを利用します。すべてのネットワーク共有、GPU、DPI、外部コードエディタ、利用者Projectを網羅する検証ではありません。
- Live++ SDKを使った実接続、クリーンな別PCでの実行、長時間操作は今回の検証対象外です。

実施したビルド・動作・配布検証とSDK識別は[1.5.0検証記録](Release-1.5.0-Verification.md)を参照してください。
