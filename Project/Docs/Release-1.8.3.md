# NexusEngine 1.8.3

## Fixed

- Content Browser のソース作成を復元しました。種類を選択した後に一覧内で名前を入力し、Enter で生成、Esc で取り消せます。
- Content Browser と Details から C# を開くと、VS Code にゲームのワークスペースとスクリプトを渡します。Tools の「Open game in IDE」からも現在のゲームを開けます。
- Mono の C# プロジェクトで Roslyn 設定と Editor／Runtime のデバッグ起動を復元しました。初回ビルド前の `SDK/Managed` 参照は引き続き利用できます。
- Source 一覧にビルドボタンを復元しました。詳細な診断は Output Log とビルドログに記録されます。

C#／C++ の生成回帰、IDE に渡す引数、Windows PowerShell 5.1 での C# 参照解決、修復版 Editor と Runtime の起動を確認しました。IDE の補完候補の目視確認と、エディター上の作成操作全体は手動確認項目です。
