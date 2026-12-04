# NexusEngine 1.9.3 の検証結果

Windows x64 / Release / MSVC v145。ビルド元は master の `def3d5c` です。

- Installed SDK の整合性、旧版との共存、テンプレートのビルドと起動に関するテストが通過しました。
- NexusAction の検証用コピーを使い、Debug x64 のエディターで Player を human.gltf に切り替え、Viewport の描画更新とリターゲットエラーが出ないことを確認しました。Controller の分岐と Clip 検索はビルドで確認しました。
- 公開 ZIP を取得し、サイズ 212566692 バイトと SHA-256 `4edb23265d0da35a38b2dd423a37c9be2785f1357f01e64c3525a7dbd4291940` が一致しました。
- 公開カタログで 1.9.3 が先頭に表示され、従来の 29 バージョンも確認できました。既存の Launcher インストーラーを引き続き使用します。

[GitHub Release](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-be1b7096ae76)
