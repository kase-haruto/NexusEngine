# NexusEngine — Editor Workspace 改修仕様

## 参照資料
- index.html: 作業領域の階層と切替の操作モックアップ。HTMLをエンジンに組み込まない。
- Before.webp: 現行画面。既存Material Editor内のデザインは原則維持。

## 必須要件
1. メインウィンドウの共通メニュー直下に最上位Workspaceタブを配置。Scene Editor、Material Editor、Prefab Editor、Animation Studioは同階層。通常のDocking Panelとは別階層とする。アクティブWorkspaceのみがメイン作業領域を使用し、Scene専用Outliner等は他Workspaceで常時表示しない。
2. 既存ImGui Dockingを活用し、WorkspaceごとにDockSpace IDとWindow IDを分離。既存パネルを再利用し、内部UIの全面改修を避ける。タブはアセット名・既存アイコン・選択状態・未保存マーク・閉じる操作を表示。Sceneは基本Workspaceとして保持。
3. Content Browserから対象アセットを開くと対応Workspaceを生成/選択。同じアセットIDは重複生成せず、別アセットは独立セッション。切替時に編集データ、Undo/Redo、選択、カメラ、グラフ位置、レイアウトを保持。未保存の終了は保存・破棄・キャンセル。非アクティブなPreview描画は停止し、復帰時に再開。ゲームランタイムはWorkspace切替だけで停止しない。
4. Content Browser、Output Log、Terminalは必要時に各Workspaceで利用できる共通ツールとする。配置、タブサイズ、配色は既存テーマ優先。タブ多数時はスクロール等で対応。

## Preview 不具合（UIモックでは再現・修正不可）
モデル/形状切替後の非表示やPreparing camera previewの滞留を実機で再現し、原因を調査する。Preview Scene/Entity、Mesh読み込み、Camera登録、Bounds、RenderTarget/SRV、GPU fenceとリソース寿命、Dirty状態、非同期競合、Workspace復帰を確認。最後の選択が表示され、失敗時は診断と再試行が可能なこと。可能なら新モデル準備完了まで旧表示を維持。AnimationStudio共通基盤への回帰も確認。UI全面変更は不要。

## 既定マテリアル
プロジェクト生成・初回起動で作られる既定マテリアルの実体、生成元、参照先を調査。内部アセットをProject Assetsに無条件生成しない。既存のAsset Registry/参照方式を優先してEngine/Editor/Developer/Projectを区別。Content BrowserではProjectのみを既定表示、内部コンテンツは設定で表示切替、原則読み取り専用、編集はProjectへの複製。既存ユーザー編集済みファイルを自動削除しない。Cookingでは実際のランタイム依存を収録し、Editor専用アセットを除外。新規・既存プロジェクトで検証。

## 完了条件
- 各Workspaceの切替、複数アセット、未保存終了、編集状態の復帰、レイアウト保存を実機で確認。
- PreviewでSphere/Cube/Plane/任意モデルを連続切替、リサイズ、Workspace復帰、読み込み失敗後の復旧を確認。
- 新規プロジェクトの生成前後ファイル構成、既定マテリアル参照、既存プロジェクト互換、Cooking/配布を確認。
- ビルド結果、根本原因、修正箇所、実機スクリーンショット、未検証項目を報告。

## モックアップの範囲
タブ切替、アセットオープン、未保存表示/終了確認、共通パネル表示、Content visibility、形状選択を疑似実装。3D描画、シェーダーコンパイル、実アセット保存、永続レイアウト、Dockingやドラッグ操作は実装しない。サンプルの名称・アイコン・形状は仮のもの。実装上の根本原因は未調査。
