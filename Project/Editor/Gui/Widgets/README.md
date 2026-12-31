# NexusEngine GUI Widgets

Widget APIを追加する場所です。継承型ではなく、`UI::Context&`とDescriptorを受け取る自由関数として実装します。

```cpp
ItemResult ImageButton(Context& context, const ImageButtonDesc& desc);
```

- 公開HeaderにImGui、Win32、DirectX 12の型を含めない
- 共通項目は`ItemOptions`、操作結果は`ItemResult`を使用する
- Textureは`TextureHandle`で受け取り、`ITextureProvider`経由で解決する
- Widget固有の永続状態は、将来Context内のStateStorageへ追加する
- `ImGui::Button`など単純なAPIを無条件にラップせず、Engine固有機能があるものだけ追加する

## Editorでの使用方針

- Editorの正本は `Core/GuiTheme.h` の意味色・論理寸法と `Editor/ImGui/ImGuiStyle.cpp` のDark/Light対応。低彩度の面、青い操作アクセント、別の背景/入力/選択/区切りを使う。`Tools/UI/ImGuiStyle.h` のLauncher基準は変更しない。
- `ImGuiRenderer`初期化とPreferencesの `UI::ApplyEditorStyle()` は既存のfontSize・UI倍率・DPI設定を継承。基準Styleを作り直してから意味色と寸法を一度だけ適用する。`CurrentEditorTheme()` は適用済み寸法を返す。Widget側からDPIを重ねない。
- 選択されている項目だけ `UI::SelectedItemStyleScope` を標準TreeNode/Selectableの描画に適用し、`UI::DrawSelectionIndicator()` は最後のItemへ形でも識別できるマーカーを描く。操作IDやLastItemは変更しない。既存 `UI::IconButton` のselected表示も同じ意味色・下線を使用する。
- `UI::IconSectionHeading(icon, title)` は非対話の見出し。必要なら空iconを渡す。折り畳みButtonや編集項目と偽装せず、実際の処理は従来Panelの責務とする。Detailsのカテゴリ・検索結果、Content Browser Sourcesで使用する。
- 検索欄は既存`SearchBar`を使用する。Outliner、Content Browser、Output Logで再利用する。
  Editorでは通常版を使い、全Panelに適用済みのImGuiStyleを継承する。
  Context版は呼出側が明示した別Themeを使用する場合のAPIとして維持する。
- 型別入力は`PropertyWidgets.h`に定義する。ReflectionのDrawerは値の変換だけを行い、
  入力Widgetや配色を独自実装しない。
- Button/Menu/Tree/Table等の標準部品はImGuiを直接使える。
  検索、Property編集状態、Asset選択など複数Panelで共有する意味のある部品をこの場所へ追加する。

## PropertyWidgets

```cpp
#include "Editor/Gui/Widgets/PropertyWidgets.h"

UI::ItemOptions options;
options.id = UI::ItemId::FromString("Transform.Translation");
options.label = localizedTranslation; // 呼出中に有効な文字列
auto result = UI::PropertyVector(options, translation);
if(UI::HasStatus(result.status, UI::ItemStatus::Activated)) BeginEdit();
if(result.Changed()) PreviewEdit();
if(result.EditFinished()) CommitEdit();
```

`PropertyBool/Int/Float/Text/Vector/Enum`が共通Style、表示名と独立したID、Tooltip、enabled/visible、
編集開始/変更/確定を扱う。Vectorは2〜4成分、TextはUTF-8 byte上限付き。
同じIDを異なるEntityやComponentへ配置する場合は外側のID scopeを分ける。
翻訳とRuntime値検証、Selection、Undo履歴は呼出側サービスが担当する。
編集終了だけが起こるframeもItemStatus::EditCompletedで通知する。

公開ヘッダーにImGui/DirectX/Runtimeの型は出さない。
これらのProperty WidgetはContext固有サービスを必要とせず、適用済みの共通Styleを継承するため
`ItemOptions`と値を受け取る自由関数として提供する。

2026-12-30 Phase 1: Debug x64 NexusGuiTestsで意味色のコントラスト、スケール反復、検索UTF-8/Theme切替、IDとStyleスタック、Level/Runメニューの回帰試験が成功。実画面の確認・OS IME・Docking/DragDrop操作は別途確認する。

## 今後のWidget Gallery

Renzoraの公式設計資料（[Widgets](https://www.renzora.com/docs/r1-alpha8/editor-dev/widgets)、[Editor panels](https://renzora.com/docs/r1-alpha8/extending/editor-panels)、[Theming](https://www.renzora.com/docs/r1-alpha7/editor-dev/theming)）をUIの統一・再利用の参考とする。コードやRust/Bevyは移植しない。将来、Nexus独自Widgetの実際の部品を使用したEditor専用Galleryを用意し、通常・Hover・選択・Disabled・Focus、Dark/Light、100/150%の寸法、日本語長文・狭幅を同一画面で比較可能にする。検索/Property Row/Asset Slot/Asset Tileなど実パネルから共有し、コピーした見本UIは作らない。今回Gallery自体の実装・実画面比較は対象外。
最終結果（22:19 JST）: `NexusGuiTests` Debug x64再実行成功、Dear ImGui 1.92.9bの追加色6スロットと検索寸法も回帰確認。標準 `NexusEditor` Windows x64 Release初回/差分ビルドとも成功（差分はImGuiStyle.cppのみ再コンパイル・リンク）。実GUIのスクリーンショット、DockingやOS IMEの実操作は未確認であり外観の最終採用判定はユーザー確認後とする。
### OutlinerのTable全行選択
`TableTreeRowStyleScope`でTreeNodeの背景のみ抑え、スコープ後に`HighlightTableTreeRow(selected, hovered, focused)`で標準Table RowBg1を描画する。Name/Type二列とindent余白を同色にするための共通Widgetで、`DrawTableTreeRowSelectionIndicator`の左線は列原点へ揃える。SpanAllColumnsへの切替は入力領域を変えるので採用しない。通常行の交互背景・Prefab識別・同一Item ID/Rect/DragDropを維持。2026-12-30 NexusGuiTestsのDark/Light・150%・実draw data全列試験成功。実ウィンドウの入力・外観は未確認。
### TreeNodeExの親子接続線（flat + ListClipper）
ImGui 1.92.9bのネイティブDrawLinesToNodesはTreeNodeの親stackとTreePopが必要。OutlinerはNoTreePushOnOpenであり、再帰Treeへの変更は既存ID/Clipper/入力契約を破るため、`FlatTreeLines.h`と共有DrawList補助を採用する。`PrepareFlatTreeLines`で全展開済み行の親・後続兄弟・visible子を一度キャッシュし、各表示TreeNodeEx後に`DrawFlatTreeNodeLines`を呼ぶ。TreeLines色/太さはEditor Themeに従い、検索flat/閉じたグループに偽の線を描かない。フォルダ・深い階層・画面外親の幹・最後の子の停止をNexusGuiTestsで検証済み。
### Outlinerの編集専用表示・選択制限と種類検索
`RestrictionButton`は標準Buttonと安定IDで操作し、開閉した目・鍵をDrawListで描く。色のみでなく斜線・錠の開閉・混在線で状態を区別する。日本語・英語Tooltip付き。4列TableとTreeNodeEx/FlatTreeLines/ListClipper、選択・名前/種類・D&Dを維持する。
- 編集Worldの世代付きEntity IDに一時状態を保持し、親から子へ継承する。フォルダは現在の所属rootに一括適用（所属変更を後から追従する永続フォルダ属性ではない）。子は継承元の親を解除する。右上解除メニューから表示と選択ロックを個別に全解除できる。
- 目は編集ビューの形状、カメラ/ライト等のガイド、Collider診断を一時非表示にする。照明/Skyの光の結果は維持する。ロックはViewportの選択・Gizmoを抑止するが、Outlinerで選択/確認や解除ができ、配置用Surface Snapはロックされた表示面を利用できる。制限はゲームの保存済みenabledやPlayには伝えない。既存Property Visibleは別機能。
- 実Componentに基づくModel/Light/Camera/Collider・Physics/Prefab/Otherの複数タイプ（OR）と名前検索（AND）。絞り込み中はフラットな一致一覧・件数、解除で元の展開状態へ。選択位置ジャンプは絞り込みを解除し祖先/所属フォルダを展開してスクロールする。
### Details / Inspector Summary（第1段階）
`InspectorSummary.h` の `UI::InspectorSummary(icon, title, subtitle)` は実Entity/Asset等の名前・種別を先に読ませるための非対話情報カード。図形と文字はEditor ThemeのFrameBg/Border/Text/TextDisabled/CheckMarkに従い、論理フォント寸法だけで余白を決め、狭幅はclip＋完全なTooltipとする。値編集やIDは呼出元が担当する。Detailsは実EntityのNameとTypeRegistryの分類・複数選択数を渡し、Name/各Component編集は既存Reflection経路を使用する。
- 既存Blender風の縦カテゴリナビを保持し、Accent左縁線・静かな未選択面・区切りと正規アイコンを統一。Add Componentは表示幅に応じ文字付き主ボタン/折返し/既存iconへ切替し同じ###ID。除去はName直下、ScriptsはEntityごとのCollapsingHeader（保持Scriptあり既定展開）にまとめ、Source Attachmentの全幅Dropと既存payload契約は常設する。
- PropertyRowの重複paddingを撤去しThemeを継承。XYZ軸字は通常Text色＋テーマの軸色帯、数値欄は従来のID/Drag・手入力/確定区間を保ち狭幅で縦積み。回転とScaleの表示アイコンを識別、Prefab操作ボタンは幅に応じて折返し。
- 2026-12-31 Debug x64: GUI Summary Dark/Light 150% 280/500px幅とID・スタック、EditorTests --details-ui 実パネル 280/500px×100/150% 横スクロールなし、Script状態のEntity隔離・Add/Remove・カテゴリ/Property/軸操作を確認。既存Prefab、runtime-details、details-content-actionsも成功。
### Detailsの固定（Inspector Pin）
Detailsの鍵はOutlinerのViewport選択ロックとは別。現在見えているEntity集合（順序付き・主選択を維持）またはContent Asset選択を、`InspectorPinState` がInspectorローカルに保持する。WorkspaceのSelectionService/Content Browser selectionを書換えず、固定中のEntity Property/Material/Component/Source操作はInspectorContextに渡すローカルSelectionServiceを正とする。解除すると現在の通常選択へ直ちに復帰する。操作中の値確定は既存PropertyEditServiceを使う。
- Entityの固定は文書Generation、Play epoch/Runtime scene、型metadata世代、Entity永続ID＋slot世代を照合。編集文書での通常のUndo/Redo・構造編集cloneで同じ論理IDなら継続、対象の一部削除・文書/Play/型交換では安全のため集合全部を解除する。削除後にUndoで対象が復帰しても自動再固定しない。
- 追加・解除・Script instanceはSceneEditServiceの明示対象APIを使用。カメラPreview/Animation値はInspector主選択へ。Workspace選択に依存するFocus/専門Command・未監査の拡張カテゴリは選択不一致時に無効にし理由を表示（Reflection検索では固定対象の編集が可能）。通常Undo/Redoの選択復元は維持し、同じ選択のRevisionだけを不要に増やさない。
- Assetは現在path・登録Root・既存GUID/ファイルstampを保持し別のContentMetadataRequestと依存/参照modeを使って同じ文書を編集。グローバルAsset選択へ戻る命令は固定中に無効。Asset移動・削除・ID置換時は解除、GUIDのない変化した旧fileも同一と断定しない。固定のための新規sidecarは発行しない。
- 既存Add Componentと明示理由Tooltip付きRemoveボタンを同じToolbarへ整理。Source Drop・カテゴリ・Undo/Redo・日英・既存Widget IDは従来契約を維持する（検索行はEntity別IDで分離し誤編集を防止）。
- 2026-12-31: `NexusEditorTests --details-pin` を追加（実Name入力/Add・Remove popup/Source Drop/ordered multi-selection/Undo・Redo/Asset Save/移動・削除・scene・Playによる解除）。Debug x64 GUI/Details/Prefab/Runtime Details/Content Actions/Viewport/Outliner回帰とRelease x64ビルド合格。独立fixtureのRelease実機でもCamera固定中の別Entity/File選択、Transform変更・Component削除・Undo、Asset固定・解除を確認。

### AssetItemWidget / Content Browser
- MeasureAssetTilesはDPI適用済み実幅・希望画像寸法・CellPadding・ItemInnerSpacingから列数（64以下）と高さを算出。ImGuiListClipperは実行時のtable行高を計測。幅/スクロール変化時も操作対象と表示を一致させる。
- DrawAssetItemVisualは呼出側の実Selectableの上に描画のみ行う。中央寄せpreview/種別icon、UTF-8文字境界の省略、種別/dirty/missing/read-only、Themeの選択/hoverとclip領域を共有。入力/選択/複数選択/D&D/ファイル操作はBrowserの既存責務。Resolve/Poll/previewの所有権をWidgetに移さない。
- ContinueToolbarRowは次の操作の実寸が収まる場合のみSameLine。狭いPanelでもSources/Filter/Clear/3表示/Settingsへ通常入力で到達可能。仮想一覧には表示先と戻る操作、親子パスには実フォルダへのBreadcrumb。Grid/List/Details・長い名前のTooltipを統一。

- 検証済み: NexusGuiTests、NexusEditorTests --content-browser-ui（英日/Dark/Light/150%/420・900px/実UTF-8検索/Clear/選択・複数選択/3表示/Recent復帰/無追加scan）、--content-browser-extended / --details-content-actions / --prefab-drop / --details-pin / --prefab / --details-ui、Release x64の実画面でも実モデルGrid/Details、検索解除、Sources非表示からRecent復帰、Details固定の維持を確認。

### Content Browser: 実アセットへの導線・プレビュー・一括操作・健全性
- EntityAssetRevealは現在のDetails表示対象（Pinを含む）の実PrimitiveRenderを解決する。登録済みModel/Materialの実参照を一覧化し、埋め込み材質はModelへ案内する。サブメッシュで使用しない名付きslot・不一致型を除外し、判定不能は断定しない。RevealはBrowserのRoot/フォルダ/検索/フィルター/表示位置だけを変更し、SceneやAsset GUID、グローバル選択、ロックを変更しない。
- モデルとPrefabの一覧はModelThumbnailの非同期CPU近似。UV、画像、頂点色、PBR係数とnormal/MR/alpha MASKを使用。欠損画像は係数へfallbackし、MASKは深度書込前に判定する。固定照明の近似画像をランタイム画素一致と見なさない。1job、75ms間隔、CPU画像資源256枠の有界LRU、世代不一致の完了結果は破棄。通常スクロールやhoverでモデルのGPU Renderを開始しない。
- 選択中の対応モデルのみ、Asset Detailsから明示的に実Rendererの固定照明プレビューを要求できる。元サブメッシュ材質を保持、選択変更で要求解除、Play/既存Preview優先時は待機、失敗時はCPU画像と理由を表示。既存64枠GPU画像キャッシュを材質球と共有。初回共有GPU資源公開に既存WaitForIdleが発生し得る。新しい毎フレームwaitは導入しない。
- Material/Instance/Templateの一覧に既に存在する実Renderer球をAsset Detailsで拡大再利用。保存済み内容とLive draftを区別。Graphはjob token・実際の現行PSO・parameter/resource・描画済みwarmupを確認してからcaptureし、capture frameも同様に検証する。待機は最大12秒、失敗や古い世代の結果を成功画像にしない。外部変更に対し古い常駐資源を再撮影せず、必要時は明示Refreshを案内。通常Main/Play/MaterialEditorのGraph描画は変更しない。
- 一括編集は登録済みAssetの複数選択（2〜256件）。名前はprefix/suffix/置換/連番の適用前previewを確認してから既存mutationへ渡し、重複、危険なパス、sidecar衝突を防ぐ。タグはeditorTags、GUIDと既存sidecar内容を保持。インポートは既存ローカル設定で次回reimport時の依存読込のみを対応とし、未対応の項目を作らない。Undo/Redo/外部変更との競合は安全を優先する。
- 健全性はユーザー要求時のみBackground workerで既存dependency graph/資産メタデータを検査。Missing reference/Unused candidate/現時点Import通知/調査範囲の警告を分離する。動的参照、未保存、読み取れない資料などがあるため未使用は候補であり自動削除しない。結果が古いときは再検査を要求し、Revealは既存Browser処理を使用する。
- 実機確認（2026-12-31・独立fixture・Release）：葉の色/透過、木材/金属Bench、実モデルGPU捕捉、Pin中のRevealとUndo、複数名変更preview→Cancel、健全性候補のReveal、青Standard/緑Instance/WorldNormal/Emissiveの球とDetails拡大。大規模CityでのFPS比較・未対応形式の画素一致・全資産の動的参照網羅は未確認。
- CatalogのSourceRevision（実source更新または監視の不確実性）と通常表示revision（型/一覧メタデータ）の責務を分離。選択時の内部Atomic staging `.nexus-<UUID>.tmp` のみ通知対象外、実材質/画像へのrename先は検知する。通常の選択・初回フォルダ表示・重複通知でプレビューを消去しない。真のsource変更後は保守的に明示Refreshで再取得。ツールバーと空白右クリックのRefreshどちらもプレビューを再読込する。
- 実OS通知でAtomic sidecar保存時に親directoryのModified通知も発生すると確認。DirectoryChangesのActionを保持し、存在確認済みdirectoryのModifiedだけsource判定から除外する（create/delete/rename・不明・監視失敗・overflowは維持）。通常選択やtype revisionを実source更新と誤認しない。実source変更時のみroot・source stamp・最初のAction/相対pathを1回記録する。最終Release 06271273... の独立fixtureで初回14材質球自動生成、sidecar無しAsset選択と他材質の選択切替でGrid/Details画像保持、外部baseColor青→赤変更だけを検知、Refresh後赤球反映、Graph5種exact captureと実モデルBench GPU再確認に合格。Editor本体やゲームの素材には書込なし。

## 共通ノードエディタ / Widget Gallery（2026-12-31）

Material / Animation Controller / PostProcess は既存の `Editor/Gui/Nodes/NodeEditor`・`NodePresentation` を正本にします。独自のCanvas/Pin/Link/タイトル描画を増やさず、`NodeDef` / `PinDef` / `WireDef` で見た目を渡し、`NodeEditorSession` と `NodeEditorCanvas` でContext/Styleを分離します。リンク可否、編集・Undo/Redo、永続IDおよびRuntimeデータは各Documentが所有します。

- `Navigation` は全体表示、選択表示、拡大・縮小、100%、ミニマップ切替の操作要求だけ返す。Documentが描画後に `FrameAll` / `ZoomAt` を適用し、論理ノード座標を維持する。
- `Palette` は共通SearchBarでノード名/カテゴリ/別名を日本語・複数語AND（ASCII大小同一）検索し、名前からの一致を優先。入力欄のEnterは結果へのフォーカス移動、結果のEnter/クリックで確定（IMEでの誤作成を回避）。
- コメント枠・Align Left/Top・メンバー選択・タイトル編集・削除は共通。**コメント枠は開いているエディタのセッション内のみ**。アセットへ保存されない。Document再読込、UndoでCanvas再生成、または不安定なノードID並び変更時に消えることがある。実Runtime/Animation/Material Graphデータを汚染しない。削除されたノードへ誤って新規コメント枠を継承させない。
- 構造色/文字/選択アクセントを現在のEditor Dark/Light Themeに追従し、ピンの型・カテゴリ識別色を維持。小さいCanvasではミニマップを自動的に省略する。

Help → Widget Gallery（Windowの共通パネルからも開ける）は現行のWidgetを使う実動作サンプルです。操作、プロパティ、アセット、階層、ノード、アイコンを検索でき、局所的なデモ状態で操作・配色・文字・余白を確認できます。本物のScene/選択/アセット/Undo/Play/Preferencesは変更しません。新しいWidget追加時はこのGalleryに実Widgetのデモを追加し、別実装で見た目のみを模倣しないこと。


### Editor Plugin SDK

Plugin v1 exposes existing `IconSectionHeading` and button styling through the editor Host C ABI; independent DLLs use the same ImGui context/allocator and host-owned Dock windows. No private C++ widget/Scene/Renderer pointers are public. Extend this API deliberately, test widgets in Gallery, and follow [Editor Plugins](../../../Docs/EditorPlugins.md).
