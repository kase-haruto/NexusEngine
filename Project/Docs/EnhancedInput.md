# Enhanced Input

2026-11-27の開発ソース。UE Enhanced InputのAction / Mapping Context / Modifier / Triggerの分離を参考にした、NexusEngineの入力アセット方式。

旧Input Mapは廃止した。`InputMap.settings` version 1、旧設定Panel、`SetInputContext` / C++ `SetContext`、自動移行・互換読込は提供しない。既存プロジェクトの旧ファイルを自動削除せず、参照もしない。

## アセットとProject設定

- `.inputaction`: 操作ID、Button / Axis1D / Axis2D、入力消費、Action側Modifier、Trigger。
- `.inputcontext`: Context IDと、Actionアセット参照・入力元・Pad slot・寄与X/Y・Mapping側Modifierの一覧。
- `Config/Input.settings`: version 2。利用するContextアセット、その初期priorityと初期有効状態だけを保存する。Project固有のConfig / Assetsパスにも対応する。

Action IDはコードから使う意味的なID。ファイル名とは独立し、同じProject内で一意であること。Mappingは同じActionアセットを複数参照できる。参照はAssets root相対、または共通AssetIdentityのUUID。Editorで選択した参照はUUIDで保存し、既存の移動・改名基盤へ接続する。Contextを独立アセットとして複数の操作モードで再利用できる。

新規テンプレートには `Assets/Input/IA_*.inputaction`、`IMC_Gameplay.inputcontext`、`IMC_Common.inputcontext`、`IMC_Menu.inputcontext` と `Config/Input.settings` を配置する。設定ファイルがないProjectの入力アクション構成は空。エンジンが隠れたキー割り当てを生成することはない。

## Editor

1. Content BrowserのAssets内で右クリック → 作成 → Input Action / Input Mapping Context。
2. 作成されたアセットを開くと、Tools → Enhanced Inputの編集Panelが開く。
3. Actionに操作ID・型・Modifier・Triggerを設定する。
4. ContextにMappingを追加し、Actionアセットを選択してキー・パッド・軸と寄与X/Yを設定する。W=(0,1)、S=(0,-1)、A=(-1,0)、D=(1,0)。
5. Project Mapping ContextsへContextアセットを追加し、priorityとActive at Startを指定する。
6. Save Input Changesで保存し、次のPlayから反映する。Refresh Assetsで候補を更新できる。

Play中は編集を無効化するが、Live InputでFocus、最上位Context、各Actionの評価値とevent bitを確認できる。未保存の編集がある場合は別アセットへの切り替え・Editor終了を止め、保存またはDiscard and Reloadを要求する。保存時の外部編集も検出する。Save Allへ登録済み。

## 評価の順序

1. Windowが採取したInputFrameを、Game Viewのfocus許可後にLevelへ渡す。
2. 保留中のContext追加・解除を反映する。priorityの大きい順、同値は設定順。
3. Mapping側Modifierを登録順で適用し、Action単位へ合成する。ButtonはOR、軸は加算。同じActionは最上位の有効ContextのMappingを使う。
4. Action側Modifierを登録順で適用する。
5. Triggerを評価し、全Scriptが共有する不変のframe snapshotを公開する。

`consumeInput=true`のActionへ割り当てた物理入力は下位Contextで評価しない。同じContext内のAction同士は遮断しない。押下前から予約するため、MenuのHold待機中もGameplayへキーが漏れない。Contextの有効化や優先順位変更で再び使えるようになった保持入力は、一度中立へ戻るまで新規発動しない。そのframeで新しく押したキーは受け付ける。

Modifier: Scale、Negate、Swizzle X/Y、radial DeadZone、Clamp Magnitude、ResponseCurve（指数）。Clamp Magnitudeは明示指定のみ。マウスdeltaへ暗黙の長さ1制限はしない。パッドの既存低レベルdead zone処理は維持する。

Trigger: Down、Pressed、Released、Hold、Tap、Chord。閾値は0以上1未満、Hold/Tapの時間は0より大きく60秒以下。時間はHostがInputFrameへ付与したdeltaSecondsを使う。同じframeを複数回読んでも進まない。フォーカス喪失・Context解除では未完了入力を取消す。

Event bit: Started=1、Ongoing=2、Triggered=4、Completed=8、Canceled=16。複数eventが同じframeに成立する場合がある。例: 短いTapの解放はTriggeredとCompleted。

## C#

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
World.AddMappingContext("Menu", priority: 100);
// メニュー終了時: World.RemoveMappingContext("Menu");
```

Context操作はその場のsnapshotを書き換えず、次の入力frameへ適用する。Context IDまたは登録済みUUID参照を指定する。`ClearMappingContexts()`で全解除する。

## C++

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
const auto result = input.AddMappingContext("Menu", 100);
```

`RemoveMappingContext` / `ClearMappingContexts`も提供する。SDKの `Public/Nexus/GameInputActions.cpp` をGame Moduleへ組み込む既存構成を使う。rawのキーボード・マウス・パッド取得APIは別途利用できる。

## 所有と制限

- Input状態はLevel / Worldごと。複数PadのslotはMappingで指定する。LocalPlayerごとのContext所有はまだ導入していない。
- 最大32 Action、32 Context、1 Context最大256 Mapping、1 Modifier列最大16。
- 3D軸、Double Tap、Combo、任意ユーザー定義Trigger / Modifier、プレイヤー別リバインド保存、Blueprint相当のイベント購読は未実装。UEと同じ全機能を提供するものではない。
- C++ / C#は同じ結果を問い合わせる。ReadActionsはframe内で使い回す。C#の取得ごとのコピー・Dictionary作成は残っている。

参考: [Epic Enhanced Input](https://dev.epicgames.com/documentation/en-us/unreal-engine/enhanced-input-in-unreal-engine)。Epicのソースコードをコピーせず、既存のNexusEngineのInputFrame / AssetIdentity / Game Services / Content Browserへ接続している。

## 検証記録（2026-11-27）

- `NexusEnhancedInputTests`: 別Asset読込、旧形式拒否、入力snapshot非消費、Context追加/解除/優先順位/消費、保持入力の再発火抑止、Hold/Tap/Chord、取消、Modifier列の順序、循環Chord拒否、UUID改名追従、公開C++ ABIが成功。
- `NexusEditorTests`: 全体回帰がexit 0。新Panelの実ImGui編集、外部変更保護、Discard、Play編集禁止を含む。
- Managed API / Bootstrapのnet48 Build成功。実Monoの複数Script・Domain reload・C# InputActionsの新しい3016-byte snapshot取得が成功。
- 新規Managed Gameplayを生成し、10個のInput Assetとversion 2設定の配置、Runtime / EditorのDebug Build、CPUゲーム起動・更新・描画抽出、Editorの3 GPU frameと正常終了を確認。
- C++の実行検証はDebug。実機パッド各機種、Release、配布SDKの発行は未実施。

主な実装は `Runtime/Input/InputAssets.*`、`InputConfiguration.*`、`Editor/Gui/Panels/InputConfigurationPanel.*`。従来の `InputMap.*` / `InputMapPanel.*` は削除した。
