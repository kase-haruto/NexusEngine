# Physicsシステム

NexusEngineはJolt Physics 5.6.0を使用します。床や壁にはColliderを追加します。重力で動かすEntityにはColliderとDynamic Rigidbodyを追加し、スクリプト主導の物体にはKinematicを選択します。

## 評価と変更

| 実装 | 確認結果 |
|---|---|
| `ColliderComponent`、`RigidBodyComponent`、`ResolvePhysicsBody` | Collider単体は既にStatic。Colliderがある場合は形状、摩擦、反発、Sensor、所属レイヤーにColliderの値が優先されます。以前のEditorの追加処理は既存Rigidbodyの形状やレイヤーを初期値で上書きしていました。現在は追加時に引き継ぎます。 |
| `PhysicsWorld::Impl::Sync` | Entityの世代とインデックスを組み合わせてBodyを管理します。削除時はRemoveBody、DestroyBodyの順で解放します。形状の設定とスケールが同じ場合はBodyを再利用します。作り直す場合はECSの直線・角速度を初期値として渡します。 |
| `PhysicsWorld::Impl` のフィルター | ObjectLayerとBroadPhaseLayerはStaticと移動Bodyを区別し、Static同士のシミュレーション接触を省きます。所属レイヤーとプロジェクトの対称マトリクスでペアを絞ります。SensorはBody単位です。 |
| `SystemScheduler::Run`、`GameRuntime::Update` | 実行時には固定ステップのスクリプト更新、物理、Transform更新、接触イベント公開の順で進みます。時間の単位は秒です。 |
| `PhysicsContactCollector`、`GamePhysicsAccess` | Joltから接触の値を収集し、物理ステップ後にイベントや取得APIへ渡します。ゲームにJoltのハンドルは公開しません。 |
| `TypeRegistry.cpp`、`ReflectedPropertyEditor.cpp` | ColliderとRigidBodyには既にPhysicsのカテゴリと共通PNGが登録されています。Colliderの寸法を形状に応じて表示し、既存Rigidbodyの形状から移行できるよう案内します。 |
| `Level`、`GameRuntime` | 物理ワールドはLevel側が所有します。Scene交換時に派生Bodyを破棄し、Play用Sceneの設定から構築します。保存値はReflectionのComponent IDとプロパティ名で管理します。 |

すり抜けの調査では、床のSensor、所属レイヤーの組み合わせ、床とPlayerのEnabled、PlayerのMotion Type、スクリプトからのTransform更新を確認してください。DynamicのTransformを直接書き換える処理は、次の同期で位置を変更します。Kinematicはスクリプトが移動を制御します。Continuousは高速なDynamicに対してJoltのLinearCastを選ぶ設定です。元のPlayerシーンでのすり抜け原因は未確定です。

## Editorでの操作

Add ComponentのPhysicsからColliderとRigidBodyを個別に追加します。ColliderのShapeを切り替えると、対応する寸法やメッシュ欄が表示されます。CenterとLocal RotationはDetailsの共通プロパティ欄で編集でき、既存のUndo／Redoを使用します。Viewportの表示設定にある「コライダー」で非表示、選択対象、全体を切り替えられます。

## 形状と座標

ColliderのCenterはEntityローカルのメートル値です。例えば、Radius 0.5、Half Height 0.5のCapsuleは全高2 mです。足元に原点を置く場合はCenterを (0, 1, 0) にします。Local Rotationは度で指定します。

既存規則で形状の寸法をスケールし、ローカル回転で向きを決め、軸ごとにスケールしたCenterへ配置します。Entityの回転はCenterと形状の両方に作用します。JoltのRotatedTranslatedShapeがローカル配置を保持し、BodyInterfaceはEntity原点のposeを受け渡します。Jolt内部の質量中心はデコレータを含む形状から求めます。Editorのワイヤーフレームも同じCenterと回転を使用します。

DynamicのPosition ConstraintsとRotation Constraintsには、世界座標の固定軸をビットで指定します。X=1、Y=2、Z=4で、例えば回転を全軸固定する場合は7です。軸を全て固定したい物体にはStaticを選びます。

## API

C++のエンジン内でColliderを構築する例です。ゲームモジュールでは公開の `NexusGame::Components` から同じ `Collider.center` と `Collider.localRotation` をVector3値で編集できます。

```cpp
auto* collider = player.AddComponent<ColliderComponent>();
if(collider) {
    collider->shape = 2;
    collider->center = {0.0f, 1.0f, 0.0f};
}
```

```csharp
var collider = GameCollider.Add(player, ColliderShape.Capsule);
collider.Center = new Vector3(0f, 1f, 0f);
collider.LocalRotation = Vector3.Zero;
collider.Enabled = true;
```

Dynamicへの力とインパルスは既存のPhysics APIで与えます。速度の取得・変更には共通コンポーネントAPIの `velocity`、`angularVelocity` を使用します。

## 回帰テスト

`NexusEditorTests.exe --physics` で落下、CCD、Kinematicの速度駆動、Colliderの追加・解除、ワイヤーフレームとRaycast、設定の保存・再読込、衝突マトリクスと接触通知を確認できます。

## 互換性と制限

旧ファイルで新しいフィールドが省略された場合、中心・回転・固定軸の初期値はゼロです。Colliderのない既存Rigidbodyは保存済み形状を使用します。EditorからColliderを追加すると形状、寸法、摩擦、反発、Sensor、レイヤーをコピーします。

現在はルートEntityのみをサポートし、Triangle MeshはStaticまたはKinematic用です。非等方スケールした球とCapsuleは従来の半径規則に従います。衝突マトリクスはプロジェクト単位であり、従来の個別maskは保存互換用です。

Compoundの実装ではCollider集合に安定IDを付け、StaticCompoundShapeのSubShapeIDと対応させる必要があります。SensorはBody単位のため、固体とTriggerの混在には別Bodyが必要です。Presetは所属レイヤーとSensorをまとめるプロジェクト設定として追加できます。Viewportでの直接編集は反射プロパティの編集トランザクションを使用する構成が適しています。

[Jolt Physics Architecture](https://jrouwe.github.io/JoltPhysics/) · [Unity Compound Colliders](https://docs.unity3d.com/6000.0/Documentation/Manual/compound-colliders.html) · [Unreal Engine Collision Response](https://dev.epicgames.com/documentation/unreal-engine/collision-response-reference-in-unreal-engine) · [Godot Physics Introduction](https://docs.godotengine.org/en/stable/tutorials/physics/physics_introduction.html)
