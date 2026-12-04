# NexusEngine 1.7.2 検証記録

2026-11-27 / Windows x64 / Release / MT / MSVC v145。

## 入力と既存版の保持

公開1.7.1のビルド基点 `eaaba9d` から独立した作業領域へ、今回のEditor変更を3-wayで統合しました。1.7.1の物理・Source・入力・C#・サムネイル機能を保持します。元の作業ツリー、起動中の開発用Editor、既存ProjectのEngine関連付けは変更しません。

## 変更固有の確認

統合前の開発ビルドで、Inspectorの型検証・値snapshot・複数対象貼付け・Undo/Redo、Assetコピーの新UUIDとUndo/Redo、Widgetの入力開始／確定と横幅別表示、選択・矩形選択・RMBクリック／ドラッグ判別・Overlay入力遮断を確認しました。Outliner複数行のID scope回帰にも成功しました。

実際の開発用EditorをGPUで起動し、OutlinerのID不整合修正後にNexusEngineウィンドウの表示・応答とエラーログがないことを確認しました。

## 配布検証

Release SDKの発行、統合後の変更固有テスト、Installed SDKのinventory、テンプレートのBuild／起動、公開URLからの新版ZIP取得とSHA-256は配布工程で確認し、この記録へ追記します。実行前の項目を成功とは扱いません。

全GPU・全DPI・長時間の手動操作は未検証です。旧版のURL・SHA-256・サイズは公開カタログと照合し、新版のみを新規アップロード・実ダウンロード検証する方針です。
