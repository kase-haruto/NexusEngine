# エディタのボタン画像

エディタの「ヘルプ → エディタのアイコンと配置ガイド」から、いつでもこのガイドを参照できます。
ウィンドウをドッキング・スクロールでき、再読み込み・全文コピーにも対応しています。

File／編集／実行などのメニューは、タイトルバーのNXロゴの右側、NexusEngine名の左側に表示します。
幅が足りない場合は「...」から全メニューを開けます。メニュー部分はクリック操作を受け取り、エンジン名や余白からウィンドウをドラッグできます。

このディレクトリはエンジン付属のUI画像の配置先です。
開発チェックアウトでは `Project/Resources/Editor/Icons/`、配布エンジンでは
`Resources/Editor/Icons/` にPNGを置き、エディタを再起動してください。
ゲームのAssetsフォルダに置く必要はありません。

共通UI、Viewport、Details、Content Browser、Place Actorsの主要アイコンには
[Material Symbols Outlined](https://fonts.google.com/icons) を使用しています。
スロープ、中空の筒、物理コンポーネントは用途に合わせたNexusEngineの図形です。
元のSVG、配布PNGの寸法・SHA-256・ライセンスは `IconSources.json` に記録しています。

同梱アイコンのPNG（76×104）は、24px版を (2, 2)、72px版を (2, 30) に収めます。
表示の実ピクセル幅が24以下なら24px版、それを超える場合は72px版から描画します。
Content Browser用のアイコン（336×260）には、実ピクセル幅が72を超える場合の256px版を (78, 2) に追加しています。
各アイコンはGPUテクスチャ1枚で、描画時に解像度に対応するUV座標と表示色を選びます。
アイコン固有の色は IconSources.json の color（#RRGGBB）に記録し、ライトテーマでは同系色を暗くして表示します。
既存形式の正方形PNGも差し替えに使えます。

Place Actorsではカードまたは一覧の空欄を右クリックし、「表示密度」を選択できます。
既定値はコンパクトです。

| 操作 | ファイル名 |
| --- | --- |
| 保存 | `file.save.png` |
| 元に戻す / やり直す | `edit.undo.png` / `edit.redo.png` |
| 再生 / 一時停止 / 再開 / 停止 | `play.start.png` / `play.pause.png` / `play.resume.png` / `play.stop.png` |
| C++リロード | `project.reloadCpp.png` |
| 選択（Select） | `viewport.select.png` |
| 移動 / 回転 / 拡縮 | `viewport.translate.png` / `viewport.rotate.png` / `viewport.scale.png` |
| ローカル / ワールド | `viewport.local.png` / `viewport.world.png` |
| スナップ | `viewport.snap.png` |
| カメラ設定 | `viewport.cameraTools.png` |
| 表示設定 | `viewport.show.png` |

ViewportのTool・設定ボタンは、選択／有効状態をエンジンのアクセント色の背景と枠で示します。
Localはアクセント色、Worldは通常色で座標系を示し、Tooltipに座標系の名前を表示します。
スナップは有効時、表示ボタンはギズモ表示中に強調します。視点ボタンは設定Popupを開いている間に強調します。
表示ボタンのTooltipでは、ギズモ・ガイド・診断それぞれの有効／無効も確認できます。
右上Overlayの端の矢印で操作部全体を折り畳み・再展開できます。
各アイコンの右側の矢印で詳細Popupを開閉します。アイコン自体では詳細を開きません。
詳細PopupはHeaderの下端から6論理ピクセル空けて表示し、ボタンやアイコンに重ならないようにします。
座標系アイコンはLocal/World、スナップアイコンはスナップ、表示アイコンはギズモ表示を切り替えます。
視点アイコンは状態表示で、視点の設定は隣の矢印から行います。
表示設定の詳細は「ガイド」「情報表示」「プレビューサイズ」ごとにも折り畳めます。
Tool・Headerのボタンは28論理ピクセルへ縮小し、画像と図形も小さくしています。

画像は通常のPNGを配置するだけで差し替えられます。状態ごとに画像を変える場合は、任意で
`viewport.translate.active.png`（選択中）、`viewport.translate.inactive.png`（非選択）などを追加してください。
状態画像を優先し、ない場合は通常の `viewport.translate.png`、通常画像もない場合は既存の図形を使います。
同じ規則を `viewport.rotate`、`viewport.scale`、`viewport.select`、`viewport.local`、`viewport.world`、
`viewport.snap`、`viewport.cameraTools`、`viewport.show` に使用できます。

## Details左側のコンポーネント選択タブ

同じディレクトリに次のPNGを配置し、再起動してください。
画像があるタブだけを置き換えます。未配置のタブは既存の図形アイコンと操作を維持します。
選択状態の強調、ツールチップ、ボタンのサイズ・並び順も維持します。

| タブ | ファイル名 |
| --- | --- |
| オブジェクト（Transform） | `details.Object.png` |
| レンダリング | `details.Rendering.png` |
| マテリアル | `details.Material.png` |
| カメラ | `details.Camera.png` |
| ライト | `details.Light.png` |
| 空 | `details.Sky.png` |
| 距離フォグ | `details.Fog.png` |
| 空の大気 | `details.SkyAtmosphere.png` |
| スカイライト | `details.SkyLight.png` |
| 高さフォグ | `details.ExponentialHeightFog.png` |
| その他 | `details.Other.png` |

拡張カテゴリには `details.<PropertyCategoryの登録ID>.png` を使用します。
ファイル名の大文字・小文字を上表に合わせてください。

透過PNG、正方形（32×32 または 64×64 推奨）。表示はフォントの大きさに合わせて
拡縮します。最大128枚、1枚4MiB・1024×1024までです。ファイル拡張子は `.png` を使用します。
未配置・読み込み失敗の場合は文字ボタンを表示します。画像の再読み込みには再起動が必要です。
画像ボタンでもツールチップ、操作の有効・無効、ショートカットとCommandの動作は共通です。

## 追加のボタンを画像化する

`Editor/Gui/Widgets/EditorIconButton.h` の `UI::EditorIconButton(iconKey, label, fallbackSize)` を使用します。
`iconKey + ".png"` が画像名、`label` が未配置時の表示名です。
ImGuiの `##` / `###` によるIDもそのまま使えます。

```cpp
if(UI::EditorIconButton("my.action", text.Label("my.action", "button").c_str())) {
    commands.Execute("my.action");
}
```

`EditorToolbarRegistry::RegisterButton` で登録したボタンは、登録IDを画像名として自動対応します。
描画側でGPUリソースを管理する必要はありません。画像は `ImGuiRenderer` がロードし、終了時に解放します。

## ツールバー配置

Select／移動／回転／拡縮はViewport左端のTool Shelfに配置しています。
初期状態はアイコンのみです。上部の「>」で名前付き表示へ展開し、「<」で戻せます。
移動＝W、回転＝E、拡縮＝Rは従来どおりです。Selectはギズモを隠し、クリック選択を行います。
Local/World、スナップ、視点、表示は右上の小幅Headerに分離しています。
Tool ShelfとHeaderは画像に重ねて表示し、レンダーターゲットのサイズを減らしません。
ボタン・Popupへの操作は背後の選択やギズモへ伝わりません。
これらは固定のViewport内配置です。以下の移動・保存操作は保存／Undo／再生などの共通ツールバーに適用します。

- Alt＋左ドラッグでボタンを移動できます。操作そのものは実行しません。
- ボタン上の右クリックでX/Yオフセットを数値調整できます。無効なボタンも配置調整できます。
- 同じメニューから対象ボタンまたは全項目を初期位置へ戻せます。
- 移動後は自動保存し、次回起動時に復元します。
- 保存先は `%LOCALAPPDATA%/NexusEngine/Editor/User.settings` の `toolbar.offset.<登録ID>` と `toolbar.placement.<登録ID>` です。
  個人設定として各プロジェクトで共用します。Dockウィンドウのレイアウト保存とは別です。
- UI倍率が変わっても論理座標で位置を保持し、画面外に隠れる位置は表示時に制限します。
  手動位置は近い側の左右端からの距離と、上端からの高さで保存します。
  最大化・縮小・復元でも同じ行と端の距離を維持し、現在の自動配置位置に対するオフセットを再計算します。
  一時的に収まらない小さな画面では表示だけを制限し、保存した位置は壊しません。
  以前のオフセット設定は読み込み時の描画位置から新方式へ移行します。

## Viewport Toolの追加

`Editor/Services/ViewportToolRegistry.h` のDescriptorを `ViewportTools::RegisterTool` へ登録します。
識別子、翻訳キー、画像キー、Group、必要ならShortcutと選択時callbackを指定します。
Tool ShelfはRegistryを走査するので、`ViewportPanel`にボタン分岐を追加する必要はありません。

```cpp
workspace.ViewportEditor().RegisterTool(
    {"viewport.measure", "viewport.measure", "viewport.measure", "debug",
     ViewportToolGlyph::Other, 0, "", {}},
    [] { /* 独自Toolの開始処理 */ });
```

Group名は拡張側でも追加でき、境界にSeparatorを表示します。`variantOf`は派生Tool用のメタデータです。
Box/Circle/Lasso等の実際の派生操作は今回追加していません。
登録と実行可否・選択状態・Tooltip・Shortcutは既存の `EditorCommandRegistry` を再利用します。
独自Tool選択時はControllerが編集を確定し、通常のTransformギズモを停止してからcallbackを呼びます。
標準ToolはこれまでのImGuizmoとUndo/Redo経路を使います。
サイズは共通Themeの `ViewportToolShelfStyle` が管理し、18pxフォント基準でUI倍率に追従します。

## ヒエラルキー

### Viewportでの選択・右クリック操作

- 左クリックで選択、空白のクリックで解除、Shift＋クリックで追加、Ctrl＋クリックで選択を反転します。
- 空白から左ドラッグすると矩形選択します。Shiftは追加、Ctrlは範囲内の選択を反転し、Escapeで押下前の選択へ戻します。矩形は投影された描画境界とCamera／Light等の表示アイコンを対象にします。
- Objectのダブルクリック、またはFで選択集合全体へFocusします。
- 短い右クリックでアイコン付きの操作menuを開きます。選択済みObject上では複数選択を維持し、未選択Object上ではそのObjectを対象にします。
- 右ドラッグは従来のcamera操作です。RMB＋WASD/QEで移動、Shiftで加速、RMB＋wheelで速度変更、中ボタンドラッグで平行移動、wheelで前後移動します。camera移動後にmenuは開きません。
- menuからFocus、Details、登録Tool切替、作成、Component追加、Local Transformの各値のreset、選択／解除、名前のcopy、Undo／Redo、削除を利用できます。編集操作は既存の履歴を使用します。
- Tool Shelf・Header・Preview・Popup上の操作は背後の選択へ伝えません。

OutlinerはUEの構成を参考に「名前 / 種類」（英語ではItem Label / Type）の2列で表示し、境界をドラッグして列幅を変更できます。
名前の左には、TypeDescriptor.editor.iconに登録されたComponent画像を最大3種類表示します。同じ画像はまとめ、名前とTransformだけのEntityにはdetails.Objectを使用します。
名前列・種類列のどちらを右クリックしても、フォーカス、Details表示、名前変更、Component追加、階層操作、情報コピー、表示切替、削除を利用できます。
名前変更はダイアログの確定時だけ履歴へ記録し、取消では変更しません。Component追加は検索付きの共通Browserを開きます。
選択済みの行を右クリックしても複数選択を維持します。階層メニューの親解除は右クリックした1件に適用し、Local Transformを維持します。
空白・下部ルート領域のメニューには作成、Undo/Redo、表示中の全選択、選択解除、全階層の展開・折り畳みを用意しています。
行のTooltipには全Componentの表示名と安定型IDを表示します。Game／Plugin／C#の独自型も共通Metadataから表示し、型登録の更新時に反映します。
DetailsのComponent見出しとScript選択にも同じIcon IDを使います。未指定の型にはcomponent.Defaultを使用します。

空・大気・霧・アニメーション・既定Componentと、主要なFile／Edit／Workspace操作にGoogle Material Symbolsの透過PNGを追加しています。
画像の出典・固定commit・色・SHA-256はIconSources.jsonに記録しています。主要メニューとOutlinerの作成・編集メニューも共通アイコンを使用します。

行の背景は `BeginTable` の `ImGuiTableFlags_RowBg` で交互に表示します。
背景色はエンジン共通Styleの `ImGuiCol_TableRowBg`／`ImGuiCol_TableRowBgAlt` に従います。
行、空白、下部のルート領域を右クリックし、「エンティティ作成」メニューから
Entity・Model・Camera・Light・Skyを作成できます。作成先はシーンのルートです。
既存の作成Commandを使うためUndo/Redoに対応し、再生中など編集不可の状態では作成できません。
ツールバーからはエンティティ作成ボタンを削除しました。

## Component BrowserのアイコンとComponentの追加・解除

Component Browserのカード画像は、Component登録情報のIcon IDで選びます。例として`component.Health.png`をこのディレクトリ直下へ置き、Icon IDに`component.Health`を指定してください。64〜128pxの正方形・透過PNGを推奨します。1辺1024px以下・4MiB以下、最大128画像です。PNGの追加・差し替えはOS通知で実行中にも反映します。通知の利用不可／飽和や退役上限時はEditorを再起動してください。

Engineでは`NEXUS_COMPONENT_EDITOR`、C#では`ComponentEditor` Attribute、Nativeでは型Metadataのeditor.iconから指定します。ゲームAssetsのTexture pathを直接渡しません。未配置時は既定のアイコンへfallbackします。

新規Componentの登録、翻訳、Build、表示先、アイコンの指定例は[Component Browser開発ガイド](../../../Docs/ComponentBrowser.md)を参照してください。追加済みComponentはDetailsの「Componentを解除」から外せます。必須型は保護され、Undo／Redoで復元できます。

## Content Browserの共通アイコン

### DetailsとContent Browserの操作

Details上部にはFocus、Component値操作、Component追加のアイコンを配置しています。検索はカテゴリを横断し、プロパティ名・安定ID・Component名で公開値を絞り込みます。
Detailsの入力欄は角丸・境界・余白を統一し、長いラベルを折り返します。複数値が混在する場合はラベル側へ表示します。
Vector／Rotationは色付き軸badgeと数値を分離し、Inspectorの横幅を使います。横並びを優先し、3成分ではフォントサイズの10.8倍未満の入力幅だけ縦並びへ切り替えます（18pxフォントなら約194px）。狭い横並びではbadgeと左右paddingを縮め、入力精度・ドラッグ速度は維持します。
Boolはfocus・keyboard操作を保つスイッチ、色はRGBAとAlpha preview／Hue wheel、Object参照は型アイコン・参照切れ表示・解除ボタンで表示します。
Assetは小さなpreview付きcardへまとめ、画像・割当欄からのdrop、クリック選択、解除、hover時の拡大previewを使用できます。
プロパティのラベル／値を右クリックすると、値のコピー、選択対象への貼付け、Propertyパスのコピーを利用できます。Component値操作からは同型Componentの公開編集値をまとめてコピー／貼付けできます。複数instanceは番号ごとに操作します。
貼付けは現在の型・PropertyKind・setterを再検証し、複数選択を一つのUndoへ記録します。型不一致・読み取り専用・Play中の貼付けは無効です。Scriptコンテナの型変更は従来のScript pickerを使用します。

Content BrowserはAssetファイルのコピー／切り取り／貼付け（Ctrl+C/X/V）、F2で名前変更、Enterで開く操作に対応します。Text入力やPopup中にはこれらのキー操作を取りません。
貼付けは同じ書込可能root内の通常Assetファイルが対象です。Sourceとfolderの複製は既存の専用操作を使用します。外部依存を持ち別folderへ移動できない形式も、同じ制約で貼付けを無効にします。
コピーは新UUIDを発行し、同名fileは上書きせず_Copy名を付けます。切り取りは貼付け時に参照更新付きの既存移動計画を開きます。いずれも既存のUndoへ接続します。
右クリックから保存folderへ移動、同じ種類への絞り込み、既存形式のAsset参照のコピーも利用できます。空白メニューに全選択／選択解除／検索・filter解除、下部に項目数と選択件数を表示します。

Content Browser のアセット画像は24・72・256pxを収録したアトラスです。操作用には単独PNGもあります。画像ごとの色と形式は IconSources.json で確認できます。

実ファイル名・Symbol名・色・配置場所・出典は[ContentBrowserIconList.md](../../../Docs/ContentBrowserIconList.md)を参照してください。登録済みのFolderやSave等は一覧の実ファイル名（例: asset.folder.png／file.save.png）を差し替えてください。PanelやDirectX12コードの編集は不要です。

既存の実行中の再読み込みを使用します。必要ならIconTheme.jsonで実ファイル名の拡張子を除いたキーをtrueにしてテーマ色、falseにしてPNGの色を使用できます。

## Content Browser 追加画像（2026-12-17）
asset_input_action / asset_input_context / asset_animator / asset_timeline / asset_material_instance / asset_material_function / asset_material_template / asset_pbr_set は IconSources.json 内の自作 SVG を使用。変更時は SVG を 24・72・256 px に個別にラスタライズし、336×260 の透過 PNG の (2,2)・(2,30)・(78,2) に配置し SHA-256 も更新する。色はテーマの color で指定し、選択時は CheckMark を優先する。初回は128枚まで4並列で読み、登録後に描画する。

## Material Symbols アイコン監査・追加（2026-12-31）

全既存PNG/登録ID/実際の呼び出しを確認し、意味が通じる操作（再生・停止・一時停止、移動/回転/拡縮、フォルダ・レベル・画像・音声など）は維持しました。コード操作はゲームの再生操作と形で区別します。C#とC++のボタンは同じ工具記号に `C#` / `C++` を常時表示し、各スクリプト/ネイティブコードのビルド・再ロードであることを日英のTooltipで示します。

| 操作／キー | 採用した Material Symbols Outlined |
|---|---|
| `project.reloadCSharp` / `project.reloadCpp` | 共通の `construction`（工具）＋C# / C++ の文字 |
| `runtime.changes` | `difference` |
| `runtime.reset` | `settings_backup_restore` |
| `details.pin` / `details.unpin` | `keep` / `keep_off`（Viewportの選択Lockとは区別） |
| `asset.batchEdit` / `asset.health` | `edit_note` / `fact_check` |
| `asset_prefab` | `category`（組み合わせられた形状） |
| `place.sphere` / `place.plane` / `place.cone` | `circle` / `crop_square` / `change_history` |

RuntimeのPlay/Pause表示は既存の `play.start` / `play.pause` に対応付けます。DetailsのCurve Binding/Keyframe/Skeletal Animationは既存の曲線/アニメーション図柄、Place ActorsのSkyLight/HeightFogは既存の専用図柄を再利用します。床・壁・天井・PlatformはPlaneの図柄でCubeと区別します。ファイルや操作の意味が同じ場合は別名で同じ画像を再利用し、Save/Save Allは保存図柄の統一を優先します。独自のC++/C#/Headerファイル、マテリアルのInstance/Function/Template、Inputなどの識別図柄は維持します。

新規・差替11件の公式SVGを `MaterialSymbolsSource/` に同梱し、[Google Material Symbols](https://developers.google.com/fonts/docs/material_symbols?hl=ja) のOutlined の固定コミットから得たURLとSVG/PNG SHA-256を `IconSources.json` に保存しています。ライセンスは同梱の `MaterialSymbols.LICENSE.txt` (Apache-2.0)。PNGはWindows開発機のWPFで白いAlpha Maskに変換した派生物です。

PowerShell 7 でリポジトリのルートから以下を実行します。既定は検証のみ、意図的な再生成時だけ `-UpdateManifest` を指定してください（ネット接続不要）。

```powershell
pwsh -File Project/Tools/UI/Regenerate-MaterialSymbols.ps1
pwsh -File Project/Tools/UI/Regenerate-MaterialSymbols.ps1 -UpdateManifest
node Project/Tests/ReviewConsistency.mjs
```

126枚（最大128枚）。追加時は既存の意味が合う画像を再利用し、上限・24/72/256のAtlas配置を守ってください。新規ライブラリやランタイムの依存はありません。テーマ固有色、選択色、DPIによるTier選択は従来の描画経路を維持します。
