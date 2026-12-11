# NexusEngine 2.0.0

Windows x64 向け Release SDK。ビルドには MSVC v145 を使用します。

- Material Editor を刷新しました。GPU プレビュー、Material Graph、Material Function、Material Instance、保存前の Undo／Redo に対応します。
- Unlit、透過、Alpha Clip を統合し、World／Object Aligned 投影と PBR Texture Set を追加しました。Graph は Cook 済み DXIL を利用でき、DXR 用 Custom HLSL も指定できます。
- C++／C# から公開 Graph パラメータを取得・設定・リセットできます。Animation Studio では材質スロット単位で数値・色を補間し、Boolean やテクスチャをキー時刻で切り替えられます。
- Engine Content の標準材質・テクスチャをプロジェクトへ複製せず参照でき、ゲームのパッケージには参照された依存ファイルを同梱します。

## 移行

Launcher から 2.0.0 を選択し、エディタとゲームを再ビルドしてください。既存のアニメーションクリップを読み込めます。材質トラックを追加したクリップは .nxanim v5 で保存されるため、旧 SDK と併用する場合は更新前のファイルを保管してください。

Graph の公開 Sampler は Linear／Point と Repeat／Clamp の組み合わせに対応します。長時間の GPU 性能計測は今回の検証範囲に含みません。
