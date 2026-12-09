# NexusEngine 1.10.1 の検証結果

2026-12-07、Windows x64、Release、MSVC v145。5254a63 に今回の Place Actors、Blockout、エディタアイコンの作業差分を含めてビルドしました。SDK build ID は 1fb7f596-00c1-44e1-a548-9a40e4eb6d2c です。

- Release Editor と Runtime の起動検査、SDK inventory の整合性、Blank と Basic3D のビルド・起動検査に成功しました。
- 移行検査では Levels 内の .nexusassets.json を除外し、同じ場所の旧形式 Legacy.json はレベルとして扱いました。移行と復旧後も両ファイルを保持しました。
- SDK内の大表示用アイコン17点で、24px、72px、256pxの各領域とハッシュを照合しました。Release版で全形状を使ったプレイヤー移動やすべてのDPIでの表示は未確認です。
- 公開ZIPを取得して 215487294 バイト、SHA-256 41b637917db41d3bbddff481ac26f962a573519f8cf929a0110b6244712882bf を照合しました。WebとLauncherのカタログに旧版34件と1.10.1を掲載し、既存Launcherを再利用しました。

[GitHub Release](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-5184255c3880)
