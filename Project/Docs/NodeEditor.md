# 共通 NodeEditor

Material、Animation Studio の Controller、Rendering Pass が同じ描画処理を使う。製品コードから ImNodes にアクセスするのは Editor/Gui/Nodes/NodeEditor.cpp だけ。NativeContext() は診断・テスト用。

## 責務

| 共通 UI | ドメイン |
|---|---|
| NodeDef、PinDef、WireDef の描画、テーマと型レジストリ | カタログ、型推論、ID、既存リンクからの接続状態 |
| ドラッグ中の可否表示、作成・切断イベント | 接続方向・型・サイクル・上限の検証、変更確定 |
| 選択、整列、コメント、検索、編集コマンドの入力 | コピー内容、ID・参照の再割り当て、Undo/Redo、保存、適用 |

各パネルは NodeEditor を所有する。NodeEditorSession が前の Context を、NodeEditorCanvas がフォントとスタイルを復元する。低レベルの BeginNode、BeginInput、Link などはラッパー内の実装と既存の利用者向けに維持する。

## ノードの追加手順

1. ドメインでノードの保存・評価・検証と作成処理を定義する。既存形式の ID を維持する。
2. エディターごとに Theme() の types と categories へ表示規則を登録する。型 ID は文字列で、別 Context で同名を使っても干渉しない。未登録のピンは灰色の円、ヘッダーは青灰色になる。
3. 各フレームで表示名・ピン・接続状態を組み立て、DrawNode に渡す。出力は右寄せで、未接続入力だけ drawDefault を呼ぶ。本文がある場合だけ一意の bodyId と body を与える。コールバックは同期実行される。空の静的属性は前フレームの矩形を取り込むため作らない。
4. 全ノードの後に DrawWire と MiniMap を呼ぶ。Close 後に ConnectionFeedback、LinkCreated、LinkDestroyed を処理する。判定用コールバックは読み取り専用とし、確定時にもドメインで再検証する。
5. 追加候補を PaletteEntry に登録する。key は非負の識別子で、Palette は未選択時に -1 を返す。検索対象は名前、カテゴリ、別名。ContextClick と DroppedPin から開き、ドロップ時はドメインで候補を絞って接続する。ピン番号 0 は Material の出力ノード ID とは別で、各パネルではドラッグなしを表す。
6. NodeActions の Shortcuts と Menu が返す要求を既存の文書編集に渡す。グラフの配列変更は参照を使い終えた後に行い、追加と接続を一つの履歴にまとめる。

### 記述例

既存の editor と zoom を使う。登録は初期化時に行い、実際のノード ID と座標は Document から得る。

```cpp
auto& theme = editor.Theme();
theme.types["Number"] = {theme.green};
theme.types["Flow"] = {theme.white, UI::PinShape::Triangle};
theme.categories["Math"] = theme.green;

UI::NodeEditorSession session(editor);
UI::NodeEditorCanvas canvas(editor, zoom);
editor.SetNodePosition(10, {40 * zoom, 80 * zoom});
editor.SetNodePosition(20, {260 * zoom, 80 * zoom});
UI::NodeDef source{10, "Value", "Math"};
source.pins.push_back({101, "Value", "Number", UI::PinDirection::Output, true});
UI::NodeDef target{20, "Result", "Math"};
target.pins.push_back({201, "Input", "Number", UI::PinDirection::Input, true});
editor.DrawNode(source);
editor.DrawNode(target);
editor.DrawWire({1, 101, 201, "Number"});
editor.MiniMap();
canvas.Close();
```

## 描画と操作

NodePresentation.h の NodeTheme がグリッド、角丸、影、カテゴリの基準色、ピン寸法、ワイヤー幅、エラー色、オレンジの選択枠を持つ。接続済みのピンは塗りつぶす。WireDef の directed は矢印、active は再生中などの強調に使う。背景はノードの寸法確定後に同じ描画チャンネルへ描き、タイトル文字や他のノードを覆わない。

- 中ドラッグでパン、ホイールでカーソル基準の 25～200% ズーム。FrameAll とミニマップは表示だけを変更する。描画座標は論理位置 × zoom、保存は NodePosition / 描画時の zoom。パンを保存座標に加えない。
- Ctrl + クリックで切断する。Controller は出力から別の遷移を作れるようピンドラッグによる切断を無効化する。右ドラッグはメニューを開かない。
- Ctrl+C、Ctrl+V、Ctrl+D、Delete と右クリックを使う。コピーは各ドメイン内部で完結し、選択内の参照を再構築する。固定ノード、最後の状態などの保護は各ドメインが行う。
- 複数選択して Align left / Align top を選ぶと次の座標同期時に整列する。Comment selection は選択を囲み、Comments で改名・削除できる。枠はメンバーの移動に追従する。コメントは Context 内の表示情報で、アセットや Undo 履歴には含めない。Context 再生成や ClearGroups で破棄する。

## ドメイン別の実装

- ContentBrowser/MaterialGraphEditor.inl は ContentAssetInspector.cpp の非公開文書と補助関数を共有する。数値ピンの初期値は MaterialGraphDefault が評価定義から取得する。出力の固定値は従来の parameters に書く。演算の a、b、weight、d は ID だけを格納するため、値を変えて確定すると Scalar / Float2 / Float3 ノードを生成してつなぐ。64 ノード上限では追加を無効にする。UV のような評価時入力やリソースには数値欄を出さない。未解決の関数型はコンパイラーで検査する。
- Panels/AnimationStudioController.cpp は白い三角の Exec、固定の Entry / Any State、状態名、再生状況と遷移を管理する。ドラッグ追加も命名確定まで保留する。
- Panels/PostProcessGraphPanel.cpp は HDR と Color を水色のリソースピンとして登録し、PostProcessGraph::Connect と ValidateLinks で検査する。

## テスト

リポジトリ直下から Debug x64 の Generated/Outputs/EditorTests/NexusEditorTests.exe を実行する。--node-editor はテーマ分離、既定値の表示、本文、整列、Context 復元と PostProcessGraph の操作・保存を検証する。--material-projection は幅の違うペイン、グラフとインスタンスのプレビュー、無編集時の保存内容を検査する。引数なしの全体テストに AnimationStudioTests が含まれる。
