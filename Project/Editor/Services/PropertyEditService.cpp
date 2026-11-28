#include "PropertyEditService.h"
#include <algorithm>

namespace NexusEngine {
bool PropertyEditService::CopyComponent(const PropertyHandle& component) {
    const auto* type = registry_.Find(component.type);
    if (!type) {
        return false;
    }
    std::vector<CopiedProperty> snapshot;
    for (const auto& property : type->properties) {
        if (component.instance.IsValid() ? !property.setInstance : !property.set) {
            continue;
        }
        auto handle = component;
        handle.property = property.id;
        const auto value = Read(handle);
        if (!value) {
            return false;
        }
        snapshot.push_back({property.id, property.kind, *value});
    }
    if (snapshot.empty()) {
        return false;
    }
    copiedType_ = component.type;
    copiedComponent_ = std::move(snapshot);
    return true;
}
bool PropertyEditService::CanPasteComponent(const PropertyHandle& component) const {
    if (component.type != copiedType_ || copiedComponent_.empty()) {
        return false;
    }
    for (const auto& property : copiedComponent_) {
        auto handle = component;
        handle.property = property.id;
        const auto* descriptor = Resolve(handle);
        const auto current = Read(handle);
        if (!descriptor || !current || descriptor->kind != property.kind || current->index() != property.value.index() ||
            (handle.instance.IsValid() ? !descriptor->setInstance : !descriptor->set)) {
            return false;
        }
    }
    return true;
}
bool PropertyEditService::PasteComponent(std::span<const PropertyHandle> components) {
    if (components.empty()) {
        return false;
    }
    std::vector<PropertyHandle> handles;
    std::vector<PropertyValue> values;
    for (const auto& component : components) {
        if (!CanPasteComponent(component)) {
            return false;
        }
        for (const auto& property : copiedComponent_) {
            auto handle = component;
            handle.property = property.id;
            handles.push_back(std::move(handle));
            values.push_back(property.value);
        }
    }
    // Module/Registryのポインタはコピーせず、公開値だけを既存の原子的な編集へ渡す。
    Commit();
    if (!PreviewValues(handles, values)) {
        Cancel();
        return false;
    }
    Commit();
    return true;
}
bool PropertyEditService::CopyValue(const PropertyHandle& handle) {
    const auto* descriptor = Resolve(handle);
    const auto value = Read(handle);
    if (!descriptor || !value) {
        return false;
    }
    copiedKind_ = descriptor->kind;
    copiedValue_ = *value;
    return true;
}
bool PropertyEditService::CanPasteValue(const PropertyHandle& handle) const {
    const auto* descriptor = Resolve(handle);
    const auto current = Read(handle);
    return descriptor && copiedValue_ && current && descriptor->kind == copiedKind_ &&
           current->index() == copiedValue_->index() &&
           (handle.instance.IsValid() ? static_cast<bool>(descriptor->setInstance) : static_cast<bool>(descriptor->set));
}
bool PropertyEditService::PasteValue(std::span<const PropertyHandle> handles) {
    if (handles.empty() || !std::ranges::all_of(handles, [this](const auto& handle) { return CanPasteValue(handle); })) {
        return false;
    }
    // コピー後にRegistryや選択が変わっても、貼付け直前のDescriptorを検証する。
    // 複数選択への貼付けは一つの履歴にまとめ、失敗時は全対象を戻す。
    Commit();
    std::vector<PropertyHandle> targets(handles.begin(), handles.end());
    std::vector<PropertyValue> values(handles.size(), *copiedValue_);
    if (copiedKind_ == PropertyKind::MeshAsset) {
        // Meshを差し替えた時のnode indexは別Meshへ持ち越さず、通常のAsset編集と揃える。
        for (const auto& handle : handles) {
            const auto* type = registry_.Find(handle.type);
            if (!type) {
                return false;
            }
            for (const auto& property : type->properties) {
                if (property.kind == PropertyKind::MeshNode) {
                    auto node = handle;
                    node.property = property.id;
                    targets.push_back(std::move(node));
                    values.push_back(-1);
                }
            }
        }
    }
    if (!PreviewValues(targets, values)) {
        Cancel();
        return false;
    }
    Commit();
    return true;
}
const PropertyDescriptor* PropertyEditService::Resolve(const PropertyHandle& handle) const {
    if(auto* type = registry_.Find(handle.type))
        for(const auto& property : type->properties) if(property.id == handle.property) return &property;
    return nullptr;
}
std::optional<PropertyValue> PropertyEditService::Read(const PropertyHandle& handle) const {
    auto* descriptor = Resolve(handle);
    if(handle.instance.IsValid()) return level_ && descriptor && descriptor->getInstance ? descriptor->getInstance(level_->FindEntity(handle.entity),handle.instance) : std::nullopt;
    return level_ && descriptor && descriptor->get ? descriptor->get(level_->FindEntity(handle.entity)) : std::nullopt;
}
bool PropertyEditService::Apply(const PropertyHandle& handle, const PropertyValue& value) {
    auto* descriptor = Resolve(handle);
    if(handle.instance.IsValid()) return level_ && descriptor && descriptor->setInstance && descriptor->setInstance(level_->FindEntity(handle.entity),handle.instance,value);
    return level_ && descriptor && descriptor->set && descriptor->set(level_->FindEntity(handle.entity), value);
}
void PropertyEditService::Begin(std::span<const PropertyHandle> handles) {
    if(handles.size() == pending_.size() && std::equal(handles.begin(), handles.end(), pending_.begin(),
        [](const auto& handle, const auto& edit) { return handle == edit.handle; })) return;
    Commit();
    std::vector<Edit> edits;
    for(const auto& handle : handles) {
        auto value = Read(handle);
        if(!value) return;
        edits.push_back({handle, *value, *value});
    }
    pending_ = std::move(edits);
}
bool PropertyEditService::ApplyEdits(const std::vector<Edit>& edits, bool before, std::vector<PropertyValue>* observed) {
    std::vector<PropertyValue> previous;
    previous.reserve(edits.size());
    for(const auto& edit : edits) {
        auto value = Read(edit.handle);
        if(!value) return false;
        previous.push_back(*value);
    }
    // Near/Farやprimary切替は相互検証を持つ。適用順に依存しないよう、先に適用できる値から処理する。
    const auto applyValues = [&](const std::vector<PropertyValue>& values) {
        std::vector<bool> complete(edits.size()); size_t remaining = edits.size();
        while(remaining) {
            bool progress = false;
            for(size_t i = 0; i < edits.size(); ++i) if(!complete[i] && Apply(edits[i].handle,values[i])) {
                complete[i] = true; --remaining; progress = true;
            }
            if(!progress) return false;
        }
        return true;
    };
    std::vector<PropertyValue> requested;
    requested.reserve(edits.size());
    for(const auto& edit : edits) requested.push_back(before ? edit.before : edit.after);
    // Script型等の変更で、成功したsetterが別のProperty Handleを無効化する場合もある。
    // Undo / Cancelにも必要な全Handleを、最終状態で再検証してから成功とする。
    std::vector<PropertyValue> normalized; normalized.reserve(edits.size());
    if(applyValues(requested)) {
        bool readable = true;
        for(const auto& edit : edits) {
            auto value = Read(edit.handle);
            if(!value) { readable = false; break; }
            normalized.push_back(std::move(*value));
        }
        if(readable) {
            if(observed) *observed = std::move(normalized);
            return true;
        }
    }
    // 失敗setterは元を変更しない契約。依存する値も元の有効状態へ順序を解決して戻す。
    applyValues(previous); return false;
}
bool PropertyEditService::Preview(std::span<const PropertyHandle> handles, const PropertyValue& value) {
    const std::vector<PropertyValue> values(handles.size(),value);
    return PreviewValues(handles,values);
}
bool PropertyEditService::PreviewValues(std::span<const PropertyHandle> handles, std::span<const PropertyValue> values) {
    if(handles.size() != values.size()) return false;
    Begin(handles);
    if(pending_.empty() || pending_.size() != handles.size()) return false;
    auto edits = pending_;
    for(size_t i = 0; i < edits.size(); ++i) edits[i].after = values[i];
    std::vector<PropertyValue> observed;
    if(!ApplyEdits(edits, false, &observed)) return false;
    // 検証済みのcopyだけを履歴候補へ渡す。型変更後のoptionalを無条件にdereferenceしない。
    for(size_t index = 0; index < pending_.size(); ++index) pending_[index].after = std::move(observed[index]);
    return true;
}
bool PropertyEditService::HasPendingChanges() const {
    return std::ranges::any_of(pending_, [](const auto& edit) { return edit.before != edit.after; });
}
void PropertyEditService::Commit() {
    if(HasPendingChanges()) {
        const auto edits = pending_;
        history_.Record({"edit.property", [this, edits] { return ApplyEdits(edits, true); },
            [this, edits] { return ApplyEdits(edits, false); }});
    }
    pending_.clear();
}
bool PropertyEditService::Cancel() {
    if(!ApplyEdits(pending_, true)) return false;
    pending_.clear(); return true;
}
}
