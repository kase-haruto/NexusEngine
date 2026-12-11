# NexusEngine — マテリアルシステムの再設計・機能拡張

## 1. 目的

NexusEngineの既存マテリアルシステムを調査し、Unreal EngineのMaterial Editor・Material Instance・Material Function、UnityのMaterial・Shader Graphを参考に、本格的なゲーム開発に対応できるマテリアルシステムへ再設計してください。

単なるマテリアルパラメータの追加ではなく、以下の機能を一貫したシステムとして統合してください。

- マテリアルアセットの管理
- ノードベースのマテリアル構築
- シェーダー生成・コンパイル
- マテリアルの継承・再利用
- World Aligned Texture
- PBRテクスチャ管理
- C++・C#からのマテリアル操作
- ランタイム中のマテリアル編集
- アニメーションシステムとの連携
- エンジン標準アセットの管理
- ゲーム配布時のアセット・シェーダー管理

UI・UXについては別途用意している `NexusEngine_MaterialEditor_Design.html` を参照してください。

本プロンプトでは、内部システムおよび機能の実装を対象とします。

---

## 2. 実装前の既存システム調査

実装を開始する前に、現在のNexusEngineのコードベースを調査してください。

### 調査対象

- Material関連クラス
- Material Assetの保存・読み込み
- Asset Registry・Asset Manager
- Mesh Renderer
- Model・SubMesh・Material Slot
- PBRシェーダー
- Shader Compiler
- Root Signature
- Pipeline State Object
- Descriptor Heap
- CBV・SRV・Sampler管理
- Mesh Shader
- スキニング描画
- RayTracing・RayQuery
- Shadow Map
- HDR・Tone Mapping
- EditorとRuntime間の通信
- C++・C#のバインディング
- Nexus.Managed
- アニメーションスタジオ
- Keyframe Animation・Curve Editor
- Undo/Redo
- アセットのビルド・配布処理
- 既存のノードエディタ基盤
- 現在のBlockoutおよびWorld Aligned Textureの実装

既存の設計で再利用可能なものは再利用してください。

調査せずに新しいクラスや管理システムを追加し、既存システムと二重管理になることは禁止します。

また、既存実装の問題点、変更が必要な箇所、再利用可能な機能、互換性への影響を整理したうえで実装を進めてください。

---

## 3. マテリアルシステムの基本アーキテクチャ

マテリアルアセットとして、以下の3種類を実装してください。

### 3.1 Standard Material

ノードグラフを作成せず、定義済みのシェーダーやテンプレートを使用してマテリアルを作成できる形式です。

一般的なPBRマテリアルやBlockoutマテリアルの作成に使用します。

### 3.2 Graph Material

ノードグラフからマテリアルの処理を構築し、HLSLを生成してコンパイルする形式です。

独自のシェーダー表現、Material Function、Custom HLSLなどに対応してください。

### 3.3 Material Instance

Standard MaterialまたはGraph Materialを親として参照し、公開されたパラメータのみ上書きする形式です。

親マテリアルのシェーダー構造を共有します。

Instanceごとに不要なシェーダーコンパイルやPSO生成を行わないでください。

### 3.4 Runtime Material

Standard Material、Graph Material、Material Instanceは、レンダラー側では可能な限り共通のランタイム表現に解決してください。

概念的には以下の構成を想定しています。

```text
Standard Material ──┐
                    │
Graph Material ─────┼── Material Resolver
                    │          │
Material Instance ──┘          ▼
                        Runtime Material
                               │
                   ┌───────────┼───────────┐
                   ▼           ▼           ▼
              Shader Cache  Parameters  Render State
                   │           │           │
                   └───────────┼───────────┘
                               ▼
                            Renderer
```

クラス名や実際の構造は既存のアーキテクチャに合わせてください。

アセットデータ、編集用データ、GPUリソース、ランタイムデータの責務を明確に分離してください。

---

## 4. Standard Material

Standard Materialでは、一般的なPBRマテリアルを作成するための機能を提供してください。

### Material Settings

- Material Template
- Material Domain
- Surface Type
- Shading Model
- Two Sided
- 対応する描画設定

### Surface Inputs

- Base Color
- Base Color Texture
- Metallic
- Metallic Texture
- Roughness
- Roughness Texture
- Normal Map
- Normal Strength
- Ambient Occlusion
- Occlusion Strength
- Emissive Color
- Emissive Texture
- Emissive Intensity
- Opacity
- Opacity Texture
- Alpha Cutoff

### Texture Mapping

- Projection Mode
- Tiling
- Offset
- Rotation
- World Tile Size
- Projection Blend Sharpness

各テクスチャが未設定の場合にも正常に描画できるデフォルト値・フォールバックリソースを用意してください。

Normal Map、Metallic、Roughness、Ambient Occlusionなどのデータテクスチャと、Base Colorなどのカラーテクスチャを適切な色空間で扱ってください。

既存のglTFやモデルインポート時のマテリアル設定も維持してください。

---

## 5. Material Type・描画設定の責務分離

以下の概念を混同しない設計にしてください。

| 設定 | 意味 |
|---|---|
| Material Type | アセットの構造 |
| Material Template | 初期設定・生成元 |
| Material Domain | マテリアルの適用対象 |
| Surface Type | 不透明・透明などの描画方式 |
| Shading Model | ライティングの計算方式 |
| Projection Mode | テクスチャ座標の生成方式 |

### Material Type

- Standard
- Graph
- Instance

### Material Domain

- Surface

将来的な拡張対象：

- Decal
- Post Process

今回はSurfaceを実装対象とし、DecalおよびPost Processを追加可能な構造を用意してください。

デカール描画システム自体は今回の実装対象外です。

未対応のDomainを使用可能として扱わないでください。

### Surface Type

- Opaque
- Masked
- Transparent

既存のレンダリングパイプラインとの整合性を調査してください。

未対応の描画方式については、必要な実装範囲と制約を明確にしてください。

### Shading Model

- Lit / PBR
- Unlit

将来的にToon、Clear Coat、Subsurfaceなどを追加できる拡張性を確保してください。

ただし、今回これらの追加Shading Modelを実装する必要はありません。

---

## 6. World Aligned Texture・座標投影システム

現在のBlockoutマテリアルにおける、オブジェクトのスケール変更によるテクスチャの引き伸ばし問題を解決してください。

Blockout専用の特殊処理としてではなく、すべてのマテリアルで再利用可能なテクスチャ投影機能として実装してください。

### 6.1 Projection Mode

以下の3種類に対応してください。

#### Mesh UV

メッシュが保持しているUV座標を使用します。

Tiling、Offset、Rotationによる調整を可能にしてください。

#### World Aligned

ワールド空間の座標を基にテクスチャを投影します。

オブジェクトのスケールを変更しても、ワールド空間におけるテクスチャの密度を維持してください。

#### Object Aligned

オブジェクトの移動・回転に追従する座標を基に投影します。

オブジェクトのスケールに対してテクスチャ密度をどのように維持するかを明確に定義してください。

Mesh UV、World Aligned、Object Alignedを別々の機能として扱ってください。

`World Tile Size == 0` のような特殊値で投影方式を切り替える設計は廃止してください。

### 6.2 Triplanar Mapping

World Aligned Textureでは、必要に応じてTriplanar Mappingを使用してください。

- X方向の投影
- Y方向の投影
- Z方向の投影
- 法線に基づくブレンドウェイト
- ブレンドウェイトの正規化
- Blend Sharpness
- 各方向の投影座標
- Texture Wrap
- Mipmap・Texture Filtering

投影方向の切り替えによって不自然な境界が発生しないようにしてください。

### 6.3 World Aligned Normal

Normal Mapについては、Base Colorと同じようにRGB値を単純にブレンドするだけではなく、各投影方向の法線を共通の座標空間に変換したうえで適切に合成してください。

以下を考慮してください。

- Tangent Space
- World Space
- 法線の変換
- 非一様スケール
- 負のスケール
- 正規化
- 投影方向ごとの座標系
- 既存PBRライティングとの整合性

### 6.4 World Tile Size

World Tile Sizeはワールド空間でのテクスチャ1周期分の大きさとして扱ってください。

エンジン内のワールド単位とメートル表記の整合性を確認してください。

ゼロ除算や不正な負数などを適切に処理してください。

### 6.5 動作確認

最低限、以下の条件で確認してください。

- Scale 1
- Scale 2
- Scale 10
- Scale 50
- 非一様スケール
- オブジェクトの回転
- オブジェクトの移動
- 隣接する複数のメッシュ
- Cube
- Plane
- Sphere
- 任意のインポートモデル

World Aligned Textureでは、オブジェクトの拡大に応じてテクスチャの繰り返し数が増加し、ワールド空間における密度が維持されることを確認してください。

---

## 7. Graph Material

Graph Materialは、ノードと接続情報を基にマテリアルの処理を構築する仕組みとしてください。

ノードの画面上の表示と、シェーダー生成に必要なデータ構造を分離してください。

### 7.1 グラフデータ

以下の情報を管理してください。

- Graph ID
- Node ID
- Node Type
- Pin ID
- Pin Type
- Input Pin
- Output Pin
- Connection
- Node Properties
- Parameter Reference
- Material Output
- Function Reference
- Graph Version
- Editor Metadata

Node IDやPin IDは永続的な識別子として管理してください。

ノードの並び順や表示名を変更しただけで参照が壊れないようにしてください。

### 7.2 グラフ検証

以下を検証してください。

- 型の不一致
- 不正な接続
- 循環参照
- 存在しないノード
- 存在しないピン
- 必須入力の不足
- 存在しないアセット参照
- Material Functionの循環参照
- シェーダーステージの不一致
- 不正なCustom HLSL
- 未対応のレンダリング機能

検証結果にはNode IDやPin IDを含め、問題箇所を特定できるようにしてください。

### 7.3 グラフ評価

Material Outputから依存関係を解析し、必要なノードのみを処理してください。

可能な範囲で以下を行ってください。

- トポロジカルソート
- 未使用ノードの除外
- 重複する式の再利用
- 定数畳み込み
- 不要な処理の削減
- シェーダーステージに応じたコード生成

エディタ上のノード位置やコメントの変更によって、シェーダーの再生成が発生しないようにしてください。

---

## 8. ノードの種類

以下のノードを段階的に実装してください。

### Constant

- Float
- Float2
- Float3
- Float4
- Color
- Boolean

### Parameter

- Scalar Parameter
- Vector2 Parameter
- Vector3 Parameter
- Vector4 Parameter
- Color Parameter
- Texture Parameter
- Boolean Parameter

### Math

- Add
- Subtract
- Multiply
- Divide
- Power
- Abs
- Min
- Max

### Interpolation

- Lerp
- Clamp
- Saturate
- Smoothstep

### Vector

- Dot
- Cross
- Normalize
- Length
- Distance

### Trigonometry

- Sin
- Cos
- Tan

### Texture

- Texture Object
- Texture Sample
- Texture Coordinate
- Sampler

### Mapping

- Tiling and Offset
- Panner
- World Aligned Texture
- World Aligned Normal

### Geometry

- World Position
- Local Position
- Object Position
- World Normal
- Vertex Color

### Camera

- Camera Position
- View Direction
- Fresnel

### Time

- Time

### Noise

- Simple Noise
- Gradient Noise
- Voronoi

### Utility

- Split
- Combine
- Swizzle
- One Minus
- Reroute

### Logic

- Comparison
- Branch
- Static Switch

### Material

- Make Material Attributes
- Break Material Attributes
- Blend Material Attributes

### Function

- Function Input
- Function Output
- Material Function Call

### Advanced

- Custom HLSL

ノードを追加するたびに巨大なswitch文や個別の特例処理を追加する構造は避け、ノード登録・型定義・検証・コード生成を拡張しやすい構造にしてください。

各ノードの対応するシェーダーステージを明確にしてください。

実際に動作しないダミーノードを実装済みとして登録しないでください。

---

## 9. 型システム

Material Graphのデータ型として、以下を定義してください。

- Float
- Float2
- Float3
- Float4
- Boolean
- Texture2D
- Sampler
- Material Attributes

ColorやNormalなどの意味的な情報については、実際のデータ型と区別して管理できる構造にしてください。

### 9.1 型変換

安全な型変換のみ自動化してください。

例：

```text
Float → Float2 : 許可
Float → Float3 : 許可
Float → Float4 : 許可

Float4 → Float3 : 明示的な変換が必要
Float3 → Float  : 明示的な変換が必要

Texture2D → Float3 : 直接接続不可
```

FloatからVectorへの変換は同一値を各成分に展開します。

暗黙の切り捨てや、意味が不明確な型変換は禁止してください。

Texture ObjectとTexture Sampleの出力値は明確に区別してください。

---

## 10. Material Output

Material Outputはマテリアルの最終的な出力を表すノードです。

以下に対応する構造としてください。

- Base Color
- Metallic
- Roughness
- Normal
- Emissive
- Ambient Occlusion
- Opacity
- Opacity Mask
- Material Attributes

将来的にWorld Position Offsetなどの頂点処理を追加できる構造を用意してください。

Material Domain、Surface Type、Shading Modelによって利用可能な出力を制御してください。

設定変更によって使用できなくなったピンの接続情報は、不必要に削除せず保持してください。

未接続の入力には適切なデフォルト値を使用してください。

Material Attributesによる一括入力と個別属性入力を同時に使用する場合の優先順位も明確に定義してください。

---

## 11. 公開パラメータシステム

Graph Materialのパラメータを、Material InstanceやC++・C#から操作できるようにしてください。

### パラメータ情報

- Parameter ID
- Display Name
- Reference Name
- Parameter Type
- Default Value
- Group
- Display Order
- Minimum
- Maximum
- Unit
- Description
- Expose to Parameters
- Expose to Material Instance
- Accessible from Script

内部の参照は永続的なParameter IDを基準としてください。

表示名の変更だけで参照が壊れないようにしてください。

Reference Nameの重複は禁止し、変更時のスクリプトへの影響も考慮してください。

同一パラメータを複数のノードから参照できるようにしてください。

ParametersモードとGraphモードで同じ値を二重管理しないでください。

数値のMin/Maxについては、編集時の推奨範囲と実際の値の制約を必要に応じて区別してください。

---

## 12. Standard MaterialからGraph Materialへの変換

Standard Materialを必要に応じてGraph Materialへ変換できるようにしてください。

### Convert in Place

- 現在のアセットIDを維持する
- 既存の参照関係を維持する
- テクスチャ設定を維持する
- 公開パラメータのIDを可能な限り維持する
- Material Instanceとの互換性を維持する
- 描画設定を維持する

### Create Graph Copy

- 元のStandard Materialを維持する
- 新しいGraph Materialを作成する
- 新しいアセットIDを割り当てる
- 元のマテリアルと等価なグラフを生成する

変換前後で可能な限り同等の描画結果を維持してください。

変換できない設定が存在する場合は、黙って設定を破棄せず理由を通知してください。

変換処理は失敗時に元のデータを維持できるようにしてください。

GraphからStandardへの逆変換は今回の必須要件としません。

---

## 13. Material Instance

Material Instanceは、親マテリアルの構造・シェーダー・公開パラメータ定義を継承するアセットとしてください。

### 13.1 継承

親として指定可能：

- Standard Material
- Graph Material

親として指定不可：

- Material Instance

今回の実装では単階層の継承とし、多段階継承には対応しません。

### 13.2 Override

各パラメータについて以下を管理してください。

- Parameter ID
- Override Enabled
- Override Value

Overrideが無効な場合は親の値を使用してください。

Overrideが有効な場合はInstance独自の値を使用してください。

### 13.3 親マテリアルの変更

親マテリアルが更新された場合にも、互換性のあるOverrideを維持してください。

以下を考慮してください。

- パラメータ追加
- パラメータ削除
- 表示名変更
- Reference Name変更
- 型変更
- 親マテリアル変更

削除されたパラメータや型不一致となったOverrideを誤って別のパラメータに適用しないでください。

### 13.4 シェーダー共有

通常のパラメータ変更によってシェーダーを再コンパイルしないでください。

Static Switchなどシェーダーバリアントに影響する変更についてのみ、必要なコンパイル済みバリアントを取得または生成してください。

### 13.5 Details Panel連携

Details Panelから直接編集できるマテリアルはMaterial Instanceのみとしてください。

共有されているInstanceアセットを編集した場合には、参照しているすべてのオブジェクトに影響することを考慮してください。

特定のオブジェクトのみ変更する場合には、独立したInstanceを作成・割り当てできる機能を提供してください。

---

## 14. Material Function

複数のノードを再利用可能なMaterial Functionとして管理してください。

### 機能要件

- 独立したMaterial Function Asset
- 任意の入力ピン
- 任意の出力ピン
- 型定義
- デフォルト値
- 複数出力
- 他のGraph Materialからの参照
- Material Functionからの関数参照
- 依存関係管理
- 循環参照の検出
- 関数更新時の依存マテリアル更新

### 14.1 選択ノードの関数化

Graph内の複数ノードを選択し、Material Functionへ変換できるようにしてください。

以下を実行してください。

1. 選択範囲の内部接続を取得する。
2. 外部との入力接続を取得する。
3. 外部への出力接続を取得する。
4. 必要なFunction Inputを生成する。
5. 必要なFunction Outputを生成する。
6. 新しいMaterial Functionを作成する。
7. 元のノード群をFunction Callへ置き換える。
8. 既存の外部接続を復元する。
9. 変換前後の処理が等価であることを確認する。

関数化処理はUndo/Redoや失敗時の復旧を考慮してください。

### 14.2 エンジン標準関数

World Aligned TextureやWorld Aligned Normalなどの共通処理を、組み込み関数または標準Material Functionとして再利用可能にしてください。

同じ処理を各マテリアルに重複実装しないでください。

---

## 15. HLSL生成・シェーダーコンパイル

Graph MaterialからHLSLを生成し、既存のDirectX 12レンダリングシステムと統合してください。

### コンパイルフロー

```text
Material Graph
    ↓
Graph Validation
    ↓
Dependency Analysis
    ↓
Type Resolution
    ↓
Intermediate Representation
    ↓
HLSL Generation
    ↓
Shader Compilation
    ↓
Shader Cache
    ↓
Pipeline State
    ↓
Runtime Material
```

中間表現の具体的な構造は既存コードを調査したうえで決定してください。

Graph MaterialごとにPBRライティングや描画パイプライン全体を重複生成するのではなく、既存の共通シェーダーコードへマテリアル評価処理を統合してください。

### 15.1 自動・手動コンパイル

以下の両方に対応してください。

- Auto Compile
- Manual Compile

連続したノード編集によって大量のコンパイル処理が発生しないように、デバウンスやコンパイル要求の統合を検討してください。

### 15.2 非同期コンパイル

コンパイル処理によってエディタのUIスレッドやゲームのメインループが長時間停止しないようにしてください。

- コンパイルジョブ管理
- 非同期実行
- 編集リビジョン管理
- 古いコンパイル要求の無効化
- コンパイル結果の安全な反映
- スレッドセーフなリソース管理

古いコンパイル結果が新しい編集内容を上書きすることを防いでください。

### 15.3 コンパイル失敗

コンパイル失敗時には以下を行ってください。

- エラー情報を取得
- 問題のノードを特定
- エラー行を特定
- 最後に正常だったシェーダーを維持
- 無効なPSOの使用を禁止
- 不正なマテリアルのシーンへの適用を禁止

正常なコンパイル結果が一度も存在しない場合は、フォールバックマテリアルを使用してください。

### 15.4 再コンパイルの判定

原則として以下では再コンパイルを行わないでください。

- Base Colorの変更
- Metallicの変更
- Roughnessの変更
- Emissive Intensityの変更
- Tile Sizeの変更
- 実行時定数の変更
- 互換性のあるテクスチャへの変更
- ノード位置変更
- コメント変更
- パラメータ表示名変更

以下では必要に応じて再コンパイルまたはPSO更新を行ってください。

- グラフ構造変更
- ピン接続変更
- パラメータレイアウト変更
- Custom HLSL変更
- Material Function変更
- Static Switch変更
- シェーダー依存ファイル変更
- 描画設定変更
- レンダリングバリアント変更

シェーダーの再コンパイルとPSOの再生成を同一の処理として扱わず、変更内容に応じて必要な処理のみ行ってください。

---

## 16. Shader Cache・Pipeline State管理

コンパイル済みシェーダーを再利用できるキャッシュシステムを整備してください。

キャッシュキーには必要に応じて以下を含めてください。

- グラフの構造
- 生成HLSL
- Material Functionの依存関係
- 外部HLSLファイル
- 共通シェーダーファイル
- コンパイルオプション
- Shader Model
- Entry Point
- Shader Stage
- Static Parameters
- レンダリングバリアント
- キャッシュ形式のバージョン

PSOのキャッシュキーにはシェーダーに加え、Root Signature、Render Target Format、Depth Format、Blend Stateなど必要な描画状態を含めてください。

編集用メタデータの変更によってキャッシュが無効化されないようにしてください。

GPUが使用中のシェーダー関連リソースやDescriptor、PSOなどを安全に更新・破棄してください。

既存のFence・Command Queue・GPUリソース寿命管理と統合してください。

---

## 17. Custom HLSL

Graph Material内にCustom HLSLノードを実装してください。

### 対応機能

- エディタ内のHLSL記述
- 外部 `.hlsl` ファイル参照
- 任意の入力名
- 入力型
- 出力型
- 関数名
- コンパイルエラー取得
- 対応シェーダーステージの指定
- 生成HLSLの閲覧・取得

Custom HLSLは既存のレンダリングシステム全体を書き換えるものではなく、定義された入出力を持つ処理ブロックとして扱ってください。

外部HLSLの変更を検出し、依存するマテリアルを適切に再コンパイルしてください。

プロジェクトの相対パスやアセット参照を使用し、開発者固有の絶対パスに依存しないようにしてください。

利用可能なエンジン側の変数、テクスチャ、サンプラー、共通関数を明確に定義してください。

未定義のリソースバインディングや未対応のシェーダーステージが使用された場合は適切に検証してください。

---

## 18. Material Attributes・マテリアルブレンド

複数のマテリアル属性をまとめて扱うMaterial Attributes型を実装してください。

### 属性

- Base Color
- Metallic
- Roughness
- Normal
- Emissive
- Ambient Occlusion
- Opacity

### 対応ノード

- Make Material Attributes
- Break Material Attributes
- Blend Material Attributes

以下のような処理を構築できるようにしてください。

```text
Rock Material Attributes ──┐
                           ├─ Blend Material ── Material Output
Moss Material Attributes ──┤
                           │
Blend Mask ────────────────┘
```

利用例：

- 岩と苔のブレンド
- 金属と錆のブレンド
- 地面と雪のブレンド
- 頂点カラーを使用したマテリアル合成
- ワールド法線によるマスク生成
- ノイズを使用したブレンド

法線については座標系の統一、適切な合成、正規化を行ってください。

Material Attributesのブレンドと、複数の物理的なBSDFレイヤーを積層する処理は区別してください。

今回の実装はGraph内での属性ブレンドを対象とし、専用レイヤースタックシステムは実装しません。

---

## 19. PBRテクスチャ管理

### 19.1 PBR Texture Set

複数のPBRテクスチャをまとめてマテリアルに割り当てる機能を実装してください。

対象：

- Base Color
- Albedo
- Diffuse
- Normal
- Metallic
- Roughness
- Ambient Occlusion
- Emissive
- Opacity
- ORM
- Metallic Roughness

ファイル名や既存のアセットメタデータから用途を推定してください。

自動判定できない場合は誤った用途を確定せず、ユーザーが選択できる情報を返してください。

割り当て処理はUndo/Redoに対応してください。

### 19.2 チャンネルマッピング

RGBA各チャンネルを任意のマテリアル属性に使用できるようにしてください。

代表的なORMプリセット：

```text
R : Ambient Occlusion
G : Roughness
B : Metallic
A : Unused
```

glTFのMetallic Roughnessなど、既存モデルのチャンネル定義も維持してください。

テクスチャのチャンネル設定を変更しても、元の画像データ自体を書き換えないでください。

### 19.3 Color Space

用途に応じて適切に処理してください。

一般的な初期設定：

- Base Color：sRGB
- Emissive Color Texture：sRGB
- Normal：Linear
- Roughness：Linear
- Metallic：Linear
- Ambient Occlusion：Linear
- ORM：Linear

同一テクスチャが異なる用途から参照される場合も考慮し、共有アセットのインポート設定を意図せず破壊しないでください。

### 19.4 Normal Map

DirectX形式とOpenGL形式のNormal Mapの違いを考慮してください。

必要に応じてYチャンネルの反転を設定できる構造にしてください。

---

## 20. Material Template

マテリアルの初期設定やグラフをテンプレートとして登録・再利用できるようにしてください。

### エンジン標準テンプレート

- Standard PBR
- Blockout
- Unlit
- Emissive
- Transparent

未対応の描画機能を必要とするテンプレートは利用可能として扱わないでください。

### ユーザー定義テンプレート

- Standard Materialから登録
- Graph Materialから登録
- テンプレート名
- 説明
- カテゴリ
- 初期パラメータ
- テクスチャ参照
- グラフデータ
- 描画設定

テンプレートから作成したマテリアルには新しいアセットIDを割り当ててください。

テンプレートは新規作成のための初期データとして扱い、Material Instanceの継承とは区別してください。

---

## 21. エンジン標準アセット・Blockout

現在の開発用テクスチャは以下のディレクトリに存在します。

`assets/textures/Develop`

これらをエンジン管理の標準アセットとして扱ってください。

### Engine Content

- 読み取り専用
- プロジェクトから参照可能
- Content Browserで表示切り替え可能
- プロジェクトへの複製が可能
- Material Instanceの親として参照可能

### Project Content

- ユーザーによる編集可能
- 独自マテリアルの保存
- 独自Material Functionの保存
- 独自テンプレートの保存

### 標準マテリアル

- M_Default
- M_Blockout
- M_Unlit

### 標準Material Function

- MF_WorldAlignedTexture
- MF_WorldAlignedNormal

BlockoutマテリアルはWorld Aligned Textureを使用することを基本としてください。

Blockout用のテクスチャ、色、Tile Size、RoughnessなどをMaterial Instanceから変更可能にしてください。

ゲームプロジェクトを作成するたびにエンジン標準アセットをプロジェクト内へ重複コピーしないでください。

エンジンのバージョン更新後も参照が維持されるよう、標準アセットの永続IDを管理してください。

### 配布時の扱い

エンジン開発環境には標準開発アセットを含めてください。

完成したゲームのビルドには、実際に依存している標準アセットのみ含めてください。

開発用テクスチャという理由だけで、実際にゲームから参照されているアセットを強制的に除外しないでください。

---

## 22. Dynamic Material Instance

ゲーム実行中に、オブジェクト単位でマテリアルパラメータを変更できる仕組みを実装してください。

Dynamic Material Instanceは永続化される4種類目のマテリアルアセットではなく、ランタイム専用のインスタンスとして扱ってください。

### 主な用途

- ダメージ時の発光
- キャラクターの色変更
- ディゾルブ
- バリアの強度変更
- 透明度変更
- エフェクトのパラメータ制御
- アニメーションによるマテリアル変化

### 要件

- Standard Materialから生成可能
- Graph Materialから生成可能
- Material Instanceから生成可能
- 元のマテリアルアセットを変更しない
- 他のオブジェクトに変更が影響しない
- 親シェーダーを共有する
- 通常の値変更でシェーダー再コンパイルを行わない
- 不要になったリソースを安全に解放する
- 既存のマテリアルへ復元可能

エンティティ、コンポーネント、マテリアルスロットとの関連付けを明確にしてください。

マテリアルを差し替えた場合やエンティティが破棄された場合のハンドル寿命も考慮してください。

---

## 23. C++・C# API

C++とC#からマテリアルを操作できるAPIを提供してください。

可能な限り両言語で同じ命名・操作感になるようにしてください。

以下はAPIの使用イメージです。

既存のNexusEngineのクラス構造やNexus.Managedのバインディングに合わせて調整してください。

### C# API例

```csharp
var material = renderer.CreateDynamicMaterial(0);

material.SetFloat("Roughness", 0.5f);
material.SetFloat("DamageEmission", 5.0f);

material.SetColor(
    "BaseColor",
    new Vector4(1.0f, 0.0f, 0.0f, 1.0f)
);
```

### C++ API例

```cpp
auto material = renderer.CreateDynamicMaterial(0);

material.SetFloat("Roughness", 0.5f);
material.SetFloat("DamageEmission", 5.0f);

material.SetColor(
    "BaseColor",
    Vector4{1.0f, 0.0f, 0.0f, 1.0f}
);
```

### 提供する機能

- CreateDynamicMaterial
- GetMaterial
- SetMaterial
- ResetMaterial
- HasParameter
- GetParameterType
- GetParameterHandle
- SetFloat
- GetFloat
- SetVector2
- SetVector3
- SetVector4
- SetColor
- SetBool
- SetTexture
- ResetParameter
- TryGetParameter
- TrySetParameter

毎フレーム文字列検索を行うことを避けるため、Parameter Handleによる高速なアクセス方法を提供してください。

型不一致、存在しないパラメータ、無効なハンドル、存在しないマテリアルスロットを安全に処理してください。

C#側では既存の対象フレームワークとの互換性を維持してください。

今回の実装に必要のない.NETバージョン変更を行わないでください。

C++・C#の公開APIにはコメントと使用例を用意してください。

---

## 24. アニメーションシステムとの連携

既存のアニメーションスタジオ、Keyframe Animation、Curve Editorからマテリアルパラメータを操作できるようにしてください。

専用のマテリアルアニメーションエディタは新設せず、既存システムを拡張してください。

### 対象パラメータ

- Float
- Float2
- Float3
- Float4
- Color
- Boolean
- Texture Reference

Float、Vector、Colorは補間可能にしてください。

BooleanやTexture Referenceなどの離散的な値はステップ切り替えとして扱ってください。

### トラックの識別情報

- Target Entity
- Target Component
- Material Slot
- Parameter ID
- Parameter Type

マテリアルアセット自体をアニメーションによって直接変更しないでください。

個別のランタイムマテリアルを操作してください。

アニメーションとスクリプトが同じパラメータを更新する場合の優先順位や更新順序も定義してください。

Timeノードについては、ゲーム時間とプレビュー時間を区別できる構造にしてください。

ゲームの一時停止や時間制御との整合性も考慮してください。

---

## 25. Editor・Runtime間の連携

現在のNexusEngineのEditorとGame Runtimeの構造に合わせて実装してください。

編集状態を以下のように明確に区別してください。

- Saved Material：ファイルに保存済み
- Editing Material：現在編集中
- Applied Material：シーンへ適用済み
- Compiled Material：正常にコンパイル済み
- Runtime Material：ゲーム実行中に使用

### Live Preview

編集中の内容をプレビューへ反映します。

### Apply

正常な編集結果をシーン内の使用オブジェクトへ反映します。

### Auto Apply

有効な場合、正常な編集結果を自動でシーンへ反映します。

### Save

編集内容を永続化し、正常な変更を適用します。

### Auto Compile

必要な変更に応じて自動コンパイルを実行します。

Live Preview、Auto Apply、Auto Compileは独立した機能として管理してください。

コンパイル失敗中は、編集データの保存と有効な描画データの適用を区別してください。

---

## 26. ランタイム中のマテリアル編集

ゲーム実行中にも、マテリアルパラメータを編集できるようにしてください。

ゲーム停止時に、実行中に行った編集を項目ごとに保持・破棄できるようにしてください。

### 変更の発生元

以下を区別してください。

- Editorからの変更
- C++スクリプトからの変更
- C#スクリプトからの変更
- Animationからの変更
- Timeノードなどによる変化

保持対象はユーザーがEditorから意図的に変更した項目を基本とします。

ゲームスクリプトによるダメージ演出や、一時的なアニメーション結果を自動的に保存しないでください。

### 変更情報

- Target Asset ID
- Target Entity ID
- Material Slot
- Parameter ID
- Before Value
- After Value
- Change Source
- Revision

保持対象がアセットなのか、特定オブジェクトへのマテリアル割り当てなのかを明確にしてください。

ランタイム専用インスタンスの変更を永続化する場合は、必要に応じてMaterial Instanceの作成や割り当て変更を行う仕組みを用意してください。

編集前の状態への復元、通信失敗、ランタイム終了、対象エンティティの破棄も考慮してください。

---

## 27. Material Previewシステム

UIとは独立したマテリアル検証専用のレンダリングシステムを用意してください。

### Preview Mesh

- Sphere
- Cube
- Plane
- Cylinder
- 任意のモデルアセット

### Preview Settings

- Camera Position
- Camera Rotation
- Zoom
- Object Position
- Object Rotation
- Object Scale
- Light Direction
- Light Intensity
- Exposure
- 利用可能な環境光
- Preview Time
- Playback Speed

プレビュー設定はマテリアルアセット自体の設定とは分離してください。

可能な限り実際のゲームと同じマテリアル評価・PBRライティング処理を使用してください。

プレビュー専用の簡易シェーダーによって、実際のゲームと異なるマテリアル表現になることを避けてください。

現時点で未実装のIBLなどを、実装済みであるかのように扱わないでください。

### 27.1 Debug View

以下のデバッグ表示に対応してください。

- Lit
- Base Color
- World Normal
- Roughness
- Metallic
- Ambient Occlusion
- UV Checker

### 27.2 Comparison Preview

保存済みマテリアルと編集中マテリアルを比較できるようにしてください。

比較時には以下の条件を共通化してください。

- モデル
- カメラ
- ライティング
- Transform
- Exposure
- Preview Time

マテリアル以外の条件差によって比較結果が変わらないようにしてください。

### 27.3 Node Preview

必要なノードのみ手動でプレビューを有効化できる仕組みを実装してください。

すべてのノードを常時レンダリングしないでください。

画面外や非表示のプレビュー、変更されていないノードに対する不要な更新を抑制してください。

---

## 28. アセット保存・バージョン管理

Standard MaterialとGraph Materialは同一の拡張子を使用してください。

Instance、Function、Templateは必要に応じて別拡張子を使用してください。

拡張子の具体的な名称は既存のNexusEngineのアセット命名規則を調査したうえで決定してください。

### 保存内容

- Schema Version
- Asset ID
- Material Type
- Material Domain
- Surface Type
- Shading Model
- Parameter Definitions
- Parameter Values
- Texture References
- Graph Data
- Function References
- Parent Material ID
- Override Values
- External HLSL References
- Editor Metadata

必要な項目のみを各アセット種別で保存してください。

編集用データと生成キャッシュは分離してください。

### 編集用アセット

- Gitで差分を確認しやすい形式
- 永続的なアセットID
- 安定したシリアライズ順序
- バージョン管理
- マイグレーション対応

### キャッシュ

- Generated HLSL
- Compiled Shader
- Pipeline State関連キャッシュ
- Material Thumbnail

再生成可能なキャッシュを編集用アセットの正本として扱わないでください。

既存のアセット形式を変更する場合には、旧形式の読み込みや安全な変換を提供してください。

既存プロジェクトを読み込めなくする変更は避けてください。

---

## 29. Content Browser・アセット連携

既存のAsset ManagerとContent Browserに以下の処理を統合してください。

- Standard Material作成
- Graph Material作成
- Material Instance作成
- Material Function作成
- Material Template登録
- アセット複製
- 名前変更
- 移動
- 削除
- 参照検索
- サムネイル生成
- 依存関係取得

マテリアル専用の独立したアセット管理システムを作成しないでください。

### ドラッグ＆ドロップ時の処理

| アセット | 対象 | 処理 |
|---|---|---|
| Material | Mesh Renderer | マテリアル割り当て |
| Material | Material Slot | 指定スロットに割り当て |
| Texture | Material Parameter | テクスチャ参照設定 |
| Texture | Graph | Texture Sample生成 |
| Material Function | Graph | Function Call生成 |
| Model | Preview | プレビューモデル変更 |
| Material | Instance | 親マテリアル設定 |

Scene Viewportからマテリアルを割り当てる場合は、複数サブメッシュを持つモデルのMaterial Slotを特定できる構造にしてください。

対象スロットを確実に特定できない場合には、誤ったスロットへ自動的に適用しないでください。

---

## 30. Undo/Redo・編集トランザクション

既存のUndo/Redoシステムと統合してください。

対応対象：

- パラメータ変更
- テクスチャ変更
- ノード追加・削除
- ノード接続・切断
- Material Function化
- Graphへの変換
- マテリアル割り当て
- Instance Override変更
- 親マテリアル変更
- PBR Texture Setの一括割り当て

スライダーのドラッグ中に発生する大量の変更を、必要に応じて1つの編集トランザクションとして扱ってください。

Undo/Redo後は、変更内容に応じて必要なコンパイル、プレビュー更新、シーン更新を実行してください。

---

## 31. デバッグ・診断機能

以下の情報を取得できるようにしてください。

- Material ID
- Material Type
- Shader ID
- Shader Stage
- Shader Model
- Compile Status
- Compile Time
- Shader Cache Hit / Miss
- Texture Resource Count
- Sampler Count
- Shader Variant Count
- Graph Validation Result
- Material Function Dependency
- Generated HLSL
- Compiler Diagnostics

シェーダー命令数など、コンパイラから取得可能な情報は必要に応じて取得してください。

取得できない情報について、固定値や推測値を実際の統計として表示しないでください。

エラー情報には関連するノードやアセットを特定するための情報を含めてください。

---

## 32. パフォーマンス・GPUリソース管理

以下を重点的に確認してください。

- Material Instance間のシェーダー共有
- PSOの再利用
- Shader Cache
- Texture Resourceの共有
- Descriptorの再利用
- Constant Bufferの更新
- パラメータのDirty管理
- 不要なリソース生成の防止
- 不要な再コンパイルの防止
- ノードプレビューの更新頻度
- サムネイルのキャッシュ
- GPUリソースの安全な破棄
- スレッドセーフなアセット更新
- Dynamic Material Instanceの寿命管理

マテリアルパラメータを変更するたびにGPUリソース全体を再生成しないでください。

DirectX 12のResource State、Descriptor Lifetime、Fence、複数フレームのGPU実行を考慮してください。

既存の描画方式との整合性を確認してください。

特に以下の描画経路で問題が発生しないようにしてください。

- 通常メッシュ描画
- スキニング描画
- Mesh Shader
- Shadow Map
- RayQueryによる影
- RayTracing関連処理
- HDR・Tone Mapping

Masked Materialの影やRayQueryとの整合性も確認してください。

未対応の描画経路がある場合は、その制約を明確にし、不正な結果を正常動作として扱わないでください。

---

## 33. ゲームビルド・配布

完成したゲームには、実行に必要なデータのみ含めてください。

### 配布対象

- 使用されているMaterial Asset
- Material Instance
- 必要なテクスチャ
- ランタイム用パラメータ
- コンパイル済みシェーダー
- 必要な描画設定
- 必要なエンジン標準アセット

### 原則として除外する対象

- ノードの画面座標
- コメントグループ
- 編集用メタデータ
- エディタ専用プレビュー
- 不要なサムネイル
- 未使用の標準アセット
- 未使用のテンプレート
- 不要なHLSL生成キャッシュ

ゲームの通常起動時に、すべてのMaterial Graphを再解析・再コンパイルする構造は避けてください。

必要なシェーダーバリアントをビルド時に準備できる構造を検討してください。

必要なアセットの参照漏れやシェーダーバリアントの欠落はビルド時に検出してください。

---

## 34. 実装順序

一度にすべての機能を追加せず、既存機能との互換性を確認しながら段階的に実装してください。

### Phase 0：既存システム調査

- 現行マテリアル構造の調査
- アセット管理の調査
- レンダリングパイプラインの調査
- 既存の不具合確認
- 互換性と移行方針の整理

### Phase 1：マテリアル基盤

- 共通Runtime Material
- Standard Material
- PBRパラメータ
- Texture Mapping
- World Aligned Texture
- World Aligned Normal
- Blockoutの修正
- Engine Content

### Phase 2：アセット管理・再利用

- Material Instance
- 公開パラメータシステム
- Override
- Material Template
- アセット保存
- 依存関係管理
- PBR Texture Set
- Channel Mapping

### Phase 3：Graph・コンパイラ

- Graph Material
- グラフデータ構造
- 型システム
- グラフ検証
- 基本ノード
- HLSL生成
- 非同期コンパイル
- Shader Cache
- PSO管理
- StandardからGraphへの変換

### Phase 4：Graph拡張

- Material Function
- 選択ノードの関数化
- Custom HLSL
- 外部HLSL参照
- Material Attributes
- 高度なノード

### Phase 5：ゲーム開発連携

- Dynamic Material Instance
- C++ API
- C# API
- Animation連携
- Editor・Runtime連携
- 実行時の変更保持

### Phase 6：検証・プレビュー

- Material Preview
- 任意モデルプレビュー
- Node Preview
- Comparison Preview
- Debug View
- Compiler Diagnostics
- Shader Statistics
- サムネイル生成

### Phase 7：最終統合

- Undo/Redo
- Content Browser連携
- Details Panel連携
- 既存アセットの移行
- ゲームビルド
- パフォーマンス検証
- APIドキュメント
- サンプルマテリアル作成
- 回帰テスト

既存システムとの依存関係によって実装順序の変更が必要な場合は、理由を明確にしてください。

各Phaseでビルドと動作検証を行い、不具合を後続Phaseへ持ち越さないようにしてください。

---

## 35. テスト・完了条件

最低限、以下のテストを実施してください。

### Standard Material

- PBRパラメータが正常に反映される
- テクスチャが正常に適用される
- Normal Mapが正常に動作する
- 未設定テクスチャでエラーが発生しない
- 既存モデルのマテリアルが維持される

### World Aligned Texture

- Scale 1から50までテクスチャ密度が維持される
- 非一様スケールで破綻しない
- 隣接するオブジェクトで投影が整合する
- 投影境界が不自然にならない
- World Aligned Normalが正常に動作する

### Graph Material

- ノードを接続して正常にHLSLを生成できる
- 型不一致を検出できる
- 循環参照を検出できる
- 不正なグラフでクラッシュしない
- 未使用ノードが不要な処理を生成しない
- Standardからの変換前後で描画結果が維持される

### Material Instance

- 親の値を継承できる
- Overrideが正常に動作する
- Override解除で親の値に戻る
- 親の変更に追従する
- シェーダーを共有できる
- 型が変更されたパラメータを誤適用しない

### Material Function

- 複数のマテリアルから再利用できる
- 選択ノードを関数化できる
- 循環参照を検出できる
- 関数変更が依存先に反映される

### Compiler

- 自動コンパイル
- 手動コンパイル
- 非同期コンパイル
- キャッシュの再利用
- コンパイル失敗時の復旧
- 古いコンパイル結果の無効化
- パラメータ変更時に不要な再コンパイルが発生しない

### Dynamic Material Instance

- C++から操作できる
- C#から操作できる
- 他のオブジェクトに影響しない
- 元のアセットが変更されない
- エンティティ破棄時にリソースリークが発生しない

### Animation

- Floatのキーフレーム補間
- Vectorの補間
- Colorの補間
- Booleanの切り替え
- マテリアルスロットの識別
- アニメーション停止時の状態管理

### 保存・アセット管理

- 保存後に再起動して復元できる
- 名前変更や移動によって参照が破損しない
- 旧マテリアルを読み込める
- Engine Contentを直接編集できない
- 必要な標準アセットのみゲームに含まれる
- ゲーム配布後も正常に描画できる

### パフォーマンス・安全性

- DirectX 12 Debug Layerで新規エラーが発生しない
- GPU使用中のリソースを誤って解放しない
- Descriptorのリークが発生しない
- 不要なPSO生成が発生しない
- 複数Instanceでシェーダーが再利用される
- コンパイル中もエディタの操作を継続できる

既存プロジェクトや既存レンダリング機能に対する回帰テストも実施してください。

---

## 36. 実装禁止事項・注意事項

- UIだけ作成し、内部機能を未実装のまま完了とすること。
- ダミー処理で機能を実装済みとして扱うこと。
- 現在のマテリアルシステムと新しいシステムを無計画に二重管理すること。
- Blockout専用のハードコードされた特殊処理を増やすこと。
- パラメータ変更のたびにシェーダーを再コンパイルすること。
- Material Instanceごとに不要なシェーダーを生成すること。
- ノードの座標変更だけで再コンパイルすること。
- コンパイル処理でUIスレッドを長時間停止させること。
- GPUが使用中のリソースを即座に破棄すること。
- 既存のマテリアルアセットや参照を無断で破壊すること。
- 共有アセットをスクリプトから意図せず変更すること。
- 未対応のレンダリング機能を利用可能として扱うこと。
- 不要な外部ライブラリを追加すること。
- 既存のアーキテクチャを調査せずに全面的に置き換えること。
- デカールなど今回の対象外機能を無計画に追加すること。

---

## 37. 最終成果物

実装完了後、以下を報告してください。

1. 既存マテリアルシステムの問題点
2. 新しいアーキテクチャ
3. 追加・変更したクラスとファイル
4. マテリアルデータの流れ
5. シェーダー生成・コンパイルの流れ
6. GPUリソース管理方法
7. Standard・Graph・Instanceの扱い
8. Material Functionの使用方法
9. World Aligned Textureの使用方法
10. C++・C# APIの使用例
11. アニメーション連携の使用方法
12. 既存アセットの移行方法
13. ビルド・テスト結果
14. パフォーマンスの評価
15. 残っている問題点
16. 未対応機能とその理由
17. 今後の拡張方法

以下のサンプルマテリアルも作成してください。

- Standard PBR
- Blockout
- World Aligned Texture
- World Aligned Normal
- Emissive
- Fresnel
- UV Scroll
- Dissolve
- Material Attributes Blend
- Material Instanceの色違い
- Dynamic Material Instanceによる発光制御

UIについては別途用意されたHTMLモックアップに従ってください。

機能の実装だけでなく、既存機能との互換性、安全性、拡張性、パフォーマンスまで確認したうえで完了としてください。