# Material System 実装進捗

## 2026-12-10 — 専用 Material Editor の UI 基盤

- HTML の C 案を参照し、既存の ImGui パネル内に幅を調整できる 2 ペインを実装した。左に GPU プレビュー、右に Parameters / Graph または Instance タブを配置した。
- パラメータと Graph の編集をアセットごとのドラフトに保持する。保存前の Undo / Redo、保存状態、再読込時の破棄確認を追加した。保存は従来のスキーマ検証、競合検出、原子的な書き込みを経由する。
- プレビューに Sphere / Cube / Plane、Lit / Base Color / Roughness / Metallic、カメラズームと Fit、Live Preview と手動更新、保存済み状態との切り替えを追加した。無効なドラフトを検出した場合は診断を表示し、直前の有効な描画データを使う。
- Graph タブに Fit とミニマップを追加した。現在の Graph は既存の定数評価を使う。独自シェーダー生成との接続は後続工程。
- 編集内容は既存の JSON スキーマを維持する。Content Browser の既存の開き方、マテリアル ID、シーン内の参照を引き継ぐ。

### 検証

- NexusEditor と NexusEditorTests の Debug x64 ビルドに成功。
- DXC で Primitive Pixel Shader を Shader Model 6.6 としてコンパイル。
- `--material-projection` に合格。ImGui フレームで Graph / Instance タブを表示し、継承した値のプレビュー反映と元アセットの内容を確認。
- `--viewport-interactions` に合格。Editor 全体のテストでは既知の Outliner 行右クリックメニューのアサーションが再現した。
- 開発ビルドを検証用プロジェクトで起動し、初回フレームのログとウィンドウの応答を確認。

### 後続工程

- シーンへの未保存 Apply / Auto Apply、左右同時比較、実寸スケールや任意モデルでのプレビュー、Graph のノードインスペクターと検索。
- Object Aligned、World Aligned Normal、PBR Texture Set とチャンネル割り当て、公開パラメータとテンプレートの拡張、Standard から Graph への変換。
- Graph の HLSL 生成、非同期コンパイル、Graph バリアントのキャッシュと Cooking、Material Function、Custom HLSL、Material Attributes。
- Dynamic Material Instance、Animation Studio、実行時の変更保持、残りのサンプルと性能・配布検証。

## 2026-12-10 — Outliner 修正と Material System の拡張

- Outliner の行コンテキストメニューをリストの子ウィンドウで管理する。列をまたいで安定した Entity ID を使い、クリッパーが行の描画を省略してもメニューを維持する。回帰テストのクリック座標は描画済みの行に合わせた。
- Apply / Auto Apply は不変のドラフトスナップショットを非同期アセット準備へ渡す。アセット ID と相対パスの参照を同じ物理ファイルへ解決し、未保存の親を子 Material Instance に反映する。保存と再読込でドラフトを解除する。
- Base Color、Metallic/Roughness、Normal、Emissive、AO を同じモデルの材質スロットへ割り当てる。Metallic、Roughness、AO のチャンネルを個別に選べる。配布処理も全マップの依存を追跡し、不足を検出する。
- World Aligned / Object Aligned の座標を通常描画、選択、アルファクリップの影、DXR で使用する。法線は投影空間で合成し、ワールド法線へ変換する。
- プレビューに実寸スケール、任意モデル、保存済みとドラフトの並列比較、Normal / Emissive 表示を追加した。比較は同じカメラターゲットに 2 体を描く。Graph にタイプ・ID 検索、選択情報、既存値を参照する Parameter ノードと同一 ID の変換を追加した。
- C++ と C# の Dynamic Material Instance は、既存の作者データや他の Entity を変更せず、描画時に指定したパラメータだけを上書きする。既存の Animation Studio のプロパティトラックについて、発光値を独立したプレビューと Play で検証する。
- 値グラフは HLSL ライブラリを生成し、Editor の DXC ワーカーでコンパイルとキャッシュを行う。配布時には同じ生成器で Graph DXIL を作る。現在の描画は従来の CPU 値評価を使用する。

### サンプル

`MaterialSamples` フォルダーをプロジェクトの Assets 直下へフォルダー名ごとコピーする。Standard PBR、World Aligned、World Aligned Normal、Object Aligned、発光、パラメータ付き Graph、色違い Instance を配置できる。以下は実行中の発光変更の C# 例。

```csharp
var material = entity.Material.CreateDynamicInstance();
material.SetEmissive(new System.Numerics.Vector3(2f, 0.3f, 0.05f));
// 効果の終了時
material.Dispose();
```

### 検証結果

- Debug x64 Editor と Nexus.Managed をビルドし、スクリーンショットを使わずにログで初回フレームを確認した。
- World Aligned Normal サンプルを Runtime で 3 GPU フレーム描画し、正常終了を確認した。
- Outliner の修正後に Editor 全体テストが通過。投影、PBR マップ、未保存の親の継承、動的値の分離を対象テストで確認した。
- 通常描画、選択、Shadow Map、DXR の HLSL を DXC でコンパイルした。値グラフのライブラリを配布物のハッシュ一覧で照合し、循環グラフの Cooking が出力ファイルを作らずに失敗することを確認した。
- C++／C#／Hybrid の配布テストで、追加 PBR マップの同梱と未解決依存の拒否を確認した。

### 未完了

- 独立した PBR Texture Set アセット、追加のパラメータ公開設定、Graph の別アセットへの変換。
- Cook 済み Graph ライブラリの描画 PSO への組み込み、Material Function、Custom HLSL、Material Attributes、および Fresnel・UV Scroll・Dissolve のサンプル。
- スクリプトが動的インスタンスに設定した値を編集シーンへ取り込む操作、任意モデルの自動フレーミング、全シナリオの配布・性能検証。

## 2026-12-10 — PBR Texture Set、Graph 拡張、Play 値の取り込み

- `.nxpbrset` は `version: 1` と `parameters` を持ち、既存の PBR マップ名とチャンネル指定を使用する。Material の `parameters.textureSet` で参照し、同じ Material 内に指定した個別マップやチャンネルを優先する。参照先のルート規則と配布依存を検証する。
- Graph の **Create Graph Copy** は別のアセット ID を発行して設定を複製する。Graph がない場合は既存の値を参照する同等の Parameter ノードを生成する。
- 値グラフの `functions` に `nodes` と `result` を持つ関数を定義する。`Function` ノードの `function` が関数名を指定する。展開深さとノード評価数を制限する。
- `MakeAttributes` の `fields` と `BlendAttributes` の `a`、`b`、`weight` を使い、`outputs.attributes` でサーフェスに接続する。個別出力がバンドルの同じ属性より優先される。CPU と HLSL が共通の展開処理を使用する。定義例は `MaterialSamples/M_AttributesBlend.nxmat`。
- 任意モデルのプレビューで読み込み済みのモデルから範囲と中心を求め、カメラを調整する。実寸スケールは投影計算へ引き続き渡す。
- Play 終了時、変更前からスロット 0 の上書きが有効な同一 Renderer に限って、動的材質の値を保持候補として表示する。初期状態では未選択。選択して反映した変更は通常の Undo で戻せる。

### 検証

- Debug x64 ビルドと Editor 全体テストが通過。Play 終了時に Roughness を選択して取り込み、Undo で元に戻す回帰テストを含む。
- C++／C#／Hybrid の配布テストで、Texture Set 経由の Engine Content 同梱を確認。
- PBR Texture Set を参照するサンプルで Editor と Runtime がそれぞれ GPU 3 フレームを正常終了。属性ブレンドのサンプルは DXIL Cooking に成功。

### 残件

- Cook 済み Graph DXIL の描画 PSO への接続、Custom HLSL、公開パラメータの拡張。
- 入出力を持つ Material Function、Function／Attributes 専用ノード編集と Break Attributes、Fresnel・UV Scroll・Dissolve のサンプル。
- 任意の材質スロットと継承値に対する Play 値の取り込み、および全シナリオの配布・性能検証。

## 2026-12-11 — 配信保留と値グラフの拡張

- 1.11.0 の配信を SDK 検証段階で停止。公開カタログは 1.10.2 のまま。事前生成した SDK はこの節の変更を含まない。
- Material Function は `FunctionInput` の index 0／1 と呼び出しノードの A／B を接続できる。入出力を CPU 評価と HLSL 生成で共有する。
- Graph Editor に Function、Lerp、Make／Blend／Break Attributes の接続を追加。Attributes と単独の値を区別し、Break で指定した属性を個別出力に渡す。
- Graph の公開 Scalar／Color パラメータは安定した ID と表示名を持つ。`parameters.graphValues` の ID 別上書きは Material Instance へ継承され、子側を優先する。

### 配信前に残っている検証と実装

- Cook 済み Graph DXIL の描画 PSO への接続、Custom HLSL、Fresnel・UV Scroll・Dissolve の描画サンプル。
- Function 定義の専用編集、Instance の公開パラメータ編集 UI、任意材質スロットへの Play 値の取り込み。
- 最終状態の SDK 再生成、配布および性能検証。


## 2026-12-11 — Graph 描画、スロット編集、Cooking

- Graph Pixel DXIL を不透明・透過・選択マスク・Shadow Map の PSO へ接続。Static Switch は DXIL を切り替え、Scalar／Color の Instance 値はフレーム別 GPU バッファで渡す。
- Pixel 用 Custom HLSL をインライン／外部ファイルから読み込み、依存変更時に再評価。独立した Material Function、複数出力、選択した値ノードの関数化、Instance の公開パラメータ編集、テンプレート、ノードプレビューを追加。
- C++／C# の動的材質に名前付きスロットと組み込み数値パラメータハンドルを追加。Play 停止時は選択したスロットの上書きを編集シーンへ保存し、Undo で戻せる。
- Fresnel、UV Scroll、Dissolve、ノイズ、World Aligned Graph の GPU 実行と、外部 HLSL／Function を含む Instance のローカル Cooking を確認。1.11.0 の配信停止を維持。
- 残件は Graph の型検証と一部の資源ピン、任意の Graph パラメータを扱うランタイム公開 API、DXR 側での Graph 評価、2.0.0 の SDK と長時間性能検証。

## 2026-12-11 — Graph の型、リソース、DXR

- Graph の型検証は未接続ノードと Static Switch の両分岐を含む。型宣言のない旧形式の関数は、入力から戻り値まで呼び出し時の型を検証する。Float2／Float3／Float4／Boolean 定数を Graph Editor に追加した。
- Texture2D／Sampler の公開パラメータを C++／C# API で取得・設定・リセットできるようにした。上書き値はスロットごとに保存され、Raster、Shadow Map、DXR から参照される。Sampler は Linear／Point と Repeat／Clamp の組み合わせを使用する。
- Custom HLSL は Pixel 本体に加え、DXR 用の `rayBody` または `raySource` を指定できる。Material Attributes は法線・AO・不透明度も合成し、Graph 出力の有効フラグを描画へ渡す。
- Debug x64、Managed ビルド、ローカルの Graph Cooking が成功した。Texture2D／Sampler のスロット上書き、Alpha Clip、Graph の Shadow Map／DXR を含む実行が、GPU 8 フレームで正常終了した。
- Material パラメータの Animation Studio 連携と、公開パラメータの詳細な公開設定は残件。SDK 構成と長時間の GPU 性能は未検証。配布停止を維持する。

## 2026-12-11 — Animation Studio と公開パラメータの詳細設定

- Animation Studio の Property Track に Material を追加。割り当て済みの材質スロットと永続パラメータ ID を記録し、数値・ベクトル・Color は補間、Boolean・Texture2D はステップで評価する。材質トラックを含む Clip は `.nxanim` v5 で保存し、旧 Clip も読み込める。
- 再生中の値は保存値から分離し、停止で解除する。同じパラメータへスクリプトが書き込んだ場合はスクリプトを優先する。Game の Time はゲーム時計、Studio プレビューの Time はプレビュー時刻を使う。
- 公開パラメータの型・既定値、表示名・参照名、グループ・表示順、推奨編集範囲・単位・説明、Parameters／Instance／スクリプトへの公開設定を追加。旧 ID は引き続き API で使える。Instance に残る互換性のない上書きを描画へ適用しない。
- Debug x64、Editor 全体テスト、テクスチャキーの依存を含むローカルパッケージテストが成功。実行テストではテクスチャアップロードと Cook 済み PSO の適用を確認し、GPU 8 フレームで正常終了した。


### 2026-12-31 Custom HLSL 外部ソースを開く

1. Content Browserで編集可能なMaterialを開く。Graphが無い場合は `Add Empty Graph` または `Convert Parameters to Graph`。
2. Graphキャンバス空白を右クリックし、検索パレットの Functions / `CustomHlsl` を追加する。Pinから空白へドラッグした場合は接続可能な候補が出る。
3. `Function Body` → `External HLSL` を有効にし、`Content Reference` をContent相対の実ファイル（例 `MaterialSamples/CustomMaterial.hlsl`）へ設定する。明示的な `project://` / `engine://`・登録済みAsset IDも、Compilerと同じルート解決で利用できる。
4. `HLSLを開く / Open HLSL` で保存先の実ファイルを既存外部エディタ起動機能から開く。DXR用の参照は `DXR HLSLを開く / Open DXR HLSL`。未設定、存在しない file、Content外、非.hlslの参照は無効化され理由をTooltipで表示する。Shaderの起動はGraph編集・Undo操作ではない。
5. A/B の名前と型、Output Type、Fallbackを設定し、OutputをBase Color、Emissive、Roughness等の対応する入力へ接続する。外部HLSLは生成するPixel関数へ挿入する本体（例 `return color * 2.0;`、Input A Name = color、A Type / Output Type = float3）。完全なShader entry/Root Signatureを置き換える機能ではない。Compilerは従来どおり本文非空/16KiB以内/各構文の制約を確認する。DXR専用参照・インライン本文と既存Fallbackはそのまま利用可能。

SourceCodeEditorはWindowsの関連付け、無い場合はWindowsのテキストエディタへの既存導線を使う。参照の解決はCompilerと共有し、Node表示中は500ms間隔、クリック時には再解決する。Graph保存形式・Material Function・Live Preview/Compileのしくみを変更しない。

### 2026-12-31 Custom HLSL 名前付き数値ポート（Material Graph）

従来のA/B入力を保持しながら、新規Custom HLSLノードおよび入力一覧を明示編集した既存ノードに、最大32個の名前付き数値入力を追加。入力一覧で名前、float/float2/float3/float4、↑↓で順序、追加・削除を変更する。名前変更はHLSL本文/外部ファイルを自動書換えしない。名前は予約語/組込み引数との衝突を防ぎ、無接続はゼロ。既存リンクは名前/順番ではなく永続IDに対応、削除操作のみそのポートとリンクを除去する。

```json
"customInputs": [
  {"id": 1, "name": "gain", "type": "float", "node": 10},
  {"id": 2, "name": "tint", "type": "float3", "node": 20},
  {"id": 3, "name": "offset", "type": "float2"}
]
```

例：Texture Sampleのサンプル結果RGBA（float4）はtint（float3）の先頭XYZとして渡せる。scalarを広い数値型へ拡張できる。狭いvectorから広いvectorへは明示的な変換を要求し、Texture2D/Sampler自体・Boolean・Attributesは数値入力ではない。旧A/Bでのみ通っていた拡張がある場合は既存グラフを自動変換せず、明示修正を求める。旧A/B形式を保存済みのマテリアルは入力一覧を編集するまでそのまま。新形式の引数順は配列順、永続idは一意の正整数であり、リンクはnode参照を持つ。混在した旧キー/新配列は拒否する。

RasterとDXRの既存生成経路で同じ署名・順序・型を使用。式/Function Body/External HLSL/rayBody/raySourceに対応。CPU評価は既存fallback。型不一致/重複名/予約語/循環/欠損リンク/上限は検証で拒否される。グラフの保存互換、Undo/Redo、複製、削除、Function抽出時のリンク走査に新配列を含める。コメント枠は共通NodeEditorのセッション中だけの表示補助で、Material Assetや生成HLSLに混ぜない。
