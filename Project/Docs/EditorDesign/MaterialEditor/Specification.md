# NexusEngine Material Editor — UI/UX 実装仕様

## 目的と優先順位
添付 index.html はデザインの参照用であり、Web UI を組み込む指示ではない。既存 C++/ImGui エディタに再現する。今回のレイアウトは B（3ペイン）を標準、C（右 Details を閉じたグラフ重視）を切替可能とする。A は旧構成との比較用であり実装必須ではない。

## レイアウト
- 上部：アセット名と未保存マーク、共通ツールバー。Save / Compile はアイコンとラベル、Undo / Redo はアイコン。Apply / Reload 等は意味を調査し必要な導線を残す。
- 左 23%：既存 Preview と Material Settings。中央 54%：Graph。右 23%：Details と Parameters / Functions。
- C モードの参照比率は左27% / Graph73%。Details 非表示時も Parameters / Functions にアクセスできること。
- 境界をドラッグしてリサイズ。左右パネルの表示切替、Graph 最大化と復元、レイアウト保存・初期化。狭いウィンドウでは折りたたみ・オーバーフロー対策を行い、重なりや切れを防ぐ。
- 下部：状態・コンパイル結果。エラー詳細は必要時に表示。

## ノード外観・操作
Unreal Engine の Material Editor / Blueprint の情報設計を参考にする。ダークな本体、控えめな角丸、カテゴリ別ヘッダー、型別ピン色、接続状態の区別、滑らかなベジェワイヤー、選択枠、エラー表示、未接続時の値編集、対応ノードのサムネイル。主グリッドと補助グリッド。HTML の配色・寸法は参考値で、既存テーマと AnimationStudio の共通スタイルを優先する。表示するピンや型は実際の実装に従い、サンプルのノード名・ピンを仕様と誤認しない。

グラフ上部の個別 Add ボタン群を廃止。空白右クリックでは検索・カテゴリ・ノード追加、ノード右クリックでは削除・複製・コピー等、ピン/ワイヤーでは接続解除等を提供。ピンから空白へドラッグした場合は互換ノード候補と自動接続を検討し、実装済みの型検証に従う。Delete / Ctrl+C / Ctrl+V / Ctrl+Z 等は既存ショートカットと整合させる。出力ノード等の削除禁止条件は保持する。登録済みノードからメニューを構築し、追加ボタンのハードコードを避ける。

## Preview（範囲限定）
全面リニューアルは不要。既存の描画・モデル選択・設定・比較・Live Preview の挙動を維持し、AnimationStudio のプレビューカメラ（回転、パン、ズーム、フォーカス等）の処理と操作体系を調査・共通化する。設定の整理は必要最小限。HTML の球体はレイアウト説明用の仮表示であり、新規レンダラーや球体固定の要求ではない。

## 共通化と既存機能
既存アイコン、テーマ、共通 UI、AnimationStudio の Node Editor・Context Menu・Preview を調査し再利用・改善する。UI の描画・入力は共通化し、Material と Animation のデータ評価は分離する。Save、Apply、Compile、Reload の責務を維持し、Standard/Graph/Instance、Public Parameters、Functions、Custom HLSL、Cooking、C++/C# API、既存 .nxmat との互換性を維持する。未実装機能を見た目だけで実装済みにしない。

## 検証
1. 既存実装の調査結果と変更方針を整理する。
2. Debug x64 ビルドおよび既存関連テストを実行する。
3. 実際の Editor で通常・Details 非表示・Graph 最大化・狭幅・複雑なグラフ・右クリックの画面を確認し、HTML と比較する。
4. ノード追加削除、接続、Undo/Redo、保存再読込、Compile/Cooking、Preview カメラ、AnimationStudio の回帰を確認する。
5. 変更前後のスクリーンショット、変更ファイル、共通化内容、検証結果、未検証項目を報告する。

## 参照ファイルの扱い
index.html はレイアウト比較のモックアップ。A/B/C、左右パネル表示、境界ドラッグ、最大化を試せる。ノード操作、実コンパイル、実3D描画は未実装。既存アイコンは未確認のため仮記号を使用。Before.webp はユーザー提供の現状画面。ノード詳細・コンテキストメニューの最終ビジュアルは未確定であり、この段階の仕様は前回までの壁打ちの方針を整理したもの。

## テクスチャのドロップとノード内プレビュー

- Content Browser の Project Assets または Engine Content から画像1枚を、Texture Sample / Texture Object / World Aligned Texture / World Aligned Normal の **Drop Texture Here** へドロップする。割り当てはノードごとに独立し、同じ Map 名の別ノードには反映しない。Save するまでドラフトのまま。
- Texture 入力にワイヤーがある場合は、接続元の Texture Object にドロップするかワイヤーを切り離す。**Clear Texture** はノードの個別割り当てだけを解除する。
- 色・数値・UV・ノイズ・一部の演算と、通常の Texture Sample / Texture Object では、ノード内の **Preview** で表示を開閉する。ノード内表示を開いても全体の Preview は切り替わらない。
- ノード内の値表示は 0〜1 の UV 範囲を使った 16×16 の簡易表示。シーン依存値・Custom HLSL・Function・テクスチャを経由した演算の結果は全体の Preview で確認する。UVやSamplerを接続したTexture Sampleとワールド投影も、ノード内では最終結果を描画しない。


## コンテンツブラウザの球体サムネイル

- グリッド表示とホバーで、Material、Material Instance、Material Template を球体に適用した画像を確認できる。単体で表面を定義しない Material Function は専用アイコンを表示する。
- マテリアルエディタのプレビューとは独立した静止画。Time は 0 秒で固定。生成中や読み込みエラー時は既存のアイコンを表示する。
- 表示を要求されたカードのみ一件ずつ生成する。Play 中や別のプレビューの使用中は新規撮影しない。GPU 読み戻しはフェンス完了後に回収し、160×160 の画像をエディタセッション内の 64 スロットに保存する。変更通知で古い画像を無効にする。


## Viewport へのマテリアルのドロップ

- 編集中の Scene Viewport で、Content Browser から Material または Material Instance を1つ、変更したいメッシュにドロップする。通常モードでは、そのオブジェクトが表示しているメッシュ全体に適用する。Submesh モードでは、ドロップしたパーツだけに適用する。
- 空白へのドロップや Play 中のドロップでは変更しない。適用は一度の Undo / Redo で戻せる。シーンへ保存するには通常どおり保存する。
