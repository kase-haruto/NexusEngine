# NexusEngine 1.8.0 配布検証

2026-11-29 / Windows x64 / Release / MT / MSVC v145。

ビルド入力は `d74ee0f` と `985188a` の統合。コンテンツブラウザーのカードと一覧内の名前入力を維持し、アセットのクリップボード、選択情報、生成した C# Behaviour のアタッチ、プロジェクト操作のエラー表示、公開カタログの既存資産再利用を統合した。

## 配布前の検証

- 初回検証で Details のコンポーネント追加が二重に表示される問題を修正した。旧 ProjectTool が新しいテンプレートの `@ASSETS@` を展開できなかったため、統合後の Release ProjectTool をビルドし、新規 Hybrid プロジェクトで Enhanced Input を読み込めることを確認した。
- Debug x64 の NexusEditorTests は、両言語の作成ダイアログ、名前入力、重複拒否、アタッチ、Details の複数選択と Undo／Redo を含む一式を実行した。HybridGeneration のソース生成回帰と Web の配布テスト 6 件も通過した。
- Installed SDK の ProjectTool 登録で inventory を照合した。C# のクラス、C++ のネストしたクラスと単体ヘッダー・実装、両言語の Behaviour を生成し、プロジェクトファイルを編集せず Release ビルドした。
- Editor と Runtime で各 3 GPU フレームを描画して正常終了した。保存形式のテストシーンを Runtime で読み込み、両言語とも攻撃力 10 から 7、攻撃力 15 から 12 を返した。Details で値を変更して保存する手動操作の全手順は再実行していない。

## 配布物

- SDK Build ID `22c2c6a2-caff-4fdd-b2b2-1ab024d7da92`。ZIP 内の 2,107 ファイルすべてを manifest の SHA-256 と照合した。
- `nexus-1.8.0-Release.zip` は 199,414,279 バイト。SHA-256 は `1b63280fa8813cdf067ca67e9ea484ab6180682cffc193275287ca59b0770b1e`。
- 2026-11-29 時点の公開カタログと照合し、旧 SDK 20 版と Launcher 9 版を保持する。Launcher 1.4.0 は公開済みセットアップを再利用する。
