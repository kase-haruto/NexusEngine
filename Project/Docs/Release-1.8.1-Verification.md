# NexusEngine 1.8.1 配布検証

Windows x64 / Release / MT / MSVC v145。

- 直前の機能検証を再利用した。Roslyn の補完・診断・XML ホバー、Installed SDK の Mono Release Runtime の実ブレークポイントと Step Over、CoreCLR の実行と Reload、C++／C#／Hybrid のビルドを確認済み。
- VS Code の実画面、CoreCLR のデバッガー接続、Visual Studio と Rider の操作は未検証。
- Installed SDK の Release ビルドと起動検査に合格した。SDK Build ID は `65821c63-1f88-4475-960e-afbffc26631e`。
- ZIP は 199,566,040 バイト。SHA-256 は `2f31ce92f8c2f895a7eaa8258a7168f3a193593f85716ef7d82eeedd82f87d70`。
- SDK は `7085a7f207ae49bb65ee2735966d48afb50ff85e` に C# 開発環境のローカル変更を加えた作業ツリーからビルドした。配布タグが指すリモートのコミットは `938c3cdd58150fe868c561deecccdb13fa04e54f`。
- 公式サイトと Launcher 用の公開カタログに 1.8.1 が反映された。旧 SDK 21 版を含む全 22 版を保持し、公開 ZIP をダウンロードして SHA-256 とサイズが一致した。
