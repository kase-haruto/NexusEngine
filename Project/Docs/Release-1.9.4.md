# NexusEngine 1.9.4

Windows x64 / Release / MSVC v145。

- Animation Studio のプレビューは専用カメラを使います。プレビュー対象の主カメラ設定が Studio の描画を妨げないようにしました。
- Studio の描画準備が済むまで Scene カメラのプレビューを維持し、Studio の描画エラーを Preview 欄にも表示します。

既存プロジェクトで使用するには、Launcher でエンジンを 1.9.4 に切り替えて GameEditor を再ビルドしてください。開発には Visual Studio C++ v145、Windows SDK、.NET SDK が必要です。Mono x64 は SDK に同梱します。

NexusAction での GUI 上の再現確認は未完了です。Studio と Scene は描画先を共有し、一度に片方を表示します。
