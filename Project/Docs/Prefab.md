# Prefab

## 保存形式とデータフロー

`.nxprefab` は `NEXUS_PREFAB 1` と、単一ルートの Level 値アーカイブで構成する。Asset UUID は既存の `.nxmeta` と Asset registry が管理する。Prefab 内の PersistentId はローカル ID として扱う。既存の Level シリアライザーと Component Reflection を使用し、モデルやテクスチャは参照値として保存する。描画・物理・スクリプトの実行用ハンドルは各 Component の保存規則に従って除外する。

保存時は選択したルートとその子孫を一時 Level へコピーする。元の親とのリンクは切り離し、ルートのローカル TRS を保存する。保存ファイルは既存の atomic writer で公開する。

配置時は Asset UUID を解決し、形式と階層を検証する。まず全 Entity と新規 PersistentId を確保し、その後 Component、親子関係、スクリプトの公開参照を復元する。Managed スクリプトと DLL 値 Component の `EntityReference` / `ComponentReference` は保存された型情報に従って変換する。内部参照は生成先の ID に置き換わり、階層外への参照は空になる。生成に失敗した場合は追加分を破棄する。通常の Runtime 更新が完成済みの Entity を処理する。

Scene 上の各配置 Entity には、元 Asset UUID、ルートの PersistentId、ローカル ID を保存する。Asset 定義の読込は Level 所有のキャッシュを使い、ファイルの場所、更新時刻、サイズで再読込を判断する。Level を Unload するとキャッシュを解放する。

```mermaid
flowchart LR
    S["編集シーンの単一階層"] --> C["独立した保存用 Level"]
    C --> A[".nxprefab と Asset UUID"]
    A --> D["検証済みの定義 Level"]
    D --> I["Entity と新規永続 ID の確保"]
    I --> R["Component、階層、内部参照の復元"]
    R --> P["シーンまたは Play World のインスタンス"]
```

## Editor

- Outliner の単一 Entity を右クリックして **Create Prefab** を選ぶ。親の配下を含めて Project Assets のルートに保存し、元 Entity に対応情報を付ける。Outliner の行を Content Browser の Project Assets 内にあるフォルダー行、タイル、またはパンくずにドロップすると、そのフォルダーに作成できる。開いているフォルダー内の一覧の余白にドロップすると、そのフォルダーが保存先になる。ドロップ後、名前を入力して Apply を押すと保存される。複数フォルダーの統合ビューや仮想一覧では、具体的なフォルダーを選ぶ。
- Content Browser の作成メニューから、名前と Transform を持つルートだけの Prefab を作成できる。
- Content Browser から Viewport または Outliner へドラッグする。Outliner の Entity 行は親、Root 行はシーンルートになる。Viewport の配置間隔は既存のモデル配置と同じ。
- Content Browser のダブルクリックまたは Details の **Open Prefab** で独立した編集文書を開く。既存の Outliner、Details、Viewport、Undo / Redo を使う。Save では単一ルートを検証する。**Return to Scene** は未保存確認を経て元の Level を開き直す。文書切替時は Undo 履歴と選択をリセットする。
- Outliner の Prefab 行は青色で識別できる。Details から元の Asset を表示できる。元 Asset が見つからない場合も、シーンの値は保持される。
- **Duplicate Prefab Instance** はインスタンスの現在の階層と値を複製する。**Unpack Prefab** は関連付けを解除する。配置、複製、関連付け変更はシーンの Undo / Redo に含まれる。作成済みファイルは関連付けの Undo 後も Assets に残る。

## C++

```cpp
#include "Runtime/Level/Prefab.h"

NexusEngine::PrefabReference reference{assetId};
NexusEngine::PrefabPlacement placement;
placement.parent = parent;
placement.transform = localTransform;
auto result = level.Instantiate(reference, placement);
if (result) {
    const auto root = *result;
    // rootを利用する。
}
```

`PrefabPlacement` の Transform は親に対するローカル TRS。未指定時は Asset の値を使う。明示的な位置だけを指定するには `translation` を使用する。失敗時は `Result<Entity>` にエラーが返る。

## C#

```csharp
[Expose]
public PrefabReference BulletPrefab { get; set; }

var bullet = World.Instantiate(BulletPrefab, new LocalTransform
{
    Translation = position,
    Rotation = rotation,
    Scale = System.Numerics.Vector3.One
});
```

Details の Asset picker または Content Browser から参照を割り当てる。C# のワールドサービスは C++ と同じ生成処理を使用する。無効な参照や生成エラーは既存のワールド API と同様に例外になる。Play 中の生成は Play World に属する。

## インスタンスの変更とアセット更新

- **インスタンスを更新** は、配置時または前回更新時の基準、現在のインスタンス、最新のアセットを比較する。アセット側だけで変わったプロパティと階層を取り込み、インスタンスだけの変更を残す。シーンを開くときにも同じ比較を行う。
- **Prefab に適用** は、インスタンスの変更をアセットに保存し、開いているシーン内で同じアセットを使う他のインスタンスも更新する。アセットとシーンは同じ Undo / Redo 操作で戻せる。アセットが外部で変更された場合、Undo / Redo はそのファイルを上書きしない。
- **インスタンスを元に戻す** は、選択したインスタンスを最新のアセットに合わせる。配置ルートの親とローカル TRS はどの操作でもシーン側に残る。
- 同じプロパティの異なる編集や、変更された Entity の削除などは競合として報告する。競合しているインスタンスの状態は保持する。旧シーンの基準値が空でアセットとインスタンスがすでに異なる場合は、Revert で基準を作り直せる。

## Nested Prefab と Variant

Prefab 編集中に Content Browser から別の Prefab をドラッグすると、選択した親の配下に配置できる。空白にドロップした場合は文書のルートを親にする。Nested Prefab のアセット参照は保存され、親 Prefab を読み込むときに子のアセット更新を取り込む。依存関係が循環する場合は読込または保存時にエラーになる。

Content Browser で `.nxprefab` を右クリックし、**Prefab Variant を作成** を選ぶと、同じフォルダーに派生アセットを作成する。Variant の値は基底アセットから継承し、Variant 文書で編集した値を保持する。シーンの Variant インスタンスから Apply すると、参照先の Variant が更新される。

描画対象を持つ Prefab は、Content Browser のグリッドとツールチップにモデルと組み込み形状のプレビューを表示する。

## 変更ファイル

以下は `Project/` からの相対パス。

- Runtime の生成・保存・関連付け。 `Runtime/Level/Prefab.cpp`、`Runtime/Level/Prefab.h`、`Runtime/Level/Level.cpp`、`Runtime/Level/Level.h`、`Runtime/Level/LevelSerializer.cpp`、`Runtime/Level/LevelSerializer.h`、`Runtime/Level/LevelDocument.cpp`、`Runtime/Scene/Components/PrefabInstanceComponent.h`
- 型情報と言語間の生成経路。 `Runtime/Reflection/ReflectionRegistration.cpp`、`Runtime/Reflection/GamePropertyMetadata.h`、`Runtime/Reflection/TypeRegistry.h`、`Runtime/Gameplay/GameApiBridge.cpp`、`Runtime/Gameplay/GameComponentAccess.cpp`、`Public/Nexus/GameWorldControl.h`、`Managed/Nexus.Managed/GameWorldControl.cs`、`Managed/Nexus.Managed/ScriptMetadata.cs`
- Editor の文書と操作。 `Editor/Core/EditorSession.cpp`、`Editor/Core/EditorSession.h`、`Editor/Core/EditorWorkspace.cpp`、`Editor/Core/EditorWorkspace.h`、`Editor/Core/EditorWorkspaceContent.cpp`、`Editor/Services/ContentBrowserServices.h`、`Editor/Services/ContentItemRegistry.cpp`、`Editor/Services/SceneEditService.cpp`、`Editor/Services/SceneEditService.h`
- Editor の表示、ドラッグ＆ドロップ、翻訳。 `Editor/Gui/ContentBrowser/ContentBrowserMutation.cpp`、`Editor/Gui/Panels/DetailsPanel.cpp`、`Editor/Gui/Panels/DetailsPanel.h`、`Editor/Gui/Panels/OutlinerPanel.cpp`、`Editor/Gui/Panels/OutlinerPanel.h`、`Editor/Gui/Panels/UtilityPanels.cpp`、`Editor/Gui/ReflectedPropertyEditor.cpp`、`Editor/Gui/Widgets/AssetPropertyWidget.cpp`、`Resources/Editor/Localization/en.lang`、`Resources/Editor/Localization/ja.lang`
- ビルドと回帰テスト。 `NexusEngine.vcxproj`、`NexusEngine.vcxproj.filters`、`Build/NexusRuntime.vcxproj`、`Tests/NexusEcsTests.vcxproj`、`Tests/NexusEditorTests.vcxproj`、`Tests/EcsTests.cpp`、`Tests/EditorServicesTests.cpp`、`Tests/GameServicesTests.cpp`
