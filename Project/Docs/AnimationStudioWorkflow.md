# Animation Studio とスクリプト制御

Animation Studio が編集する共有アセットは Clip（`.nxanim`）、Controller（`.nxcontroller`）、Timeline（`.nxtimeline`）です。Clip のキーフレーム、骨格の Pose、Timeline シーケンスは既存の各評価器を使います。

- **Clip** は単体の動きやプロパティ変化を定義します。歩行、攻撃、ライトの色変化などを個別に作り、ほかのアセットから参照できます。
- **Controller** は Entry、各ステート、パラメータと遷移条件を定義します。例えば Speed から Idle／Walk／Run を選び、必要に応じて複数の Clip をブレンドします。
- **Timeline** は複数の Clip や Entity の有効化を時刻とトラックで並べます。演出など、いつ何を再生するかが決まっているシーケンスを作ります。

## サンプルで遷移を試す

1. 同梱の Animation System Demo を開き、Animation Studio の Controller モードで `Controllers/Target.nxcontroller` を開きます。
2. Preview Settings の **Mesh** で `Target.gltf` を選びます。このサンプルはターゲットの骨格に合わせて Clip をリターゲットします。
3. 左の Preview で再生し、**Preview Parameters** の **Wave** を押すと、Locomotion から Wave へ 0.2 秒でブレンドします。Wave が一周すると Locomotion に戻ります。
4. 遷移が起きない場合は、再生が一時停止していないか、Locomotion → Wave の条件が `Wave / True` かを確認します。`Speed` は Locomotion の中で Idle と Walk をブレンドする値です。

## 編集とプレビュー

1. Animation Studio の Clip、Controller、Timeline を切り替えます。各モードは最後に開いたアセットを復元します。開くメニューで同じモードの別アセットや未保存のドラフトも選べます。Content Browser と SkeletalAnimation の Details からも開けます。
2. アセット名の `*` は現在の変更を示します。Undo と Redo の履歴はアセットごとに保持されます。別名保存は Assets 内の未使用パスを指定します。Editor の終了時にすべての未保存ドラフトを確認します。
3. プレビューを有効にすると、Studio 内の Preview Viewport に専用インスタンスが 1 体表示されます。Preview Mesh で glTF／GLB を選択またはドロップします。空欄では Clip のソース Mesh、または球体を使います。通常の Scene はプレビュー中も編集できます。右ドラッグで回転、中ドラッグで移動、ホイールでズームし、Focus Model で対象を中心に戻せます。Grid と Bones はプレビュー専用です。Timeline で複数の対象を使う場合は、Preview Track Target から同時に確認する 1 体を選択します。Clip と Timeline はシークバーと 1/60 秒送りで位置を確認できます。
4. Controller は State ノードから名前、Clip、速度、ループを編集します。ブレンドツリーの詳細は State Settings にあります。リンクにカーソルを置くと遷移方向と条件が表示され、ダブルクリックすると条件・ブレンド時間・Exit Time・優先順位を編集できます。優先順位は既存の遷移配列と評価順に対応します。
5. Preview Parameters の値は保存されません。選択 Entity が現在編集中の Controller を使っている場合、プレビューまたは Editor 内の実行中に、グラフでアクティブなステートと遷移先を確認できます。

`AnimationStudioDraft` は保存対象と Undo 履歴を持ち、`AnimationStudioDocument` はドラフトとプレビュー操作を担当します。`EditorSession` が空のプレビュー Level を作成し、Studio が停止まで所有します。通常 Level の Entity や選択を借用しないため、同じ構築経路で将来の Material Preview に球体を配置できます。Editor は Scene と Studio の描画スナップショットをそれぞれ抽出します。Studio は固定カメラプレビュー用の二次レンダーターゲットを借用し、稼働中は固定カメラ表示に優先します。Renderer と Descriptor の所有権は既存の描画基盤にあり、Studio 停止時に二次描画を解除します。既存形式を維持し、パラメータ名の更新はブレンドツリーと遷移条件に同じ Undo 操作で反映します。共通 Node Editor の利用方法と新規ノードの基本形は [Node Editor](NodeEditor.md) を参照してください。

Studio と固定カメラの 3D プレビューは共通の床プリセットを使います。Y=0 にグレーのタイル模様を描き、1 m ごとの目盛りと 10 m ごとの主線を表示します。Studio の Grid をオフにすると目盛りが消え、床は表示されます。床はシェーダーで描画するため、Level の Entity やマテリアルには保存されません。

Studio は左列にプレビュー映像・再生操作・Preview Parameters、右列に Clip、Controller、Timeline の編集領域を表示します。Mesh や床の設定は左列の Preview Settings にあります。プレビュー映像上の右ドラッグ、中ドラッグ、ホイールはカメラ操作に使います。右列は独立してスクロールできます。

Controller ではキャンバス上のホイールでカーソルを中心にズームし、キャンバスの外側ではパネルをスクロールします。`−`、`+`、`100%` でもズームできます。パラメータは Details の Parameters から追加し、名前、型、既定値を編集できます。ドックの幅が狭いときは Graph と Details を切り替えます。実行時に試す値は左の Preview Parameters で操作します。

グラフの空白を右クリックするとステートの追加、Parameters の表示、全体表示を選べます。ステートの右クリックでは Details の表示、Entry の設定、複製、削除が行えます。遷移リンクの右クリックでは遷移ルールの編集と削除が行えます。

Details の Selection には選択した State または Transition が表示されます。Parameters は専用タブにあり、名前のコピーと既定値の編集ができます。該当する Preview／Play インスタンスがあれば、その入力値も読み取り専用で表示します。アセット名のボタンで選択でき、右クリックから Content Browser での表示や参照解除を行えます。

Blend 1D／2D では番号付きマーカーをドラッグするか、Motion テーブルで Threshold／X・Y を編集します。入力値は白い輪で、各 Motion の重みはマーカーの大きさとテーブルの百分率で表示します。描画側は Runtime と共通の評価処理を使います。Preview と Details の境界はドラッグで調整でき、列幅は ImGui のレイアウト設定に保存されます。

ツールバーは `file.new.png`、`open.png`、`save.png`、`file.saveAs.png`、`back.png`、`forward.png` を既存のアイコン登録から使用します。Validate、Preview、Settings の専用アイコンを追加する場合のファイル名は `animation.validate.png`、`animation.preview.png`、`animation.settings.png` を想定しています。

## C++

```cpp
auto* animation = actor.GetComponent<SkeletalAnimationComponent>();
if(animation) {
    const auto controller = level.Animations().Controller(animation->controllerAsset);
    if(controller && animation->PlayState(**controller, "Idle")) {
        animation->controller.SetFloat("Speed", movementSpeed);
        animation->controllerParameters = animation->controller.Parameters();
    }
    if(attackRequested) {
        animation->CrossFadeClip("Animations/Attack.nxanim", 0.15f, 1.0f, false);
    }
    if(animation->directPlayback && animation->playback.IsCompleted()) {
        animation->UseController();
    }
}
if(auto* propertyAnimation = actor.GetComponent<KeyframeAnimationComponent>()) {
    propertyAnimation->PlayClip("Animations/LightPulse.nxanim");
    propertyAnimation->Pause();
    propertyAnimation->Resume();
}
if(auto* timeline = actor.GetComponent<TimelinePlayerComponent>()) {
    timeline->timelineAsset = "Animations/Intro.nxtimeline";
    timeline->Restart();
}
```

例えば Idle、Walk、Run に異なる速度の条件を付けると、`Speed` の変更により Controller に定義した優先順位で遷移します。手動でステートを選ぶ場合は `PlayState` を使用します。C++ の通知は Level の `Animations().SetEventHandler` で受け取れます。ハンドラーの所有者を破棄するときは空のハンドラーに更新してください。

## C#

```csharp
protected override void OnEnable()
{
    BindAnimationNotify(OnAnimationNotify);
    if (Entity.TryGetComponent<SkeletalAnimation>(out var animation))
        animation.PlayState("Idle");
}

protected override void OnUpdate(float deltaTime)
{
    if (Entity.TryGetComponent<SkeletalAnimation>(out var animation))
    {
        animation.SetFloat("Speed", movementSpeed);
        if (attackRequested)
        {
            animation.Loop = false;
            animation.CrossFadeClip("Animations/Attack.nxanim", 0.15f);
        }
        else if (animation.IsFinished)
            animation.UseController();
    }
}

private void OnAnimationNotify(string name)
{
    if (name == "Footstep")
        PlayFootstepSound();
}

private void RestartLight()
{
    if (Entity.TryGetComponent<KeyframeAnimation>(out var animation))
    {
        animation.PlayClip("Animations/LightPulse.nxanim");
        animation.SetNormalizedTime(0.25f);
    }
}

private void RestartIntro()
{
    if (Entity.TryGetComponent<TimelinePlayer>(out var timeline))
    {
        timeline.Asset = "Animations/Intro.nxtimeline";
        timeline.Restart();
    }
}
```

Clip Editor の Event 欄で通知名と時刻を編集できます。マーカーの通過は Runtime が計算します。シークや停止中の評価は新しい通知を発生させません。逆向きの通知は Runtime の `reverseEvents` 設定に従います。C# の購読は同じ Entity の直前の評価結果を次のスクリプト更新で受け取り、無効化・破棄・リロード時に解除されます。

`CurrentState` は Controller の遷移元、`NextState` は遷移先です。`CurrentClip` と `NormalizedTime` は Controller の最も重いサンプルを参照します。直接再生の `IsFinished` はループなしの Clip が終端に達した状態です。`IsPlaying` は再生要求を示します。 `SetTime` は速度適用前の経過秒を指定し、`SetNormalizedTime` は等速の直接再生で Clip 上の位置を指定します。`UseController` は Entry から再開します。

## 実装箇所と残件

今回の Details UI 変更は次の実装に分かれます。

| ファイル | 変更 |
| --- | --- |
| `AnimationStudioPanel.h/.cpp` | 選択別 Details、Parameters タブ、参照名表示、Motion テーブル、Blend 可視化、プレビューのアイコン操作 |
| `PropertyWidgets.h/.cpp` | Reflection に依存しない、ラベルと入力を並べる共通 PropertyTable |
| `NodeEditor.h/.cpp` | 有向リンクの矢印、ズーム時の最小フォント、グリッドのコントラスト調整 |
| `ContentBrowserServices.h`、`ContentBrowserPanel.cpp`、`EditorWorkspaceContent.cpp` | 参照元から主 Content Browser に移動し、対象を選択する共有経路 |
| `AnimationControllerPlayer.h` | エディタが既存のブレンド重み評価を使うための公開宣言 |
| `AnimationStudioTests.cpp` | 幅を変更した Controller Details と Blend 2D のサンプル重みの検証 |

Controller の保存形式とスクリプト API は従来どおりです。Preview／Details の表示切り替えはセッション内で保持し、列幅には ImGui の保存設定を使います。今回追加した一部の固定ラベルの英日翻訳と、すべての表示幅での手動確認は残っています。再生・停止・削除などのアイコンには既存 PNG を使っており、追加が必須の PNG はありません。

- `AnimationStudioDocument`、`AnimationStudioPanel`、`EditorWorkspace` は編集履歴、アセット切り替え、グラフとプレビュー操作を扱います。
- `NodeEditor` は任意のリンク色を利用側から指定可能にしました。グラフの意味と保存は利用側が所有します。
- `AnimationRuntime`、`AnimationControllerPlayer`、各 Animation Component、`GameComponentAccess`、`GameAnimation.cs`、`ScriptBehaviour.cs` が再生制御と通知を扱います。
- Timeline の複数キー編集、共通グラフのコピー／ペースト・コメント領域、一時 Override からの自動復帰は残件です。
- C# の通知購読は有効なスクリプトの各更新に対応します。非アクティブ期間の通知の蓄積、専用の再生完了イベント、Controller や速度カーブ付き Clip への正規化位置指定は残件です。

## 関連資料

- [C# スクリプト入門](CSharpScriptingGuide.md)
- [ゲーム開発 API リファレンス](GameApiReference.md)
- [Curve Editor の仕様](NexusEngine_CurveEditor_Spec.md)
- [共通 Node Editor の利用方法](NodeEditor.md)
- [アニメーションシステムの設計資料（1.4.1）](AnimationSystemREADME.md)

## 検証結果

- Debug x64 の Editor と `NexusEditorTests` をビルドし、Editor の回帰テストが全件通過しました。未保存ドラフトの復元、Undo、別名保存の上書き拒否、逆再生シーク、元シーンの分離、PIE 中の Notify の読み取りを確認しました。
- Animation System Demo の複製を使い、Editor の GPU 初期化、3 フレームの描画、正常終了を確認しました。この試験は Studio の手動操作や GPU リソースリークの計測を含みません。
- .NET 10 と Mono（net48）のビルドが通過し、DLL と XML が配布用ファイル一覧に含まれることを確認しました。C# の例は生成 DLL に対してビルドし、C++ の例は MSVC の構文チェックを通過しました。C# の通知コールバックを実ゲーム内で実行する試験は残っています。
