# NexusEngine 1.8.0

Windows x64 / Release / MT / MSVC v145。

- コンテンツブラウザーで C#・C++ の種類カードをダブルクリックし、一覧上で名前を確定してソースを作成できます。C++ のペアと Behaviour の登録情報は同じ名前で生成されます。
- 同じモジュール内で Behaviour から使うクラスに加え、C++ のヘッダーと実装ファイルを個別に作成できます。ネストしたソースフォルダーを使う新規 C++ モジュールにも対応します。
- C# の `[Expose]` に加え、C++ Behaviour のヘッダーにも Details へプロパティを公開するマクロの例を出力します。
- Enhanced Input、C# 開発支援、Outliner・Details・Viewport の変更を統合しました。

新しい SDK を選択したゲームプロジェクトは再ビルドしてください。新規 Behaviour の型を読み込むには、ビルド後にエディターを開き直します。開発には MSVC v145、Windows SDK、.NET SDK を使用します。Mono Runtime は SDK に同梱しています。

既存プロジェクトのエンジン関連付けは自動変更されません。旧版から移行する場合の Enhanced Input については [移行手順](EnhancedInput.md) を参照してください。
