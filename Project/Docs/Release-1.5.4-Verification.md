# NexusEngine 1.5.4 検証記録

- Debug EditorTests成功。実行モード分岐、Play前準備の待機とStopによる取消経路を確認。
- Mono向けのC#ビルドと型メタデータ生成を、Play前と同じBuild-Scripts.ps1で確認。
- Installed SDKのRelease Editor／Runtimeのビルドと起動チェックに成功。
- Build ID: 07936092-478d-4ffe-a9c6-666a69c9b0d6
- ZIP: 197127129 bytes / SHA-256: e4e5f578b54276fad52583479da02120f26a14ca3743852c9429052dc9df2477

適用時に型メタデータを入れ替えるため、編集プロパティのUndo／Redo履歴はリセットされます。Levelの編集内容と未保存状態は保持します。個別のC#コンパイルおよびEditorコマンドの分岐は検証しましたが、実画面でのクリックからPlay開始までの通し操作は未検証です。

## 公開後の検証

[GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-297ae1d900a7)と公式サイトへ公開しました。SDK全14版とLauncher 1.3.2の計15ファイルを公開URLから取得し、サイズとSHA-256を照合しました。旧SDK 13版のサイズとハッシュは従来の公開値と一致しています。Launcher 1.3.2の実アセンブリが公開一覧を読み、1.5.4をダウンロードできることも確認しました。
