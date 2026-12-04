# Enhanced Input

キーボード、マウス、ゲームパッドを `Move` や `Jump` などのゲーム操作に割り当て、C++ と C# で同じ入力状態を読むためのガイドです。2026年12月1日時点の開発ソースを対象にしています。ご利用の SDK で使える機能は、そのバージョンの公開ヘッダー・変更点を確認してください。

- [Editor で入力を設定する](#editor)
- [値の型と割り当ての例](#値の型と割り当ての例)
- [C# から読む](#c-スクリプトで入力を読む)
- [C++ から読む](#c-モジュールで入力を読む)
- [入力が反応しないとき](#入力が反応しないとき)
- [旧 InputMap からの移行](#旧inputmapからの移行)

ランタイムは `Config/Input.settings` version 2 を読み込む。旧 `InputMap.settings` version 1 からは変換ツールで新形式を生成できる。旧 `SetInputContext` / C++ `SetContext` の移行手順も下記に記載する。

`InputFrame` はWindowが採取し、Game Viewのフォーカス判定を経て `GameRuntime` から `Level` へ渡る。`InputAssets` はAssetIdentity経由で定義を解決し、`EnhancedInputRuntime` がLevelごとの評価状態を持つ。C++とC#はGame Services経由で同じスナップショットを取得する。Editorの `InputConfigurationPanel` は定義の編集とPlay Levelからの診断表示を担当する。

## アセットとProject設定

- `.inputaction`: 操作ID、表示名、説明、Button / Axis1D / Axis2D / Axis3D、入力消費、Action側Modifier、Trigger。
- `.inputcontext`: Context IDと、Actionアセット参照・入力元・Pad slot・寄与X/Y/Z・Mapping側Modifierの一覧。
- `Config/Input.settings`: version 2。利用するContextアセット、その初期priorityと初期有効状態だけを保存する。Project固有のConfig / Assetsパスにも対応する。

Action IDはコードから使う意味的なID。ファイル名とは独立し、同じProject内で一意であること。Mappingは同じActionアセットを複数参照できる。参照はAssets root相対、または共通AssetIdentityのUUID。Editorで選択した参照はUUIDで保存し、既存の移動・改名基盤へ接続する。Contextを独立アセットとして複数の操作モードで再利用できる。

新規テンプレートには `Assets/Input/IA_*.inputaction`、`IMC_Gameplay.inputcontext`、`IMC_Common.inputcontext`、`IMC_Menu.inputcontext` と `Config/Input.settings` を配置する。設定ファイルがないProjectの入力アクション構成は空。エンジンが隠れたキー割り当てを生成することはない。

## Editor

1. Content BrowserのAssets内で右クリック → 作成 → Input → Input Action / Input Mapping Context。
2. 作成されたアセットを開くと、Tools → Enhanced Inputの編集Panelが開く。
3. Actionに操作ID・表示名・説明・型・Modifier・Triggerを設定する。表示名と説明は省略できる。
4. ContextにMappingを追加し、Actionアセットを選択してキー・パッド・軸と寄与 X/Y、Axis3D では X/Y/Z を設定する。Axis2D の Mapping では Add WASD で4方向を追加できる。初期MappingをWASDだけに置き換える場合は、追加後に元のMappingを削除する。W=(0,1)、S=(0,-1)、A=(-1,0)、D=(1,0)。Duplicate MappingでModifierも含めて複製できる。Search Mappingsでは表示名、操作ID、参照IDを検索できる。Actionが未選択または参照切れの場合はMappingの見出しに表示する。同一Contextで複数Actionが同じ物理入力を共有している場合と、Y寄与が最終的にXのみの型へ割り当てられている場合は、Mappingの詳細に表示する。
5. Project Mapping ContextsへContextアセットを追加し、priorityとActive at Startを指定する。
6. Save Input Changesで保存し、次のPlayから反映する。Refresh Assetsで候補を更新できる。

Mapping ContextはActionごとに折りたたんで表示する。Bindingの見出しやModifierのハンドルをドラッグすると評価順を変更できる。Capture Buttonを開いてキー、マウスボタン、ゲームパッドボタンを押すと、そのBindingに登録する。Escやキャンセルで中止できる。Undo Input EditとRedo Input Editは開いている文書の入力編集を移動し、変更の永続化はSave Input Changesで行う。

Play中は編集を無効化するが、Live InputでFocus、最上位Context、各Actionの評価値とevent bitを確認できる。Physical Inputを展開すると、Levelが受け取ったキーボード・マウスの状態と各パッドの接続状態や値を確認できる。Evaluation Traceを展開すると、有効なContextの優先順位、MappingおよびActionのModifier適用前後、消費や遮断の理由を確認できる。開いている間だけ次の評価frameに診断収集を要求する。未保存の編集がある場合は別アセットへの切り替え・Editor終了を止め、保存またはDiscard and Reloadを要求する。保存時の外部編集も検出する。Save Allへ登録済み。

Content Browserは既存の `settings.png` を代用表示する。以下のPNGを `Project/Resources/Editor/Icons` へ配置してエディタを再起動すると、作成メニューとアセット一覧のアイコンが切り替わる。

| ファイル | 用途 |
| --- | --- |
| `asset_input_action.png` | Input Action |
| `asset_input_context.png` | Input Mapping Context |

## 値の型と割り当ての例

| Action の値の型 | 用途 | 読み取り例 |
| --- | --- | --- |
| Button | ボタン操作 | `Down("Jump")` または Trigger イベント |
| Axis1D | 1 軸の量や方向 | `Value("Throttle")` |
| Axis2D | 水平移動や視点操作 | `Vector2("Move")` |
| Axis3D | 3 軸の移動や入力値 | `Vector3("Fly")` |

たとえば `Move` を Axis2D に設定し、Gameplay Context 内で WASD とゲームパッドの両方を同じ Action に割り当てます。WASD は Add WASD で設定できます。パッドは Left Stick X を `(1, 0)`、Left Stick Y を `(0, 1)` に割り当て、使う Gamepad Slot を選びます。Axis3D で上昇・下降を追加する場合は、それぞれ Z 寄与を `+1`、`-1` にします。

### メニューを開いて入力を切り替える

Gameplay と Menu を Project Mapping Contexts に登録し、Gameplay を初期有効、Menu を初期無効にします。メニュー表示時に `AddMappingContext("Menu", 100)`、閉じるときに `RemoveMappingContext("Menu")` を呼びます。Menu の Action で入力消費を有効にすると、同じボタンを使う低優先度 Context の操作を遮断できます。切り替えは次の入力フレームから反映されます。

## 評価の順序

1. Windowが採取したInputFrameを、Game Viewのfocus許可後にLevelへ渡す。
2. 保留中のContext追加・解除を反映する。priorityの大きい順、同値は設定順。
3. Mapping側Modifierを登録順で適用し、Action単位へ合成する。ButtonはOR。軸のAxis AggregationはSum（加算、既定）かStrongest（最大強度、同値ではMapping一覧の先頭）を設定できる。同じActionは最上位の有効ContextのMappingを使う。
4. Action側Modifierを登録順で適用する。
5. Triggerを評価し、全Scriptが共有する不変のframe snapshotを公開する。

`consumeInput=true`のActionへ割り当てた物理入力は下位Contextで評価しない。同じContext内のAction同士は遮断しない。押下前から予約するため、MenuのHold待機中もGameplayへキーが漏れない。Contextの有効化や優先順位変更で再び使えるようになった保持入力は、一度中立へ戻るまで新規発動しない。そのframeで新しく押したキーは受け付ける。

Modifierは Scale、Negate、Swizzle X/Y、radial Dead Zone、Normalize、Clamp Magnitude、Response Curve（指数）。Normalizeはゼロ以外のベクトルを長さ1にする。Clamp Magnitudeは指定した最大長を超えたときのみ方向を保って縮小する。既存アセットの固定上限1は Clamp Magnitude (1) と表示する。マウスdeltaへ暗黙の長さ1制限はしない。パッドの既存低レベルdead zone処理は維持する。

Trigger: Down、Pressed、Released、Hold、Tap、Chord、Double Tap。閾値は0以上1未満、Hold・Tap・Double Tapの時間は0より大きく60秒以下。時間はHostがInputFrameへ付与したdeltaSecondsを使う。同じframeを複数回読んでも進まない。フォーカス喪失・Context解除では未完了入力を取消す。

Event bit: Started=1、Ongoing=2、Triggered=4、Completed=8、Canceled=16。複数eventが同じframeに成立する場合がある。例: 短いTapの解放はTriggeredとCompleted。

Double Tapは2回の短押しが必要。最初の押下でStarted、最初の解放後はOngoing、2回目の解放でTriggeredとCompletedを発行する。Secondsは最初の押下の上限と、最初の解放から2回目の解放までの上限。時間切れ、フォーカス喪失、割り当てContextの変更でCanceledになる。唯一のバインディング元であるパッドが切断された場合も、解放の代わりに取消となる。Pause中は入力を中立として評価し、接続情報は更新する。Pause・フォーカス喪失からの復帰時に保持中のパッド入力は、中立に戻るまで発火しない。

## C# スクリプトで入力を読む

```csharp
var actions = World.ReadActions();
var move = actions.Vector2("Move");
if (actions.Triggered("Jump"))
{
    // Jump ActionのTrigger設定を満たしたときに実行。
}
if (actions.HasEvent("Charge", InputTriggerEvent.Ongoing))
{
    // Hold完了前の表示など。
}

```

Context操作はその場のsnapshotを書き換えず、次の入力frameへ適用する。Context IDまたは登録済みUUID参照を指定する。`ClearMappingContexts()`で全解除する。

入力アセットをスクリプトへ割り当てるには、`Nexus.Managed` を使う `ScriptBehaviour` のプロパティを `[Expose]` で公開します。Script を Entity にアタッチし、Details のプロパティに Content Browser から対象アセットをドラッグするか、選択ポップアップから指定します。Mapping Context も `InputMappingContextReference` で公開できます。

次の例では、Axis3D 型かつ継続入力を通知する Down Trigger を設定した Action を購読します。Axis2D 型の Action を割り当てる場合は `Vector2` で取得できます。

```csharp
[Expose]
public InputActionReference Move { get; set; }

protected override void OnEnable()
{
    if (Move.Asset.Length != 0)
        BindInputAction(Move, InputTriggerEvent.Triggered, actions =>
        {
            var direction = actions.Vector3(Move);
            // directionを使用する。
        });
}
```

購読の戻り値をDisposeすると個別解除できる。Scriptの無効化・破棄で購読が解除される。

## C++ モジュールで入力を読む

```cpp
NexusGame::Input input(servicesContext);
NexusGame::ActionFrame actions;
if (input.ReadActions(actions) == NEXUS_GAME_OK)
{
    if (actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED))
    {
        // ジャンプ処理。
    }
}
// メニューを開いたときに一度だけ追加。閉じるときに RemoveMappingContext("Menu")。
const auto result = input.AddMappingContext("Menu", 100);
```

各更新で共有snapshotを取得した後、C++の `InputActionSubscription::Dispatch(actions)` を1回呼ぶ。購読の所有者が無効になる時は `Reset()` で個別解除できる。購読の破棄時にはコールバックも破棄する。

`RemoveMappingContext` / `ClearMappingContexts`も提供する。SDKの `Public/Nexus/GameInputActions.cpp` をGame Moduleへ組み込む既存構成を使う。rawのキーボード・マウス・パッド取得APIは別途利用できる。

## 入力が反応しないとき

1. Save Input Changes で保存して Play を開始し、Game View をクリックしてフォーカスを当てます。
2. Live Input で対象 Action が表示されるか確認します。表示されない場合は Project Mapping Contexts の登録、Active at Start、Mapping の Action 参照を確認します。
3. Physical Input で押したキーやパッドの値を確認します。パッドでは接続状態と、Mapping が参照する Gamepad Slot も確認します。
4. 物理入力が届いているのに Action が反応しない場合は、Evaluation Trace で優先順位、Modifier 適用前後、入力消費・保持抑止を確認します。Action 値が変化しても Triggered が出ない場合は Trigger の条件を確認します。

## 所有と制限

- 有効な Context と Action 状態は Level／World 単位で共有します。ゲームパッドの Slot は Mapping ごとに指定できます。
- 最大32 Action、32 Context、1 Context最大256 Mapping、1 Modifier列最大16。
- 複数Triggerの合成、外部デバイスと独自Modifier / Triggerの登録、プレイヤー別Contextは未実装。
- EntityでContextを管理するInputComponentは未実装。
- Axis3DはMappingでZ寄与を設定し、C++／C#でVector3を取得できる。従来のバイナリAPI向けにはXYをAxis2Dとして投影する。
- C#の `[Expose]` で `InputActionReference` と `InputMappingContextReference` を公開すると、Detailsで対応するアセットを指定できる。UUIDが発行されたアセットは改名後も参照できる。
- C++ / C#は同じ結果を問い合わせる。ReadActionsはframe内で使い回す。C#の取得ごとのコピー・Dictionary作成は残っている。

参考: [Epic Enhanced Input](https://dev.epicgames.com/documentation/en-us/unreal-engine/enhanced-input-in-unreal-engine)。Epicのソースコードをコピーせず、既存のNexusEngineのInputFrame / AssetIdentity / Game Services / Content Browserへ接続している。

## 旧InputMapからの移行

エンジンのルートから変換ツールを実行し、新規の検証用フォルダーに出力する。

```powershell
.\Project\Tools\Project\Convert-LegacyInputMap.ps1 -LegacyFile C:\Game\Config\InputMap.settings -Destination C:\GameInputMigration
```

出力にある `Assets/Input` のアセットをプロジェクトのAssetsへコピーし、`Config/Input.settings` をプロジェクトのConfigへ配置する。導入先に同名ファイルや新形式の設定がある場合は、内容を確認して既存設定へ統合する。変換ツールは旧ファイルを読み取り、指定した新規フォルダーへ書き出す。旧APIのContext切り替え呼び出しは手順3のとおり更新する。旧軸の最大長は引き継ぐが、現在の軸値はTrigger閾値以下でも参照できる。未割当のActionはアセットとして出力し、Mappingへ追加するとRuntimeから取得できる。

手動で設定する場合は次の手順を使う。

1. 旧プロジェクトの `Config/InputMap.settings` をバックアップする。version 1の `actions` 項目ごとにInput Actionを作成し、`name` を操作ID、`type` を値型、`deadZone` をTriggerの閾値に対応させる。押下・解放・継続を従来のようにポーリングする操作はDownを使う。
2. `context` ごとにMapping Contextを作り、各 `bindings` の入力元、キーコード、Pad slot、X/Y寄与を転記する。旧設定でContextが空のActionは共通Contextに置く。旧Axis2Dの長さ上限を維持する場合は Clamp Magnitude (1) を追加する。
3. Project Mapping ContextsでGameplayと共通Contextを初期有効にする。旧 `SetInputContext` 呼び出しは、対象Contextの追加と切替前Contextの解除に更新する。Playで入力と競合を確認してから新設定を運用する。

## 検証記録（2026-11-27）

- `NexusEnhancedInputTests`: 別Asset読込、旧形式拒否、入力snapshot非消費、Context追加/解除/優先順位/消費、保持入力の再発火抑止、Hold/Tap/Chord、取消、Modifier列の順序、循環Chord拒否、UUID改名追従、公開C++ ABIが成功。
- `NexusEditorTests`: 全体回帰がexit 0。新Panelの実ImGui編集、外部変更保護、Discard、Play編集禁止を含む。
- Managed API / Bootstrapのnet48 Build成功。実Monoの複数Script・Domain reload・C# InputActionsの新しい3016-byte snapshot取得が成功。
- 新規Managed Gameplayを生成し、10個のInput Assetとversion 2設定の配置、Runtime / EditorのDebug Build、CPUゲーム起動・更新・描画抽出、Editorの3 GPU frameと正常終了を確認。
- C++の実行検証はDebug。実機パッド各機種、Release、配布SDKの発行は未実施。

主な実装は `Runtime/Input/InputAssets.*`、`InputConfiguration.*`、`Editor/Gui/Panels/InputConfigurationPanel.*`。従来の `InputMap.*` / `InputMapPanel.*` は削除した。
