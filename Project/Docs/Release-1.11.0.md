# NexusEngine 1.11.0

Windows x64、Release、MSVC v145。

- 専用 Material Editor に GPU プレビュー、保存前の Undo／Redo、Apply／Auto Apply、保存済みとの比較を追加しました。
- Material Instance の継承、PBR Texture Set、チャンネル割り当て、World／Object Aligned 投影、Unlit、透過、Alpha Clip に対応しました。
- 値グラフで Parameter、関数呼び出し、属性ブレンド、Graph Copy、非同期 DXC コンパイルと配布時の Cooking を利用できます。
- C++／C# の動的マテリアルと発光アニメーションに対応しました。Play で変更した値は、既存のスロット 0 上書きがある場合に選んで取り込めます。
- 同梱の System.Text.Json を 10.0.16 に更新しました。
- Outliner の行を右クリックしたときのコンテキストメニュー処理を修正しました。

既存プロジェクトを更新する場合は、Launcher で 1.11.0 を選び、エディタとゲームを再ビルドしてください。新しい材質参照や保存形式を使うレベルは旧 SDK で編集する前にバックアップを取ってください。

Cook 済み Graph の描画 PSO への接続、Custom HLSL、公開パラメータの拡張、入出力付き Material Function、専用 Function／Attributes ノード編集、任意スロットへの Play 値の取り込みは未対応です。
