# NexusEngine 1.9.4 の検証結果

2026-12-05、Windows x64 / Release / MSVC v145。SDK のビルド元は master の 166f928 です。

- 配布用 Runtime と Editor の起動、SDK inventory の整合性、および Blank と Basic3D のビルド・起動検査が通過しました。
- 開発側では Animation Studio と固定カメラを含む Editor 回帰テストが通過しました。NexusAction の GUI 上での再現確認は未完了です。
- 公開 ZIP のサイズは 212543424 バイト、SHA-256 は 9e346d2ebd30eede044389d19b075389a53f574b0bd384410ca3c630876a5031 です。公開 URL から取得したファイルで両方を照合しました。
- サイトと Launcher カタログで 1.9.4 が先頭に表示され、旧版を含む 31 バージョンを確認しました。既存 Launcher インストーラーを再利用しています。

[GitHub Release](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-9bc2c9b29647)
