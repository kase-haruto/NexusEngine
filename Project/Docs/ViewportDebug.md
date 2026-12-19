## Viewport のパフォーマンス表示とデバッグメッセージ

- Viewport ツールバーの表示メニュー → **オーバーレイのテキスト**にある「パフォーマンス統計」「ゲームのデバッグメッセージ」で切り替えます。
- Terminal のセッションを **Engine Console** にして、`debug stats on`、`debug stats off`、`debug stats toggle` を使用します。メッセージ表示は `debug messages on/off/toggle` です。`debug status`（`debug list` も可）で確認できます。`/debug` から引数候補が出ます。Tab で補完し、入力済みのコマンドは Enter で実行します。
- FPS と Frame ms は Editor ホストのフレーム間隔、Update CPU ms はホストの更新時間、Render CPU ms は描画準備・コマンド発行・Present の CPU 側経過時間です。約0.25秒の平均を表示します。Render CPU の値は GPU 実行時間ではなく、Present や待ち時間を含みます。
- Viewport 左上に、エディタの警告と同じ影付き文字で表示します。計測値と Info は水色、Warning は黄、Error は赤。既定の表示時間は実時間で2秒です。色は任意の RGBA（各0〜1）、表示時間は 0.05〜60 秒、本文は UTF-8 で512バイトまで指定できます。同一クライアントから同じレベル・本文を繰り返すと表示期間を更新します。1ワールド32件まで保持し、Viewportには直近6件まで出します。Stop やワールド切替で他のワールドへは引き継がれません。別プロセスのゲーム画面には描画しません。

実際の描画性能の基準には Release x64 を使います。モニターの同期上限と描画負荷を切り分けたいときは、エディタ起動時に `--no-vsync` を指定できます。通常起動では VSync を維持します。比較するときは同じレベル・カメラ・Viewportサイズで、アセット読み込みが落ち着いてから測ります。

Terminal の **Engine Console** で `/debug vsync on`・`/debug vsync off` が使えます。`/debug vsync` または `/debug status` で現在値を表示し、`/debug vsync toggle` で反転します。再起動は不要です。変更は現在のエディタにだけ適用し、次回起動時は起動オプションに従います。

C#（`ScriptBehaviour` 内）:

```csharp
World.Debug.ViewportInfo("Grounded");
World.Debug.ViewportWarning("Physics budget exceeded", duration: 4f);
World.Debug.ViewportError("Asset missing", color: new System.Numerics.Vector4(1f, 0.35f, 0.2f, 1f));
```

C++（モジュールのサービス接続で受け取った `NexusGameServicesContextV1` を使用）:

```cpp
#include <Nexus/GameDebug.hpp>
NexusGame::Debug debug(services);
debug.ViewportInfo("Grounded");
debug.ViewportWarning("Physics budget exceeded", 4.f);
debug.ViewportError("Asset missing", 2.f, NexusGame::Debug::Color{1.f, .35f, .2f, 1.f});
```
