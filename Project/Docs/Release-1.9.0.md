# NexusEngine 1.9.0

Windows x64 / Release / MSVC v145。

- Enhanced Input のマッピングを Action ごとに折りたたみ、バインディングと Modifier をドラッグで並べ替えられます。キー・マウス・ゲームパッドのボタン登録、Undo／Redo、マッピング検索・複製、WASD の一括追加に対応しました。
- Play 中の入力デバッガーで、物理入力、Context の優先順位、Modifier の適用前後、消費・遮断の理由を確認できます。
- Axis3D の Z 寄与をマッピングで設定し、C++ と C# から Vector3 として取得できます。Double Tap、Normalize、軸の合成方法の選択を追加しました。
- C# の Details から入力アセットを割り当て、Action のイベントを購読できます。旧 InputMap から新形式へ移行する変換ツールもソースリポジトリで提供します。

既存プロジェクトで新しい API を利用する場合は、SDK を切り替えて再ビルドしてください。旧バイナリ API では Axis3D の XY 成分を取得できます。旧 InputMap の移行手順と設定例は [Enhanced Input ガイド](EnhancedInput.md) を参照してください。実機ゲームパッドとエディターの画面操作は手動確認項目です。
