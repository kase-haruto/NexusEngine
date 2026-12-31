#pragma once
#include "Runtime/Scene/EntityId.h"
#include <cstddef>
#include <unordered_set>
#include <vector>

namespace NexusEngine {
class Scene;
struct RenderScene;
enum class SceneViewRestriction { Hidden, Locked };
struct SceneViewRestrictionState {
    bool hidden = false, locked = false;
    bool BlocksPicking() const noexcept;
};
/** 編集用Viewportだけの一時制限。EntityIDは世代込み、World交換時は全解除する。 */
class SceneViewRestrictions final {
public:
    void Synchronize(Scene* scene, size_t generation);
    void Set(EntityId id, SceneViewRestriction kind, bool restricted);
    void Prune();
    SceneViewRestrictionState Direct(EntityId id) const;
    SceneViewRestrictionState Effective(EntityId id) const;
    bool Empty() const noexcept;
    void Clear(SceneViewRestriction kind);
    void Filter(RenderScene& frame, std::vector<uint8_t>* sources) const;
private:
    Scene* scene_ = nullptr;
    size_t generation_ = 0;
    std::unordered_set<uint64_t> hidden_, locked_;
};
}
