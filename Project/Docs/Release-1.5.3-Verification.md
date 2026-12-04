# NexusEngine 1.5.3 検証記録

Windows x64 / Release / MT / v145。Launcher 1.3.2を使用します。

- Details表示変更を含むDebug EditorTestsが成功。
- C#／C++のソース生成・複製テストが成功。
- 新しいC# BehaviourとManaged Gameplayサンプルを、1.5.2のNexus.Managed.dllを参照するnet48プロジェクトでコンパイル。短い属性名と Debug.Log を確認。

- Installed SDKのRelease Editor／Runtimeのビルドと起動チェックに成功。
- Build ID: efed4f29-588e-4790-86ea-b85b5f0d7cd2
- ZIP: 196847283 bytes / SHA-256: 1f52752c2e052d13af18340ffe1a013c08a221e3c1ed138962f31e6d27b752db

## 公開後の検証

[GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-7ed4098af1d1)と公式サイトへ公開しました。SDK全13版とLauncher 1.3.2の計14ファイルを公開URLから取得し、サイズとSHA-256を照合しました。旧SDK 12版のサイズとハッシュは従来の公開値と一致しています。Launcher 1.3.2の実アセンブリが公開一覧を読み、1.5.3をダウンロードできることも確認しました。
