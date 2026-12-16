# Content Browser Icon List

操作用画像には [Material Symbols](https://fonts.google.com/icons) と独自の図柄を使用します。アセット用の PNG は 336×260 px のアトラスです。24、72、256 px の領域をフレームバッファの実表示サイズで切り替えます。選択時はテーマの CheckMark 色を使います。

配置先はソースの Project/Resources/Editor/Icons/、SDK の Data/Resources/Editor/Icons/ です。SVG・出典と色は IconSources.json に記録します。

モデル、テクスチャ、プレハブはプレビューがあれば優先します。シーンは asset_level、フォルダーは asset.folder、未登録形式は file です。C++、ヘッダー、C# は source_cpp、source_header、source_csharp で区別します。

| Icon ID | 用途 | 図柄 | 実ファイル名 | サイズ | 色 | 表示箇所 |
|---|---|---|---|---|---|---|
| `back` | back | `arrow_back` | `back.png` | 76×104 | `#B4BFCE` | Content Browser |
| `forward` | forward | `arrow_forward` | `forward.png` | 76×104 | `#B4BFCE` | Content Browser |
| `folder_up` | folder_up | `drive_folder_upload` | `folder_up.png` | 76×104 | `#DFB660` | Content Browser |
| `add` | add | `add_circle` | `add.png` | 76×104 | `#63BE94` | Content Browser |
| `import` | import | `file_upload` | `import.png` | 76×104 | `#62B9C5` | Content Browser |
| `save` | save | `save` | `file.save.png` | 76×104 | `#63BE94` | Content Browser |
| `save_all` | save_all | `library_add_check` | `save_all.png` | 76×104 | `#63BE94` | Content Browser |
| `refresh` | refresh | `refresh` | `refresh.png` | 76×104 | `#78ADE3` | Content Browser |
| `filter` | filter | `filter_list` | `filter.png` | 76×104 | `#78ADE3` | Content Browser |
| `search` | search | `search` | `search.png` | 76×104 | `#B4BFCE` | Content Browser |
| `settings` | settings | `tune` | `settings.png` | 336×260 | `#B4BFCE` | Content Browser |
| `view_grid` | view_grid | `grid_view` | `view_grid.png` | 76×104 | `#78ADE3` | Content Browser |
| `view_list` | view_list | `view_list` | `view_list.png` | 76×104 | `#78ADE3` | Content Browser |
| `view_details` | view_details | `table_rows` | `view_details.png` | 76×104 | `#78ADE3` | Content Browser |
| `sort_ascending` | sort_ascending | `arrow_upward` | `sort_ascending.png` | 76×104 | `#B4BFCE` | Content Browser |
| `sort_descending` | sort_descending | `arrow_downward` | `sort_descending.png` | 76×104 | `#B4BFCE` | Content Browser |
| `folder` | folder | `folder` | `asset.folder.png` | 336×260 | `#DFB660` | Content Browser |
| `folder_open` | folder_open | `folder_open` | `asset.folderOpen.png` | 336×260 | `#DFB660` | Content Browser |
| `favorite` | favorite | `star` | `favorite.png` | 76×104 | `#DFB660` | Content Browser |
| `collection` | collection | `collections_bookmark` | `collection.png` | 76×104 | `#B191DA` | Content Browser |
| `project` | project | `deployed_code` | `project.png` | 76×104 | `#78ADE3` | Content Browser |
| `content` | content | `folder_special` | `content.png` | 76×104 | `#DFB660` | Content Browser |
| `source` | source | `folder_code` | `source.png` | 336×260 | `#62B9C5` | Content Browser |
| `plugin` | plugin | `extension` | `plugin.png` | 76×104 | `#B191DA` | Content Browser |
| `file` | file | `draft` | `file.png` | 336×260 | `#B4BFCE` | Content Browser |
| `asset_model` | asset_model | `view_in_ar` | `asset.model.png` | 336×260 | `#78ADE3` | Content Browser |
| `asset_texture` | asset_texture | `image` | `asset.texture.png` | 336×260 | `#62B9C5` | Content Browser |
| `asset_material` | asset_material | `palette` | `asset_material.png` | 336×260 | `#B191DA` | Content Browser |
| `asset_level` | asset_level | `map` | `asset_level.png` | 336×260 | `#63BE94` | Content Browser |
| `asset_prefab` | asset_prefab | `widgets` | `asset_prefab.png` | 336×260 | `#78ADE3` | Content Browser |
| `asset_animation` | asset_animation | `animation` | `asset_animation.png` | 336×260 | `#DDA06A` | Content Browser |
| `asset_curve` | asset_curve | `show_chart` | `asset_curve.png` | 336×260 | `#62B9C5` | Content Browser |
| `asset_audio` | asset_audio | `audio_file` | `asset_audio.png` | 336×260 | `#DFB660` | Content Browser |
| `asset_shader` | asset_shader | `code_blocks` | `asset_shader.png` | 336×260 | `#B191DA` | Content Browser |
| `source_cpp` | source_cpp | NexusEngine | `source_cpp.png` | 336×260 | `#78ADE3` | Content Browser |
| `source_header` | source_header | NexusEngine | `source_header.png` | 336×260 | `#62B9C5` | Content Browser |
| `source_csharp` | source_csharp | NexusEngine | `source_csharp.png` | 336×260 | `#B191DA` | Content Browser |
| `open` | open | `open_in_new` | `open.png` | 76×104 | `#78ADE3` | Content Browser |
| `rename` | rename | `edit` | `rename.png` | 76×104 | `#DFB660` | Content Browser |
| `duplicate` | duplicate | `file_copy` | `duplicate.png` | 76×104 | `#78ADE3` | Content Browser |
| `delete` | delete | `delete` | `delete.png` | 76×104 | `#E87978` | Content Browser |
| `copy` | copy | `content_copy` | `copy.png` | 76×104 | `#B4BFCE` | Content Browser |
| `move` | move | `drive_file_move` | `move.png` | 76×104 | `#78ADE3` | Content Browser |
| `copy_path` | copy_path | `link` | `copy_path.png` | 76×104 | `#62B9C5` | Content Browser |
| `explorer` | explorer | `folder_managed` | `explorer.png` | 76×104 | `#DFB660` | Content Browser |
| `code_editor` | code_editor | `terminal` | `code_editor.png` | 76×104 | `#B191DA` | Content Browser |
| `references` | references | `call_received` | `references.png` | 76×104 | `#62B9C5` | Content Browser |
| `dependencies` | dependencies | `account_tree` | `dependencies.png` | 76×104 | `#B191DA` | Content Browser |
| `reimport` | reimport | `published_with_changes` | `reimport.png` | 76×104 | `#62B9C5` | Content Browser |
| `dirty` | dirty | `edit_note` | `dirty.png` | 76×104 | `#DFB660` | Content Browser |
| `warning` | warning | `warning` | `warning.png` | 76×104 | `#DFB660` | Content Browser |
| `error` | error | `error` | `error.png` | 76×104 | `#E87978` | Content Browser |
| `loading` | loading | `progress_activity` | `loading.png` | 32×32 | `#78ADE3` | Content Browser |
| `missing` | missing | `broken_image` | `missing.png` | 76×104 | `#E87978` | Content Browser |
| `lock` | lock | `lock` | `lock.png` | 76×104 | `#B4BFCE` | Content Browser |
| `info` | info | `info` | `info.png` | 76×104 | `#78ADE3` | Content Browser |
| `asset_input_action` | Input Action | NexusEngine | `asset_input_action.png` | 336×260 | `#6DD7CD` | Content Browser |
| `asset_input_context` | Input Context | NexusEngine | `asset_input_context.png` | 336×260 | `#6DADEB` | Content Browser |
| `asset_material_instance` | マテリアルインスタンス | NexusEngine | `asset_material_instance.png` | 336×260 | `#EBB56E` | Content Browser |
| `asset_material_function` | マテリアル関数 | NexusEngine | `asset_material_function.png` | 336×260 | `#E496C8` | Content Browser |
| `asset_material_template` | マテリアルテンプレート | NexusEngine | `asset_material_template.png` | 336×260 | `#E2AD68` | Content Browser |
| `asset_pbr_set` | PBRテクスチャセット | NexusEngine | `asset_pbr_set.png` | 336×260 | `#EDC174` | Content Browser |
| `asset_animator` | Animator | NexusEngine | `asset_animator.png` | 336×260 | `#9CD68D` | Content Browser |
| `asset_timeline` | Timeline | NexusEngine | `asset_timeline.png` | 336×260 | `#74C9A4` | Content Browser |

## 差し替え方

上表の実ファイルを同じ名前で置き換えるだけで反映します。一覧の寸法と各領域の配置を維持してください。PNGの追加・変更・削除は既存のOS通知と非同期decodeで実行中にも反映します。通知が利用できない場合や退役画像の上限に達した場合は再起動してください。

今回はPNGに色を含め、`IconSources.json`の`monochrome`をfalseにしています。テーマ色で描画したい場合は`IconTheme.json`に`{"search": true}`のように実ファイルの拡張子なしの名前を指定します。色をそのまま使う場合はfalseです。このJSONも実行中に再読込します。

GPU資源はImGuiRendererが所有し、Panelでは画像パスやDescriptorを扱いません。差し替えた旧Texture／SRVはGPU idle後のShutdownまで保持します。登録128画像・退役128画像の上限を維持し、UIごとの重複ロードは行いません。

## 出典

公式サイト: https://fonts.google.com/icons

公式配布元: https://github.com/google/material-design-icons

固定commit: `10ecc14790612ca8fd164e3f4ffe9c16fc50d5b7`。

各SVGのURL、Symbol名、色、出力サイズ、SHA-256は`IconSources.json`へ記録。Apache-2.0のライセンス本文は`MaterialSymbols.LICENSE.txt`を同梱しています。今回適用した画像は56枚、対応IDの画像未配置は0件です。
