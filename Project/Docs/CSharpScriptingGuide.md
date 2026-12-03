# NexusEngine C#スクリプト入門・APIガイド

VS Codeの補完・赤い波線・コンパイル診断・ブレークポイントの設定は [VS CodeでのC#開発](CSharpVSCode.md) を参照してください。

ゲームの動きをC#で書くための、必要なnamespace・関数・書き方をまとめたガイドです。

確認基準：2026年11月27日のNexusEngine開発ソース。現行コードにあるAPIの利用方法を説明しています。Enhanced Inputは開発版で追加した新方式で、配布済みSDKにはまだ反映されていません。利用中のSDKによって対応状況が異なるため、各バージョンの変更点もご確認ください。本書の例を使ったゲームの動作は、利用環境で確認してください。

まず「最初に動かすスクリプト」を試してから、必要なAPIを目次で探してください。詳細は[ゲーム開発API一覧](GameApiReference.md)、[Enhanced Input](EnhancedInput.md)、[スクリプト生成](ScriptGenerationREADME.md)も参照できます。

## 目次

1. [ゲーム作成の流れ](#1-ゲーム作成の流れ)
2. [必要なusingとnamespace](#2-必要なusingとnamespace)
3. [最初に動かすスクリプト](#3-最初に動かすスクリプト)
4. [基本構文と書く場所](#4-基本構文と書く場所)
5. [呼び出される関数](#5-呼び出される関数)
6. [位置・回転・大きさ](#6-位置回転大きさ)
7. [入力](#7-入力)
8. [公開プロパティと別Entityの参照](#8-公開プロパティと別entityの参照)
9. [Entityの生成・削除・検索](#9-entityの生成削除検索)
10. [Component操作](#10-component操作)
11. [Scriptの追加・無効化・解除](#11-scriptの追加無効化解除)
12. [時間・タイマー](#12-時間タイマー)
13. [物理・Collider・Raycast](#13-物理colliderraycast)
14. [音・Level遷移](#14-音level遷移)
15. [数学・ログ・デバッグ描画](#15-数学ログデバッグ描画)
16. [C++との連携](#16-cとの連携)
17. [よくあるつまずき](#17-よくあるつまずき)

## 1. ゲーム作成の流れ

1. ランチャーで **Managed Gameplay (C#)** テンプレートからプロジェクトを作ります。
2. ゲームのEditorを開き、LevelにCubeとCameraなどを配置します。
3. Content Browserの右クリック → 作成 → C#スクリプトから、C#モジュールとクラス名を指定します。Tools → Project Modules / Build / Package → Create Behaviourからも作成できます。
4. 作成した `.cs` を編集して保存します。
5. ProjectパネルでBuildまたはRebuild Scriptsを実行します。
6. SourceのC#ファイルをDetails／OutlinerのEntityへドロップするか、DetailsのScript選択欄から型を選んでアタッチします。
7. 公開値をDetailsで調整し、Levelを保存してPlayします。
8. コード変更後は停止してBuildし直すか、対応する構成でReload C#を使います。

既存プロジェクトへC#を追加する場合は、ProjectパネルでC#モジュールを追加し、BuildとEditorの再起動を行います。

主な配置は `Source/Game/` がゲームコード、`GameScripts.csproj` がC#プロジェクト、`Game.slnx` がIDE用ソリューション、`Levels/` がLevel、`Assets/` が素材、`Config/` が設定です。モジュールによってコードの保存先は変わります。

現行の新規ManagedプロジェクトはMono実行・net48が基本です。コンパイルには.NET SDKを使い、ホストのビルドにはVisual StudioのC++環境も必要です。既存CoreCLRプロジェクトは設定が異なるため、生成済みのcsprojやBuildTargetsを基準にしてください。

## 2. 必要なusingとnamespace

まずは次の2つで始められます。

```csharp
using Nexus.Managed;
using System.Numerics;

namespace Game;
```

| 宣言 | 利用するもの | 必要になる場面 |
|---|---|---|
| `using Nexus.Managed;` | ScriptBehaviour、Entity、Expose、GameMathなど | NexusEngineのスクリプトの基本 |
| `using System.Numerics;` | Vector2／3／4、Quaternion、Matrix4x4 | 座標、方向、回転の計算 |
| `using System;` | Math、Exception、Action、IDisposableなど | 標準機能を使う場合 |
| `using System.Collections.Generic;` | `List<T>`、`Dictionary<TKey, TValue>`など | リストや辞書を自分で宣言する場合 |
| `namespace Game;` | 自分のクラスをまとめる名前空間 | ゲーム側の整理。生成された名前を優先 |

`using`は型名を短く書くための宣言です。DLLへの参照を追加する機能ではありません。通常、Nexus.Managed.dllへの参照は生成されたcsprojが設定します。

`namespace`は自分のコードの所属です。全スクリプトを必ず `Game` にする決まりではなく、Editorの生成コードではモジュールに応じた名前になります。

## 3. 最初に動かすスクリプト

次はWASD／左スティックでEntityを移動する、1ファイルの例です。

**生成済みファイルへ適用するときは、生成されたnamespace、クラス名、ScriptTypeのIDを維持し、そのクラス内へ処理を移してください。** 以下を新規ファイルとして使う場合も、既存の型とIDを重複させないでください。

```csharp
using Nexus.Managed;
using System.Numerics;

namespace Game;

[ScriptType("guide.playerMover")]
public sealed class PlayerMover : ScriptBehaviour
{
    // クラスの中・関数の外：設定値や状態を置きます。
    [Expose(Id = "moveSpeed", Label = "移動速度")]
    public float MoveSpeed { get; set; } = 5.0f;

    protected override void OnCreate()
    {
        Debug.Log("PlayerMoverを開始しました");
    }

    protected override void OnUpdate(float deltaTime)
    {
        var actions = World.ReadActions();
        var movement = actions.Vector2("Move");

        if (!Entity.TryGetTransform(out var transform))
        {
            return;
        }

        // 地面をXZ平面として動かします。
        transform.Translation.X += movement.X * MoveSpeed * deltaTime;
        transform.Translation.Z += movement.Y * MoveSpeed * deltaTime;

        // 取得した値はコピーなので、最後に反映します。
        Entity.Transform = transform;
    }
}
```

この例はTransformを直接動かします。最初はDynamic RigidBodyを付けずに試してください。物理で動かすEntityには、力や力積を使う設計が必要です。

Managed Gameplayの既存PlayerControllerも同じEntityを動かしている場合は、外すか無効化してから試します。入力するときはPlay中のGame Viewへフォーカスを当てます。

## 4. 基本構文と書く場所

| 記述 | 意味 |
|---|---|
| `class PlayerMover : ScriptBehaviour` | エンジンから呼ばれるスクリプトを定義 |
| `public float Speed { get; set; } = 5.0f;` | 読み書きできる小数のプロパティ |
| `private int count;` | このインスタンス内で使う整数の状態 |
| `var movement = ...;` | 右側から型を自動で決めるローカル変数 |
| `if (条件) { ... }` | 条件がtrueなら実行 |
| `!条件` | 条件を反転 |
| `return;` | 今の関数を終了 |
| `value += 1;` | 現在の値に1を足す |
| `// コメント` | プログラムとして実行しない説明 |

`float`の数値は `5.0f` のように末尾へ `f` を付けます。`Vector3`はX・Y・Zの3つの値、`Quaternion`は回転を表す型です。

クラスの中・関数の外に置いたフィールドやプロパティは、更新をまたいで状態を保持します。関数内のローカル変数は、その呼び出しごとに用意されます。

以降の短いコード例は、そのままファイル全体を置き換えるものではありません。「クラス内」「OnUpdate内」など、指定した場所へ書いてください。複数の例に同名の変数がある場合は、別々に試してください。

## 5. 呼び出される関数

| 関数 | 書く処理・タイミング |
|---|---|
| `OnCreate()` | 実行インスタンスの初期化。無効状態でも呼ばれる |
| `OnEnable()` | 有効化時の再開処理。再有効化でも呼ばれる |
| `OnUpdate(float deltaTime)` | 有効な間、毎フレームの入力・移動・ゲームルール |
| `OnFixedUpdate(float fixedDeltaTime)` | 固定間隔の更新。物理計算の直前。1フレームに0回～複数回 |
| `OnDisable()` | 有効だったスクリプトの無効化・停止処理 |
| `OnDestroy()` | 最終的な後片付け。Entityがすでに破棄されている場合がある |

関数を追加する形は次のとおりです。すでに同じ関数がある場合は、その中へ追記します。

```csharp
protected override void OnEnable()
{
    Debug.Log("有効になりました");
}
```

`Start()`や`Update()`という名前で独自に書いても、NexusEngineからは自動実行されません。

Behaviourから使える基本のプロパティは次のとおりです。

| API | 意味 |
|---|---|
| `Entity` | このスクリプトが付いているEntity |
| `World` | 所属するゲーム世界 |
| `Enabled` | このスクリプト自身の有効・無効 |
| `Debug` | ログ・診断機能 |
| `Time` | 時計のスナップショット |

## 6. 位置・回転・大きさ

必要なusing：`Nexus.Managed`、`System.Numerics`。

座標は **+Xが右、+Yが上、+Zが前**です。

| API | 用途 |
|---|---|
| `Entity.TryGetTransform(out LocalTransform value)` | 位置などの取得。不在ならfalse |
| `Entity.Transform` | ローカルTransformの取得・設定 |
| `transform.Translation` | ローカル位置。Vector3 |
| `transform.Rotation` | ローカル回転。Quaternion |
| `transform.Scale` | ローカルの大きさ。Vector3 |
| `Entity.WorldPosition` | 親子関係を反映したワールド位置。読み取り用 |
| `Entity.LocalMatrix / WorldMatrix` | ローカル／ワールド変換行列 |
| `Entity.TransformPoint(point)` | ローカルの点をワールド座標へ変換 |
| `Entity.InverseTransformPoint(point)` | ワールドの点をローカル座標へ変換 |

位置・回転・大きさをまとめて設定する例です。初期配置ならOnCreate内へ書きます。

```csharp
if (!Entity.TryGetTransform(out var transform))
{
    return;
}

transform.Translation = new Vector3(0, 1, 0);
transform.Rotation = GameMath.EulerDegrees(new Vector3(0, 45, 0));
transform.Scale = new Vector3(2, 2, 2);
Entity.Transform = transform;
```

`EulerDegrees`の角度は度です。上の例はY軸を中心に45度回転します。これをOnUpdateへ書くと、毎フレーム同じ回転を設定します。

**移動では速度にdeltaTimeを掛けます。** 速度5、deltaTimeが0.02秒なら、その更新では0.1移動します。

```csharp
// OnUpdate内。1秒あたりX方向へ5移動します。
var transform = Entity.Transform;
transform.Translation.X += 5.0f * deltaTime;
Entity.Transform = transform;
```

取得値はコピーです。`Entity.Transform = transform;`を忘れないでください。親がある場合、Translationは親基準のローカル座標です。

## 7. 入力

必要なusing：`Nexus.Managed`。Vector2型を自分で書く場合は `System.Numerics` も使います。

### Enhanced Inputの操作名で読む

Content BrowserでInput Action / Mapping Contextを作成し、Tools → Enhanced Inputで割り当てと有効Contextを設定します。アセット作成から Play 中の診断までは[Enhanced Input ガイド](EnhancedInput.md)を参照してください。新規テンプレートの初期割り当ては `Move`＝WASD／左スティック、`Jump`＝Space／A、`Attack`＝左クリック／Xです。

| API | 用途 |
|---|---|
| `World.ReadActions()` | 今のフレームの操作入力を取得 |
| `actions.Vector2("Move")` | 2方向入力。Xは左右、Yは前後 |
| `actions.Vector3("Fly")` | Axis3D で設定した 3 軸の入力（開発ソース） |
| `actions.Value("操作名")` | 1方向の値 |
| `actions.Triggered("Jump")` | Trigger条件を満たしたフレーム |
| `actions.HasEvent("Jump", InputTriggerEvent.Started)` | 入力評価の開始 |
| `actions.Down("Attack")` | 押している間 |
| `actions.Released("Attack")` | 離したフレーム |
| `actions.Contains("操作名")` | 操作の登録確認 |
| `World.AddMappingContext("Menu", 100)` | 次の入力フレームから優先度100のContextを追加 |

```csharp
// OnUpdate内。
var actions = World.ReadActions();
var movement = actions.Vector2("Move");

if (actions.Pressed("Jump"))
{
    Debug.Log("ジャンプボタンを押しました");
}
```

これは入力の検出です。ジャンプ動作そのものは別途実装します。未登録の操作はfalse／ゼロです。Pressedは読み取っても消費されません。入力スナップショットは1つのcallback内で使い回してください。

### Details から入力アセットを指定する

開発ソースでは `[Expose]` を付けた `InputActionReference` または `InputMappingContextReference` プロパティに、Details からアセットを割り当てられます。Action の UUID はアセットの改名・移動後も維持されます。`BindInputAction` の購読例と、Context の追加・解除は[Enhanced Input ガイド](EnhancedInput.md#c-スクリプトで入力を読む)を参照してください。

### キー・マウスを直接読む

```csharp
// OnUpdate内。キー番号はWindows Virtual-Keyです。
var input = World.ReadInput();

if (input.Pressed(0x20)) // Space
{
    Debug.Log("Spaceを押しました");
}

var mousePosition = input.MousePosition;
var mouseDelta = input.MouseDelta;
var wheel = input.Wheel;
```

通常はキー変更に対応しやすいEnhanced Inputを使い、マウスの生の移動量などが必要なときに直接入力を使います。

### ゲームパッドを直接読む

```csharp
// OnUpdate内。slotは0～3。
var pads = World.ReadGamepads();
var pad = pads[0];

if (pad.Connected && pad.Pressed(GamepadButton.A))
{
    Debug.Log("Pad 0のAボタン");
}

var stick = pad.LeftStick;
```

## 8. 公開プロパティと別Entityの参照

必要なusing：`Nexus.Managed`。

### Detailsで数値を編集する

クラス内・関数の外へ書きます。

```csharp
[Expose(Id = "speed", Label = "移動速度")]
public float Speed { get; set; } = 5.0f;

[Expose(Id = "hp", Label = "HP")]
public int Hp { get; set; } = 100;
```

`Expose`はpublicなget／setを持つプロパティへ付けます。普通のフィールドへは付けられません。代表的な対応型はbool、int、float、string、Vector2／3／4、EntityReference、ComponentReferenceです。任意のclassやListをそのまま公開する仕組みではありません。

| 属性 | 用途 |
|---|---|
| `[ScriptType("固定ID")]` | クラスに付ける、スクリプトの保存ID |
| `[Expose("固定ID")]` または `[Expose(Id = "固定ID")]` | 保存IDを指定し、表示名にも同じ値を使う |
| `[Expose("固定ID", "表示名")]` または `[Expose(Id = "固定ID", Label = "表示名")]` | 保存IDと表示名を個別に指定する |
| `Aliases` | 過去のIDとの対応を明示する設定 |

`using Nexus.Managed;` で、Unity で使われる次の属性を利用できる。修飾属性は `[SerializeField]` フィールドと `[Expose]` プロパティの両方に指定できる。

```csharp
[SerializeField, FormerlySerializedAs("_speed"), InspectorName("移動速度")]
[Header("移動"), Tooltip("1秒あたりの移動距離"), Range(0f, 20f)]
private float _moveSpeed = 5f;
```

| 属性 | 挙動 |
|---|---|
| `[SerializeField]` | Nexus の対応型のインスタンスフィールドを保存し、Details に表示する。private フィールドにも指定できる。 |
| `[FormerlySerializedAs("旧ID")]` | 旧IDで保存された値を復元する。複数の旧IDを指定できる。 |
| `[InspectorName("表示名")]` | Details の表示名を指定する。`Expose` の `Label` があればそちらを優先する。 |
| `[HideInInspector]` | Details で非表示にし、値は保存する。 |
| `[Tooltip("説明")]`、`[Header("見出し")]`、`[Space(8)]` | 行の説明、見出し、余白を指定する。 |
| `[Range(0, 20)]` | `int` と `float` を指定範囲のスライダーで編集する。スクリプトからの代入には影響しない。 |
| `[ReadOnlyInInspector]` | Nexus 独自の属性。値を表示し、Details からの編集を無効にする。 |

フィールドを保存するには、public フィールドにも明示的に `[SerializeField]` を付ける。

生成されたScriptTypeのIDと、公開後のExpose.Idは維持してください。名前を変えるだけならLabelを変更します。Worldへのアクセスはコンストラクターやプロパティ初期化子へ書かず、Lifecycle関数へ書きます。

### Editorで別Entityを選ぶ

クラス内・関数の外へ書きます。

```csharp
[Expose(Id = "target", Label = "追跡対象")]
public EntityReference Target { get; set; }
```

OnUpdate内で参照先を取得します。

```csharp
var target = Target.Resolve(World);
if (target == null)
{
    return;
}

var distance = Vector3.Distance(Entity.WorldPosition, target.WorldPosition);
Debug.Log($"対象までの距離：{distance}");
```

Detailsで対象を選択できます。未設定・削除済み・別Levelなどの場合はnullです。保存には実行中のEntityオブジェクトではなく、EntityReferenceを使います。

Componentも同様に参照できます。

```csharp
// クラス内・関数の外。
[Expose(Id = "targetComponent", Label = "対象Component")]
public ComponentReference TargetComponent { get; set; }
```

`TargetComponent.Resolve(World)`で現在のGameComponentを取得し、nullを確認してから使います。

## 9. Entityの生成・削除・検索

必要なusing：`Nexus.Managed`。座標設定では `System.Numerics` も使います。

| API | 用途 |
|---|---|
| `World.CreateEntity(string name = "Entity")` | Entityを生成 |
| `entity.IsAlive` | 生存確認 |
| `entity.Destroy()` | Entityを破棄 |
| `World.Entities()` | 生存Entity一覧 |
| `World.Query(string componentTypeId)` | 指定Componentを持つEntity一覧 |
| `entity.Reference` | 保存可能なEntityReference |

```csharp
// OnCreate内。毎フレーム生成し続けないようにします。
var item = World.CreateEntity("Item");
var transform = item.Transform;
transform.Translation = new Vector3(0, 2, 0);
item.Transform = transform;
```

生成だけではモデルや見た目は付きません。描画に必要なComponentなどを設定する必要があります。

```csharp
// 必要な場面のcallback内。自分自身を削除します。
Entity.Destroy();
// この後、このEntityのTransformなどへアクセスしないでください。
```

検索例です。大量のEntityを毎フレーム列挙する場合は、負荷を確認してください。

```csharp
foreach (var entity in World.Query("Transform"))
{
    Debug.Log($"位置：{entity.WorldPosition}");
}
```

## 10. Component操作

必要なusing：`Nexus.Managed`。

| API | 用途 |
|---|---|
| `entity.HasComponent(string typeId)` | 存在確認 |
| `entity.TryGetComponent(string typeId, out GameComponent? component)` | 不在をfalseで受け取る取得 |
| `entity.GetComponent(string typeId)` | 取得。不在なら例外 |
| `entity.AddComponent(string typeId)` | 既定値で追加。存在すれば既存を返す |
| `entity.RemoveComponent(string typeId)` | 削除。必須型などには制約あり |
| `component.Get<T>(string propertyId)` | 値を取得 |
| `component.Set<T>(string propertyId, T input)` | 値を変更 |
| `component.Reference` | 保存可能なComponentReference |

```csharp
// OnCreate内。登録されたTransformの位置を設定します。
var component = Entity.GetComponent("Transform");
component.Set("translation", new Vector3(0, 3, 0));

Vector3 position = component.Get<Vector3>("translation");
```

型IDとプロパティIDは、登録済みの正確な文字列を指定します。表示名から推測しないでください。取得型Tもプロパティの型と一致させます。汎用Get／Setの代表的な値型はbool、int、float、string、Vector2／3／4、int32ベースのenumです。

TryGetComponentは、登録済みの型がEntityにない場合にfalseを返します。未知の型IDや無効Entityなどの使用ミスまでfalseにするAPIではありません。

Scriptは次節の専用APIを使います。Name／Transform／Hierarchy／PersistentIdなどの必須Componentは汎用APIで追加・削除できません。

大量のTransform向けに `World.GetTransforms(params Entity[] entities)` と `World.SetTransforms(Entity[] entities, LocalTransform[] values)` もあります。1回最大64件、設定では両配列の要素数を揃えます。

## 11. Scriptの追加・無効化・解除

必要なusing：`Nexus.Managed`。

| API | 用途 |
|---|---|
| `Enabled` | このBehaviour自身の有効・無効 |
| `entity.AddScript<T>(bool enabled = true)` | Tを追加。同じ型がある場合は既存を返す |
| `entity.AddScriptInstance<T>(bool enabled = true)` | 同じ型でも独立インスタンスを追加 |
| `entity.GetScripts()` | アタッチ済みGameScript一覧 |
| `script.Enabled` | 指定GameScriptの有効・無効 |
| `script.IsAttached` | 関連付けの存在確認 |
| `script.Remove()` | 指定GameScriptだけを解除 |
| `entity.SetScript<T>()` | 旧主Scriptを設定・置換 |
| `entity.RemoveScript()` | 全Scriptを解除 |

```csharp
// callback内。自分自身を無効化します。
Enabled = false;
```

次は、EnemyAIというScriptBehaviour派生クラスを別途作っている場合の例です。

```csharp
// callback内。entityは操作対象のEntityです。
var script = entity.AddScript<EnemyAI>();
script.Enabled = false;
script.Remove();
```

GameScriptは関連付けを操作するための窓口で、EnemyAIのC#インスタンスそのものではありません。一般的な `GetComponent<EnemyAI>()` でBehaviourのメソッドを直接呼ぶ設計とは異なります。

## 12. 時間・タイマー

必要なusing：`Nexus.Managed`。

| API | 意味 |
|---|---|
| `deltaTime` | OnUpdateへ渡される経過ゲーム秒数 |
| `Time.DeltaTime` | 今の更新の経過時間。固定callbackでは固定間隔 |
| `Time.Elapsed` | 累計ゲーム秒数 |
| `Time.UnscaledDeltaTime / UnscaledElapsed` | TimeScaleを掛ける前の時間 |
| `Time.Frame / FixedTick` | 実行済みフレーム／固定更新回数 |
| `Time.InFixedUpdate` | 固定更新内かどうか |
| `World.TimeScale` | 時間倍率。0～100 |
| `World.FixedDeltaTime` | 固定更新間隔。0.001～1秒 |
| `After(double seconds, Action callback, bool unscaled = false)` | このBehaviourに属する1回タイマー |
| `Every(double seconds, Action callback, bool unscaled = false)` | このBehaviourに属する繰り返しタイマー |
| `timer.IsActive / Dispose()` | 有効確認／取消 |

```csharp
// OnCreate内で登録します。
After(3.0, () => Debug.Log("3秒経過しました"));
Every(1.0, () => Debug.Log("ゲーム時間で1秒ごと"));
```

`()`は引数なし、`=>`の後ろは後で実行する処理です。After／Everyの戻り値はGameTimerなので、保持してDisposeすると途中で取り消せます。

```csharp
// callback内。時間倍率を変更します。
World.TimeScale = 0.5f;
```

BehaviourのAfter／Everyは破棄・Reloadで自動取消されます。無効化だけでは取消されません。OnUpdateで毎回登録するとタイマーが増えるため、通常はOnCreateや必要なイベント時に登録します。

World.After／World.Everyもありますが、Behaviourの補助関数のような自動資源登録はありません。所有者が取消を管理します。

TimeScaleを0にするとゲーム時間と物理が止まり、OnUpdateはdeltaTime=0で呼ばれます。unscaled時計は進みます。EditorのPauseではOnUpdate・固定更新・unscaledタイマーも停止します。

## 13. 物理・Collider・Raycast

必要なusing：`Nexus.Managed`、`System.Numerics`。

| API | 用途 |
|---|---|
| `Entity.AddForce(Vector3 force)` | Dynamic RigidBodyへ力を追加 |
| `Entity.AddImpulse(Vector3 impulse)` | Dynamic RigidBodyへ瞬間的な力積を追加 |
| `World.Raycast(origin, direction, distance, out PhysicsHit hit)` | 最近傍の衝突を調べる |
| `World.Raycast(origin, direction, distance, uint layerMask, out PhysicsHit hit)` | 所属レイヤーで対象を絞る |
| `hit.Entity / Point / Normal / Distance` | 当たったEntity／位置／法線／距離 |
| `World.GetPhysicsContacts(out uint dropped)` | 最後の物理stepの接触スナップショット |
| `GameCollider.Add(entity, shape)` | Colliderの追加・形状設定 |
| `new GameCollider(entity)` | 既存Colliderの操作窓口 |

### 力を加える

対象EntityにはDynamic RigidBodyなどの物理設定が必要です。

```csharp
// クラス内へ関数として追加します。
protected override void OnFixedUpdate(float fixedDeltaTime)
{
    Entity.AddForce(Vector3.UnitX * 10.0f);
}
```

AddForceは継続的な力、AddImpulseは瞬間的な力積です。上の力へdeltaTimeを重ねて掛ける必要はありません。力積を毎回加えると、毎回その分が加算されます。

### 前方を調べる

```csharp
// OnUpdate内。ワールド+Z方向へ10の長さで調べます。
if (World.Raycast(Entity.WorldPosition, Vector3.UnitZ, 10.0f, out var hit))
{
    Debug.Log($"衝突位置：{hit.Point}");
}
```

Vector3.UnitZはワールド方向で、Entity自身の回転とは独立しています。自分のColliderを含め、対象になるColliderの配置に注意してください。

### 球の当たり判定を追加する

```csharp
// OnCreate内。
var collider = GameCollider.Add(Entity, ColliderShape.Sphere);
collider.Radius = 0.5f;
collider.IsTrigger = true;
```

| Colliderのプロパティ | 用途 |
|---|---|
| `Shape` | Box／Sphere／Capsule／Mesh／ConvexMesh |
| `HalfExtent` | Boxの各軸の半寸法 |
| `Radius / HalfHeight` | 球・カプセルの寸法 |
| `IsTrigger` | 押し返さずに接触を検出するsensor設定 |
| `Layer` | 所属する衝突レイヤー番号 |
| `MeshAsset` | Mesh／ConvexMeshのモデル参照 |

Collider単独はStatic、RigidBody併用で運動します。Triangle MeshはStatic／Kinematic向けです。Dynamicで複雑な形状を使う場合はConvexMeshを使用します。接触可否はProject共通の衝突マトリクスで設定します。

接触情報のKindは `PhysicsContactKind.Enter / Stay / Exit`、対象はFirst／Second、Trigger判定はIsSensorです。最後のstepの情報なので、毎OnUpdateで全固定stepの通知が得られるとは限りません。Exit時の対象は破棄済みの場合があるため、操作前にIsAliveを確認します。

## 14. 音・Level遷移

必要なusing：`Nexus.Managed`。

| API | 用途 |
|---|---|
| `World.PlayAudio(string asset, float volume = 1, bool loop = false)` | PCM／float WAVを再生。AudioVoiceを返す |
| `voice.SetVolume(float volume)` | 音量変更 |
| `voice.IsPlaying` | 再生中か確認 |
| `voice.Stop() / Dispose()` | 停止／後片付け |
| `TrackResource(resource)` | Behaviour終了時にDisposeする資源を登録 |
| `World.AssetExists(string reference)` | プロジェクト内ファイルの存在確認 |
| `World.RequestLevel(string reference)` | Level遷移要求 |

```csharp
// OnCreate内。ファイルをAssets/Audio/bgm.wavへ用意してください。
if (World.AssetExists("Assets/Audio/bgm.wav"))
{
    var voice = TrackResource(
        World.PlayAudio("Assets/Audio/bgm.wav", 0.5f, true)
    );
}
```

TrackResourceに登録するとBehaviour終了時の後片付け対象になります。OnDisableで停止する必要があれば、AudioVoiceをクラスのフィールドへ保持して明示的にDisposeしてください。

```csharp
// callback内。Levels/Stage2.levelを用意してください。
World.RequestLevel("Levels/Stage2.level");
```

パスはProject基準です。要求は更新の境界で処理されます。要求受理はロード完了ではありません。失敗した場合はConsoleのログを確認します。

## 15. 数学・ログ・デバッグ描画

必要なusing：`Nexus.Managed`、`System.Numerics`。

### 数学

| API | 用途・例 |
|---|---|
| `Vector3.Distance(a, b)` | 2点の距離 |
| `Vector3.Dot(a, b) / Cross(a, b)` | 内積／外積 |
| `vector.Length()` | ベクトルの長さ |
| `Vector3.Zero / One / UnitX / UnitY / UnitZ` | よく使う値 |
| `GameMath.NormalizeSafe(vector)` | 長さ1の方向へ変換。ほぼゼロなら既定でゼロ |
| `GameMath.Clamp(value, min, max)` | 範囲内へ制限 |
| `GameMath.Clamp01(value)` | 0～1へ制限 |
| `GameMath.Lerp(from, to, t)` | float／Vector3の補間。tを0～1へ制限 |
| `GameMath.MoveTowards(current, target, maximumDelta)` | 通り過ぎずに目標へ近づく |
| `GameMath.EulerDegrees(new Vector3(x, y, z))` | 度単位の回転を作成 |
| `GameMath.AngleAxis(degrees, axis)` | 指定軸周りの回転 |
| `GameMath.LookRotation(forward)` | ローカル+Zを指定方向へ向ける回転 |
| `GameMath.Slerp(from, to, t)` | 回転の補間 |
| `GameMath.Sin / Cos / Tan` | 三角関数。角度はラジアン |
| `GameMath.Deg2Rad / Rad2Deg` | 角度換算の係数 |

```csharp
// OnUpdate内。目標位置へ1秒に最大3ずつ近づきます。
var transform = Entity.Transform;
transform.Translation = GameMath.MoveTowards(
    transform.Translation,
    new Vector3(10, 0, 0),
    3.0f * deltaTime
);
Entity.Transform = transform;
```

この例の目標位置はローカル座標です。ワールド座標の目標と混ぜないようにします。Lerpのtは秒数ではなく補間割合です。

### ログ

| API | 用途 |
|---|---|
| `Debug.Log(string message)` | 通常ログ |
| `World.Log(string message)` | 基本の通常ログ |
| `Debug.LogWarning(string message)` | 警告ログ |
| `Debug.LogError(string message)` | エラーログ |
| `Debug.LogException(Exception exception)` | 例外とstack trace |
| `Debug.Assert(bool condition, string message)` | falseならエラーを記録。実行停止はしない |

```csharp
// OnCreateなど、必要な場面で呼びます。
Debug.Log($"現在位置：{Entity.WorldPosition}");
```

`$"...{値}..."`は、文字列へ値を埋め込む書き方です。毎フレーム大量にログを出すと確認しにくくなるため、ボタン入力時などに絞って使います。

### デバッグ描画

```csharp
// OnUpdate内。ワールド前方へ赤い確認線を描きます。
Debug.DrawLine(
    Entity.WorldPosition,
    Entity.WorldPosition + Vector3.UnitZ * 3,
    new Vector4(1, 0, 0, 1)
);
```

`DrawRay`、`DrawSphere`、`DrawBox`、`DrawAxes`もあります。色は0～1のRGBAです。durationはゲーム秒、0は短期間の表示なので継続表示する場合は更新内で再発行します。線は確認用で、物理の当たり判定を作るAPIではありません。

## 16. C++との連携

基本のゲームルールはC#で書き、大量計算などは計測して必要な箇所をC++へ分けられます。C#とC++は同じWorldを使います。

| API | 役割 |
|---|---|
| `World.BindNativeFunction(...)` | 公開済みC++関数のID・バージョン・署名を照合して解決 |
| `NativeFunction.Invoke(...)` | NativeValue引数で実行 |
| `NativeValue.As<T>()` | 戻り値を対応型へ変換 |
| `NativeFunction.Refresh()` | 同じID・署名で再解決 |
| `World.PublishEvent(...)` | 値データのイベントを発行 |
| `World.TryPollEvent(out GameEvent? value)` | 共通キューからイベントを取り出す |

C++側ではNative ModuleへのSystem登録、公開API宣言、Bindingが必要です。任意C++クラスが自動的にC#の型になる仕組みではありません。ゲーム用に生成・作成した型付きFacadeがある場合は、そのFacadeから呼び出します。実際の呼び出し名と引数は公開したAPIごとに異なります。

イベント取得はキューを消費するため、複数Scriptが独立に全イベントを受信する仕組みとは区別してください。

## 17. よくあるつまずき

| 症状 | 確認すること |
|---|---|
| コードを書いても動かない | 保存、Build成功、Entityへのアタッチ、Scriptの有効状態、Play |
| 入力されない | Game Viewのフォーカス、Enhanced Inputの操作名とContext |
| Transformを変えても動かない | 変更後に `Entity.Transform = transform;` を書いたか |
| 移動が二重になる | 同じEntityを動かす別スクリプトが付いていないか |
| Detailsに値が出ない | publicなget／set、Expose、対応型、Build／Reload |
| APIが見つからない | using、csprojの参照、利用中SDKとNexus.Managedの版 |
| 関数が呼ばれない | 正しいOnCreate／OnUpdateなどをoverrideしているか |
| 物理と移動が競合する | Dynamic RigidBodyへTransform直接移動を重ねていないか |
| 再生後の値が編集Levelに残らない | 通常のPlay中の変更は編集Levelへ自動保存されない |
| Reload後におかしい | 公開ID、初期化、独自Taskやイベント購読の後片付け |

EngineのWorld／Entity操作は、そのWorldの所有スレッドで行います。Task.Runから直接Entity.Transformなどを操作しないでください。別スレッドで値を計算する場合も、反映はゲーム更新側で行います。

EntityやWorldは実行セッションに属します。停止・別Levelへの遷移・Entity削除後に古い参照を使い続けないでください。保存する対象参照にはEntityReference／ComponentReferenceを使います。

## ソース確認先

実装の正確な型・引数・対応状況を調べる場合は、NexusEngineリポジトリ内の次のファイルを参照します。

- `Project/Managed/Nexus.Managed/ScriptBehaviour.cs`：LifecycleとBehaviour補助関数
- `Project/Managed/Nexus.Managed/ExposeAttribute.cs`：公開属性
- `Project/Managed/Nexus.Managed/Entity.cs`、`GameWorld.cs`：EntityとWorld
- `Project/Managed/Nexus.Managed/GameInput.cs`：入力
- `Project/Managed/Nexus.Managed/GameComponents.cs`、`GameScripts.cs`：ComponentとScript
- `Project/Managed/Nexus.Managed/GameReferences.cs`、`GameTime.cs`：参照・時計・タイマー
- `Project/Managed/Nexus.Managed/GamePhysics.cs`、`GameCollider.cs`：物理
- `Project/Managed/Nexus.Managed/GameAudio.cs`、`GameWorldControl.cs`：音・Level遷移
- `Project/Managed/Nexus.Managed/GameMath.cs`、`GameDebug.cs`：数学・診断
- `Project/Managed/Nexus.Managed/NativeBindings.cs`、`GameServices.cs`：Native連携・イベント

既存Docsには過去の実装段階の記録も含まれます。記述が食い違う場合は、利用中のEngine／Host／Nexus.Managed／Bootstrapの組み合わせと現行ソースを確認してください。
