# NexusEngine 1.7.2

2026-11-27 / Windows x64 / Release / MT / MSVC v145。

## エディタの改善

- Google Material Symbolsのアイコンを19枚追加。主要メニュー、Component、空・霧・アニメーションなどの表示を充実しました。
- Outlinerを名前／種類の2列に変更し、Componentアイコンと型一覧を表示。右クリックから名前変更、Component追加、親子関係、階層展開、情報コピーなどを操作できます。
- Detailsにカテゴリ横断検索、プロパティ／Component値のコピー・貼り付けを追加。複数選択とUndo/Redoに対応します。
- Detailsの数値・軸ラベル・スイッチ・色・オブジェクト参照・Assetカードを整理。ベクトルは狭い幅でも横並びを優先します。
- Content BrowserにAssetファイルのコピー／切り取り／貼り付け、F2で名前変更、Enterで開く、種類フィルター、保存フォルダー表示、参照コピー、選択件数表示を追加しました。
- Viewportにアイコン付き右クリックメニュー、Shift追加選択、Ctrl選択反転、矩形選択、ダブルクリックでのFocus、中ボタンでの平行移動、RMB＋wheelの移動速度調整を追加しました。Fは選択集合全体へFocusします。
- 右クリックとカメラドラッグを分離し、ギズモ・Tool Shelf・Popupとの入力競合を防ぎます。
- Outlinerで複数行を描画した際のImGui ID二重解放による起動時終了を修正しました。
- ワンボタン配布で旧SDKとLauncherの公開URLを再利用し、新版SDKだけをアップロード・ダウンロード検証するようにしました。

## 互換性・更新

公開済み1.7.1の入力、C#開発支援、物理、Sourceワークフローなどを維持した更新です。旧Input Mapの廃止・Enhanced Inputへの移行条件は1.7.1と同じです。

1.7.2 SDKへ切り替えたゲームEditor／Runtime／Moduleは再ビルドしてください。既存ProjectのEngine関連付けは自動変更しません。Launcher 1.3.3を再利用し、旧SDK・旧Setupの配布を保持します。

開発環境はVisual Studio C++ v145、Windows SDK、.NET SDKです。Mono RuntimeはSDKに同梱します。

## 制約

Asset貼り付けは同じ書込可能root内の対応ファイルが対象です。Sourceとfolderの複製は既存の専用操作を使います。矩形選択は投影境界と表示アイコンを使用し、遮蔽物による厳密な可視判定ではありません。Component参照のObjectドロップはTransformを初期候補にします。

全GPU・全DPI・長時間運用を網羅する検証ではありません。検証結果は[1.7.2検証記録](Release-1.7.2-Verification.md)を参照してください。
