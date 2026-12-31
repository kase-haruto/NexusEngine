#pragma once
#include "PropertyEditService.h"
#include "Runtime/Level/Prefab.h"
#include "Editor/Core/EditorSession.h"
#include <span>
#include "Graphics/Model/PrimitiveShape.h"

namespace NexusEngine {
struct ModelAssetData;
/*-----------------------------------------------------------------------------------------
 * SceneEditService
 * - 作成・削除・親子変更を原子的なWorld交換として共通履歴に登録する
 * - 未知のComponentもRuntime snapshotで保持し、複製不可なら変更を拒否する
 *---------------------------------------------------------------------------------------*/
class SceneEditService final {
public:
    SceneEditService(EditorSession& session, PropertyEditService& properties) : session_(session), properties_(properties) {}
    /** \brief 指定Component構成のEntityを追加し選択する */
    /** \brief 階層または空のルートをProject Assetsへ保存する。 */
    [[nodiscard]] Result<void> CreatePrefab(const std::filesystem::path& assets, const std::filesystem::path& folder,
        PersistentId root = {}, const std::filesystem::path& name = {});
    /** \brief 選択Entityのインスタンス対応だけを一件のUndoで解除する。 */
    bool UnpackPrefab(PersistentId entity);
    [[nodiscard]] Result<void> CreatePrefabVariant(const std::filesystem::path& assets,
        const std::filesystem::path& base, const std::filesystem::path& name = {});
    /** \brief ルートの現在値を別インスタンスへ複製する。 */
    bool DuplicatePrefab(PersistentId entity);
    [[nodiscard]] Result<void> UpdatePrefab(const std::filesystem::path& assets, PersistentId entity,
        PrefabSerializer::Update operation);
    /** \brief ProjectのPrefabを配置し、構造変更を一件のUndoへ記録する。 */
    bool PlacePrefabs(std::span<const std::string> references, PersistentId parent = {}, bool viewport = false, std::optional<Vector3> position = {});
    bool CreateModels(std::span<const std::pair<std::string, std::string>> models, std::optional<Vector3> position = {});
    /** Place a static model as editable scene entities in a single Undo action. */
    Result<void> PlaceModelNodes(std::string name, std::string reference, const ModelAssetData& model,
        Vector3 position = {});
    /** Apply one Material or Material Instance to every rendered mesh under the given roots, as one Undo. */
    Result<size_t> AssignHierarchyMaterial(std::span<const PersistentId> roots, const std::filesystem::path& assets,
        const std::filesystem::path& engineContent, const std::string& reference);
    struct Placeable {
        std::string_view id;
        std::string_view category;
        std::string_view icon;
        PrimitiveShape shape = PrimitiveShape::Asset;
        Vector3 dimensions{1, 1, 1};
        bool staticCollider = false;
    };
    static std::span<const Placeable> Placeables();
    bool PlaceActor(std::string_view id, Vector3 position, Quaternion rotation = {});
    std::span<const std::string_view> RecentlyPlaced() const;
    bool Create(std::string_view kind, std::string_view name = {}, std::optional<Vector3> position = {});
    /** \brief 選択Entityだけを削除する。残る子はrootへ戻す */
    bool DeleteSelection();
    /** \brief Local Transformを保って親を変更する。循環を拒否する */
    bool Reparent(PersistentId child, PersistentId parent);
    /** \brief 選択集合で不足するComponentを一括追加し、共通履歴へ記録する */
    bool AddComponent(const TypeDescriptor& type);
    bool AddComponents(std::span<const TypeDescriptor *const> types, std::span<const PersistentId> targets);
    /** \brief 同じ型でも新しい保存instanceを選択Entityへ追加し、既存Undoへ記録する */
    bool AddScriptInstance(const TypeDescriptor& type);
    bool AddScriptInstance(const TypeDescriptor& type, std::span<const PersistentId> targets);
    bool AttachGeneratedScript(std::string_view type, std::span<const PersistentId> targets);
    /** \brief drop先Entityへ追加する。選択を変更せず、一括変更・Undoを既存transactionへ通す */
    bool AddComponent(const TypeDescriptor& type, std::span<const PersistentId> targets);
    /** \brief DLL値Componentを選択から解除する。値と関連付けを同じUndo transactionで保存する */
    bool RemoveValueComponent(const TypeDescriptor& type);
    /** rief 選択集合から登録済みの解除関数で外す。occurrenceは同型instanceの順序番号 */
    bool RemoveComponent(const TypeDescriptor& type, std::optional<size_t> occurrence = std::nullopt);
    bool RemoveComponentFrom(const TypeDescriptor& type, std::span<const PersistentId> targets,
        std::optional<size_t> occurrence = std::nullopt);
    /** \brief 選択EntityのScript関連付けを共通transactionで解除する。Undoで型と公開値を復元する */
    bool DetachScripts();
    bool DetachScriptsFrom(std::span<const PersistentId> targets);
    /** \brief 指定TypeのScriptだけを共通transactionで解除し、別Scriptの保存値を維持する */
    bool DetachScript(const TypeDescriptor& type, PersistentId instance = {});
    bool DetachScriptFrom(const TypeDescriptor& type, std::span<const PersistentId> targets, PersistentId instance = {});
private:
    bool Execute(std::string label, const std::function<bool(Level&)>& apply,
        std::function<bool(bool undo)> restoreAsset = {});
    std::vector<std::string_view> recentlyPlaced_;
    EditorSession& session_; //< Worldと選択の所有者
    PropertyEditService& properties_; //< 共通履歴と編集確定
};
}
