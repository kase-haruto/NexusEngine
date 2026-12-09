# NexusEngine 1.10.0 配布検証

2026-12-07（JST）。Windows x64、Release、MSVC v145、静的 CRT（MT）。

- ソースコミットは 5254a634192e45f095cef72d64e98fc40c642e47。SDK build ID は bb2ba11b-ef31-4f0c-8546-41396582129f。
- Installed SDK の整合性検査、Unicode パスの blank / basic-3d テンプレートのビルド・起動、Web テスト 6 件に合格。
- RTX 3060 Ti で、開発ビルドの --animation-dxr、--gi、--ddgi、--baked が通過。配布用エディターでも Animation System Demo のレイトレース影で 100 フレーム、RTGI 選択時に 60 フレームを描画して正常終了。大規模シーンでの性能は未計測。
- GitHub の公開 URL から SDK ZIP を取得し、サイズ 215113642 バイトと SHA-256 b42d56013398c8e73f74742c817908f59abf792026357712ba0def14ce9a0f70 を照合。
- 本番カタログの先頭は 1.10.0。旧 SDK 33 版を保持し、既存の Launcher セットアップを再利用。

[公式ダウンロード](https://nexus-engine.nexus-engine-website.workers.dev/) · [GitHub Releases](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-5796935abd3e) · [SDK ZIP](https://github.com/kase-haruto/NexusEngine/releases/download/distribution-5796935abd3e/nexus-1.10.0-Release.zip)
