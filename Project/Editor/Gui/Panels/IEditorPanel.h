#pragma once
#include <string_view>
#include <array>

namespace NexusEngine {
class EditorSession;
class Level;
class Entity;
struct InputFrame;
class SelectionService;
class PropertyEditService;
class TypeRegistry;
class PropertyDrawerRegistry;
class LocalizationService;
class EditorCommandRegistry;
class SceneEditService;
class AssetPropertyWidget;
class AssetCatalog;
class CollisionLayerEditor;
class CurveEditDocument;
class ContentBrowserServices;
class SourceCreationService;
class ViewportSession;
struct EditorContext {
    EditorSession& session; //< 既存編集documentの非所有参照
    SelectionService& selection; //< 全Panel共通の選択
    PropertyEditService& properties; //< Undo付き値編集
    const TypeRegistry& types; //< Runtimeの型記述
    const PropertyDrawerRegistry& drawers; //< Editorの描画拡張
    const LocalizationService& text; //< UTF-8翻訳
    const EditorCommandRegistry& commands; //< 操作要求の送信先
    SceneEditService& sceneEdits; //< 共通履歴に接続する構造編集
    AssetPropertyWidget* assets = nullptr; //< Application接続時にAsset編集を有効にする
    AssetCatalog* sources = nullptr; //< Workspace所有のSource範囲。drop時に外部パスと未登録型を拒否する
    CollisionLayerEditor* collisionLayers = nullptr; //< Project共通のPhysics設定と履歴
    AssetCatalog* content = nullptr; //< Assets root。用途別pickerが安全な相対参照を選ぶ
    CurveEditDocument* curves = nullptr; //< 任意の汎用Curve編集context。Runtime componentを所有しない
    ContentBrowserServices *browser = nullptr; //< Asset選択・文書保存・依存情報の共有窓口
    SourceCreationService* sourceCreation = nullptr;
    std::string_view propertyFilter; //< Inspector内だけの表示filter。RuntimeのMetadataは変更しない
    const InputFrame* editorInput = nullptr; //< パネル描画中だけ有効な、Windowから採取した入力。
    const ViewportSession* viewport = nullptr; //< 描画済みプレビュー画像の借用窓口
    PropertyEditService& DetailsProperties() const;
    Level* DetailsLevel() const;
    Entity DetailsEntity() const;
    bool studioPreviewActive = false; //< 二次ビューポートの表示はStudioを優先する
    PropertyEditService* runtimeProperties = nullptr; //< DetailsだけがPlay用Worldへ書き込む
};
/*-----------------------------------------------------------------------------------------
 * IEditorPanel
 * - 登録可能なPanelの最小契約
 * - Begin/Endと表示状態・DockingはPanelRegistryが管理する
 *---------------------------------------------------------------------------------------*/
class IEditorPanel {
public:
    virtual ~IEditorPanel() = default;
    virtual std::string_view Id() const noexcept = 0;
    virtual std::string_view TitleKey() const noexcept = 0;
    /** 内容のスクロールを許可するか返す。通常の設定パネルは既定で許可する。 */
    virtual bool IsScrollable() const noexcept {
        return true;
    }
    virtual std::array<float,2> InitialSize() const noexcept { return {360,480}; }
    /** \brief Panelの内容を描画する \param context 非所有Editorサービス */
    virtual void Draw(const EditorContext& context) = 0;
};
}
