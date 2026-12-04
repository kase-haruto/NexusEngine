# NexusEngine 1.9.2

Windows x64 / Release / MSVC v145。ビルド元: master `d078ae0ae134f5305662ee02005ae07a6714f5f7`。

- Play 中に Details からプロパティを編集できるようにしました。Runtime Changes パネルで変更を確認し、選んだ変更を編集シーンに反映できます。
- C# のインスペクター表示とシリアル化を調整する属性を追加しました。フィールド名を変更する場合は、旧名を `FormerlySerializedAs` で指定できます。
- Prefab の利用手順をドキュメントに追加しました。

既存のプロジェクトで新しい SDK を使う場合は、エンジンを切り替えて再ビルドしてください。開発には Visual Studio C++ v145、Windows SDK、.NET SDK が必要です。Mono x64 は SDK に同梱します。

GPU やエディター画面を使う手動操作の確認は自動テストの対象外です。
