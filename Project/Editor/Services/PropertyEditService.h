#pragma once
#include "Runtime/Reflection/TypeRegistry.h"
#include "Runtime/Level/Level.h"
#include "EditorHistory.h"
#include <span>

namespace NexusEngine {
struct PropertyHandle {
    PersistentId entity; //< Componentアドレスを保持しない
    std::string type, property; //< 安定Reflection ID
    PersistentId instance; //< 任意の保存instance ID。既存Component/旧呼出しは無効IDで従来accessorを使う
    friend bool operator==(const PropertyHandle&, const PropertyHandle&) = default;
};
/*-----------------------------------------------------------------------------------------
 * PropertyEditService
 * - Reflection経由の検証・複数対象編集・取消を共通履歴へ接続する
 * - Levelより先にResetし、履歴には永続IDと値を保存する
 *---------------------------------------------------------------------------------------*/
class PropertyEditService final {
public:
    explicit PropertyEditService(const TypeRegistry& registry) : registry_(registry) {}
    /** \brief Document切替時に未確定操作と履歴を破棄する */
    void Reset(Level* level) { pending_.clear(); history_.Reset(); level_ = level; }
    std::optional<PropertyValue> Read(const PropertyHandle& handle) const;
    /** \brief 単一または複数のpropertyを一つの操作として開始する */
    void Begin(const PropertyHandle& handle) { Begin(std::span(&handle, 1)); }
    void Begin(std::span<const PropertyHandle> handles);
    bool Preview(const PropertyHandle& handle, const PropertyValue& value) { return Preview(std::span(&handle, 1), value); }
    /** \brief 全対象を検証し、失敗時はそのPreviewの前の値へ戻す */
    bool Preview(std::span<const PropertyHandle> handles, const PropertyValue& value);
    /** \brief 異なる型・値の複数propertyを同じtransactionとして更新する */
    bool PreviewValues(std::span<const PropertyHandle> handles, std::span<const PropertyValue> values);
    /** コピーは値と型だけを保持する。別Objectへの貼付けも共通の検証・Undoを使う。 */
    bool CopyValue(const PropertyHandle& handle);
    bool CanPasteValue(const PropertyHandle& handle) const;
    bool PasteValue(std::span<const PropertyHandle> handles);
    bool CopyComponent(const PropertyHandle& component);
    bool CanPasteComponent(const PropertyHandle& component) const;
    bool PasteComponent(std::span<const PropertyHandle> components);
    struct RuntimeChange {
        PropertyHandle handle;
        std::optional<PropertyValue> original;
        PropertyValue initial, accepted;
        std::string entityName;
        uint64_t schema;
        bool selected = true;
        bool capturedDynamicMaterial = false;
    };
    void BindRuntime(Level* level, PropertyEditService& editor, bool writable);
    void ClearRuntimeChanges();
    void SetRuntimeRefresh(std::function<Result<void>()> refresh);
    std::vector<RuntimeChange>& RuntimeChanges();
    const RuntimeChange* FindRuntimeChange(const PropertyHandle& handle) const;
    bool ResetRuntimeChange(const PropertyHandle& handle);
    const char* RuntimeEditBlock(const PropertyHandle& handle) const;
    bool RuntimeRejected(const PropertyHandle& handle) const;
    const char* RuntimeApplyBlock(const RuntimeChange& change) const;
    bool ApplyRuntimeChanges();
    void Commit();
    /** \brief 操作開始時の値へ戻す。失敗時は未確定状態を保持する */
    bool Cancel();
    bool Undo() { Commit(); return history_.Undo(); }
    bool Redo() { Commit(); return history_.Redo(); }
    bool CanUndo() const { return history_.CanUndo() || HasPendingChanges(); }
    bool CanRedo() const { return pending_.empty() && history_.CanRedo(); }
    size_t Revision() const { return history_.Revision(); }
    bool HasPendingChanges() const;
    bool IsDirty() const { return history_.IsDirty() || HasPendingChanges(); }
    void MarkSaved() { Commit(); history_.MarkSaved(); }
    EditorHistory& History() { return history_; }
private:
    struct Edit { PropertyHandle handle; PropertyValue before, after; };
    const PropertyDescriptor* Resolve(const PropertyHandle& handle) const;
    bool Apply(const PropertyHandle& handle, const PropertyValue& value);
    /** \brief 全setterと編集後のHandle解決を確認し、失敗時は直前の値へ戻す
     * \param observed 成功した最終値のcopy。Previewの正規化値を再読取なしで確定する場合だけ指定する
     */
    bool ApplyEdits(const std::vector<Edit>& edits, bool before, std::vector<PropertyValue>* observed = nullptr);
    void TrackRuntimeEdits();
    bool RefreshRuntime(const std::vector<Edit>& edits);
    std::function<Result<void>()> runtimeRefresh_; //< Runtime所有threadの反映確認
    bool runtimeWorldChanged_ = false;
    Scene* runtimeScene_ = nullptr; //< 同じLevel内でのScene交換も検出する比較用ID
    std::optional<PropertyHandle> rejectedRuntimeEdit_;
    PropertyEditService* editor_ = nullptr; //< Play用サービスから編集用サービスへの借用
    bool runtimeWritable_ = false;
    std::vector<RuntimeChange> runtimeChanges_; //< Handleごとに確認済みの最新値を一つ保持
    const TypeRegistry& registry_; //< Workspace所有
    Level* level_ = nullptr; //< Session所有。Worldのポインタをcacheしない
    EditorHistory history_; //< 構造編集と共有する履歴
    std::vector<Edit> pending_; //< 複数propertyの開始値と最新値
    std::optional<PropertyValue> copiedValue_;
    PropertyKind copiedKind_ = PropertyKind::Bool;
    struct CopiedProperty {
        std::string id;
        PropertyKind kind;
        PropertyValue value;
    };
    std::string copiedType_;
    std::vector<CopiedProperty> copiedComponent_;
};
}
