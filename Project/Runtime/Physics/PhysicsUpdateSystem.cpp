#include "PhysicsUpdateSystem.h"
#include "PhysicsComponentAccess.h"
#include "Runtime/Scene/Scene.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Runtime/Scene/Components/RigidBodyComponent.h"
#include <cmath>

namespace NexusEngine {
PhysicsUpdateSystem::PhysicsUpdateSystem(std::unique_ptr<PhysicsWorld>& world, const PhysicsWorld::ModelSource& models, const CollisionMatrix& matrix) noexcept
    : world_(world), models_(models), matrix_(matrix) {
}
std::span<const std::type_index> PhysicsUpdateSystem::GetReadComponents() const noexcept {
    static const std::array types{std::type_index(typeid(HierarchyComponent)),std::type_index(typeid(ColliderComponent))};
    return types;
}
std::span<const std::type_index> PhysicsUpdateSystem::GetWriteComponents() const noexcept {
    static const std::array types{std::type_index(typeid(TransformComponent)), std::type_index(typeid(RigidBodyComponent))};
    return types;
}
Result<void> PhysicsUpdateSystem::Update(Scene& scene, float deltaTime) {
    if(!std::isfinite(deltaTime) || deltaTime < 0)
        return std::unexpected(Error(ErrorCategory::Scene, 260, "Physics delta time must be finite and non-negative."));
    // 編集WorldのMatrix更新はUpdate(0)を使用する。物理の検証・生成もPlayまで遅延する。
    if(deltaTime == 0) return {};
    if(!world_) {
        // Worldの初回生成に必要な候補だけを調べる。生成後の同期はStepが担当する。
        bool required = false;
        const auto inspect = [&](Entity entity, const auto& component) {
            if (!required && component.enabled) {
                RigidBodyComponent body;
                required = ResolvePhysicsBody(entity, body);
            }
        };
        scene.ForEach<RigidBodyComponent>(inspect);
        if (!required) {
            scene.ForEach<ColliderComponent>(inspect);
        }
        if (!required) {
            return {};
        }
        world_ = std::make_unique<PhysicsWorld>(models_, matrix_);
    }
    return world_->Step(scene, deltaTime);
}
}
