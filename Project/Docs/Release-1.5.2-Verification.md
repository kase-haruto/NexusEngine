# NexusEngine 1.5.2 検証記録

Windows x64 / Release / MT / v145。Launcher 1.3.2を再利用します。

- Debug EditorTests全体成功。未登録の生成型ID追加、重複拒否、Undo/Redo、Level保存と再読込を確認。
- 1.5.2 Installed Editor／RuntimeのビルドとCPU起動チェック成功。
- 1.5.2 SDKからBasic Levelを生成し、C#モジュールとBehaviour追加、Release Editorビルド、型メタデータのID、C# Runtime起動を確認。
- Build ID: 4c6d1217-b09e-43b7-81e5-30f2adb2d74d
- ZIP: 197385691 bytes / SHA-256: c7cf6af961d894cff24af0cd212b10518239af41c9237eaaca915878210891d2
- ZIP内の2,068ファイルをmanifestのSHA-256と照合。

## 公開後の検証

[GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-d7142f347bff)と公式サイトへ公開しました。SDK全12版とLauncher 1.3.2の計13ファイルを公開URLから取得し、サイズとSHA-256を照合しました。旧SDK 11版のサイズとハッシュは従来の公開値と一致しています。Launcher 1.3.2の実アセンブリが公開一覧を読み、1.5.2をダウンロードできることも確認しました。
