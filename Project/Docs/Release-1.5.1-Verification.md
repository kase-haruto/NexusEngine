# NexusEngine 1.5.1 検証記録

Windows x64 / Release / MT / v145。Launcher 1.3.2を再利用します。公開前後の実行記録は発行後に追記します。

- Debug EditorTests 全体成功。
- EmptyでC#→C++、Basic LevelでC++→C#の順にModule・Behaviourを生成し、Installed SDKを使ったRelease Editorビルドと成果物検証に成功。
- 1.5.1のInstalled Editor／RuntimeのビルドとCPU起動チェックに成功。
- Build ID: c139c7d5-1205-4958-adf3-b8f2df3009c7
- ZIP: 197017586 bytes / SHA-256: 30c5a35a2d0a4f49f7938cc11601c38b38d77432ae0c85428d3144fa8301f662
- 1.5.1のSDK同梱ツールだけで、EmptyからC#とC++のBehaviourを生成。作成前後のLevelのSHA-256が一致。
- Basic Levelから生成したRuntimeを起動。Native Game DLLとMonoベースのC#セッションが同じプロジェクトで初期化され、起動チェックが成功。

## 公開後の検証

[GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-e9a4f9e25809)と公式サイトへ公開しました。SDK全11版とLauncher 1.3.2の計12ファイルを公開URLから取得し、サイズとSHA-256を照合しました。旧SDK 10版のサイズとハッシュは従来の公開値と一致しています。Launcher 1.3.2の実アセンブリが公開一覧を読み、1.5.1をダウンロードできることも確認しました。
