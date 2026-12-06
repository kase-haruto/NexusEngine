# NexusEngine 1.9.5 の検証結果

2026-12-05、Windows x64 / Release / MSVC v145。1d219e3 を基点とし、起動短縮の変更を反映した分離作業ツリーから配布用 SDK を構築しました。SDK Build ID は 9fcf1c42-2101-4e0f-bd2b-81f642859b7e です。

- SDK inventory の整合性、Blank と Basic3D の生成・ビルド・起動、Unicode パス、Engine の正確な関連付けを検証しました。
- 配布版 Editor で 130 GPU フレームの描画と正常終了を2回確認し、シェーダーキャッシュの再利用を検証しました。C#／Mono の生成プロジェクトでは Editor と Runtime の検証および Runtime の起動検査が通過しました。
- 公開 ZIP を取得し、212921892 バイトと SHA-256 `c0b5d0e1414cda3dc88dd5897c2ea11aea9dcf8fb7acd18948e661b0e644a5df` を照合しました。
- 公開カタログで 1.9.5 を先頭に含む32バージョンを確認しました。旧31版の URL・サイズ・SHA-256 と Launcher インストーラーのカタログを照合しました。
- Launcher のクリックから初回表示までの総時間、および Launcher GUI でのインストール操作は未検証です。

[GitHub Release](https://github.com/kase-haruto/NexusEngine/releases/tag/distribution-e238cec4b10d)
