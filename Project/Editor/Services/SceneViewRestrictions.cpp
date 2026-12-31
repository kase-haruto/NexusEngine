#include "SceneViewRestrictions.h"
#include "Runtime/Scene/Scene.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Graphics/Renderer/RenderScene.h"
#include <utility>

namespace NexusEngine {
namespace {
uint64_t RestrictionKey(EntityId id) {
    return (static_cast<uint64_t>(id.generation) << 32) | id.index;
}
EntityId RestrictionId(uint64_t value) {
    return {static_cast<uint32_t>(value), static_cast<uint32_t>(value >> 32)};
}
}
bool SceneViewRestrictionState::BlocksPicking() const noexcept {
    return hidden || locked;
}
void SceneViewRestrictions::Synchronize(Scene* scene, size_t generation) {
    if (scene_ != scene || generation_ != generation) {
        hidden_.clear();
        locked_.clear();
        scene_ = scene;
        generation_ = generation;
    }
}
bool SceneViewRestrictions::Empty() const noexcept {
    return hidden_.empty() && locked_.empty();
}
void SceneViewRestrictions::Clear(SceneViewRestriction kind) {
    auto& ids = kind == SceneViewRestriction::Hidden ? hidden_ : locked_;
    ids.clear();
}
void SceneViewRestrictions::Set(EntityId id, SceneViewRestriction kind, bool restricted) {
    auto& ids = kind == SceneViewRestriction::Hidden ? hidden_ : locked_;
    // 削除されたslotの状態は別世代へ継承しない。
    if (!scene_ || !scene_->IsAlive(id)) {
        return;
    }
    if (restricted) {
        ids.insert(RestrictionKey(id));
    } else {
        ids.erase(RestrictionKey(id));
    }
}
void SceneViewRestrictions::Prune() {
    const auto expired = [&](uint64_t key) { return !scene_ || !scene_->IsAlive(RestrictionId(key)); };
    std::erase_if(hidden_, expired);
    std::erase_if(locked_, expired);
}
SceneViewRestrictionState SceneViewRestrictions::Direct(EntityId id) const {
    if (Empty() || !scene_ || !scene_->IsAlive(id)) {
        return {};
    }
    return {hidden_.contains(RestrictionKey(id)), locked_.contains(RestrictionKey(id))};
}
SceneViewRestrictionState SceneViewRestrictions::Effective(EntityId id) const {
    SceneViewRestrictionState result;
    if (Empty() || !scene_ || !scene_->IsAlive(id)) {
        return result;
    }
    // 祖先を現在のHierarchyから解決し、Reparent後も旧親への制限を残さない。
    // 不正な循環は生存Entity数で打ち切り、非実在IDへ制限を伝えない。
    size_t remaining = scene_->GetEntityCount();
    while (remaining-- && scene_->IsAlive(id)) {
        const auto state = Direct(id);
        result.hidden |= state.hidden;
        result.locked |= state.locked;
        if (result.hidden && result.locked) {
            break;
        }
        const auto* link = scene_->GetComponent<HierarchyComponent>(id);
        if (!link) {
            break;
        }
        id = link->parent;
    }
    return result;
}
void SceneViewRestrictions::Filter(RenderScene& frame, std::vector<uint8_t>* sources) const {
    if (hidden_.empty()) {
        return;
    }
    // Renderer向けの値snapshotのみを縮める。Retained materialのprovenanceは同じ順序で移動する。
    const bool aligned = sources && sources->size() == frame.primitives.size();
    if (sources && !aligned) {
        sources->clear();
    }
    size_t write = 0;
    for (size_t read = 0; read < frame.primitives.size(); ++read) {
        if (Effective(RestrictionId(frame.primitives[read].sourceObject.value)).hidden) {
            continue;
        }
        if (write != read) {
            frame.primitives[write] = std::move(frame.primitives[read]);
            if (aligned) {
                (*sources)[write] = (*sources)[read];
            }
        }
        ++write;
    }
    frame.primitives.resize(write);
    if (aligned) {
        sources->resize(write);
    }
}
} // namespace NexusEngine
