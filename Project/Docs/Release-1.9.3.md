# NexusEngine 1.9.3

Windows x64 / Release / MSVC v145。

- AnimationStudio の Controller で、接続済みの出力ピンから既存の遷移を残したまま別のステートへ分岐できます。
- Clip の選択欄に、クリップ名やフォルダー名で候補を絞り込む検索を追加しました。
- Details の Primitive Rendering で、骨格の異なるモデルに切り替えられます。互換性のないアニメーションはスキップし、新しいモデルを表示します。
- Prefab の上書き、ネスト、バリアントと、フォルダーからの配置に対応しました。
- エディター内に Git の管理機能を追加しました。

既存プロジェクトで使用するには、Launcher でエンジンを 1.9.3 に切り替えてプロジェクトを再ビルドしてください。開発には Visual Studio C++ v145、Windows SDK、.NET SDK が必要です。Mono x64 は SDK に同梱します。

NexusAction の検証用コピーでモデルの切り替えと描画を確認しました。Controller の分岐操作と Clip 検索は Debug x64 のビルドで確認しました。
