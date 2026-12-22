#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Math/Mat44.h>
#include "PhysicsWorld.h"
#include "PhysicsComponentAccess.h"
#include "PhysicsMeshCooking.h"
#include "PhysicsContactCollector.h"
#include "Runtime/Scene/Scene.h"
#include "Runtime/Scene/Components/RigidBodyComponent.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include <map>
#include <set>
#include <thread>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace NexusEngine {
CollisionMatrix DefaultCollisionMatrix() noexcept {
    CollisionMatrix matrix;
    matrix.fill(UINT32_MAX);
    return matrix;
}
namespace {
Error Failure(const char* message) { return Error(ErrorCategory::Scene, 260, message); }
JPH::Vec3 Vector(const std::array<float,3>& value) { return {value[0],value[1],value[2]}; }
std::array<float,3> Array(JPH::Vec3Arg value) { return {value.GetX(),value.GetY(),value.GetZ()}; }
/** 形状寸法と中心をスケールした後、形状をローカル回転で配置する。 */
JPH::Vec3 LocalCenter(const ColliderComponent* collider, const std::array<float, 3>& scale) {
    return collider ? Vector(collider->center) * Vector(scale) : JPH::Vec3::sZero();
}
/** EditorとBodyが同じEuler規則を使うよう、この境界で度をラジアンへ変換する。 */
JPH::Quat LocalRotation(const ColliderComponent* collider) {
    return collider ? JPH::Quat::sEulerAngles(Vector(collider->localRotation) * (std::numbers::pi_v<float> / 180.0f)) : JPH::Quat::sIdentity();
}
uint64_t Key(EntityId id) { return (static_cast<uint64_t>(id.generation)<<32)|id.index; }
struct PhysicsPose {
    JPH::Vec3 position;
    JPH::Quat rotation;
    std::array<float, 3> scale;
};
bool Finite(JPH::Vec3Arg value) {
    return std::isfinite(value.GetX()) && std::isfinite(value.GetY()) && std::isfinite(value.GetZ());
}
bool ValidScale(float value) {
    return std::isfinite(value) && value >= .0001f && value <= 10000.f;
}
std::optional<PhysicsPose> ReadLocalPose(const TransformComponent* transform) {
    if(!transform) return std::nullopt;
    PhysicsPose pose{
        {transform->translation.x, transform->translation.y, transform->translation.z},
        {transform->rotation.x, transform->rotation.y, transform->rotation.z, transform->rotation.w},
        {transform->scale.x, transform->scale.y, transform->scale.z}
    };
    if(!Finite(pose.position) || !pose.rotation.IsNormalized() ||
        !std::all_of(pose.scale.begin(), pose.scale.end(), ValidScale)) return std::nullopt;
    return pose;
}
std::optional<PhysicsPose> ResolveBodyPose(Scene& scene, Entity entity, int motion) {
    const auto* transform = entity.GetComponent<TransformComponent>();
    auto pose = ReadLocalPose(transform);
    const auto* hierarchy = entity.GetComponent<HierarchyComponent>();
    if(!pose || !hierarchy || !hierarchy->parent.IsValid()) return pose;
    if(motion != 0) return std::nullopt;

    // Physics and editor queries can run before the TransformSystem's cached world matrices update.
    auto world = MakeAffineMatrix(transform->scale, transform->rotation, transform->translation);
    std::set<uint64_t> visited{Key(entity.GetId())};
    for(auto parent = hierarchy->parent; parent.IsValid();) {
        if(!scene.IsAlive(parent) || !visited.insert(Key(parent)).second) return std::nullopt;
        const auto* ancestor = scene.GetComponent<TransformComponent>(parent);
        if(!ReadLocalPose(ancestor)) return std::nullopt;
        world = Multiply(world, MakeAffineMatrix(ancestor->scale, ancestor->rotation, ancestor->translation));
        const auto* next = scene.GetComponent<HierarchyComponent>(parent);
        parent = next ? next->parent : EntityId{};
    }

    // Nexus uses row-vector matrices; the same basis vectors are columns in Jolt.
    std::array<JPH::Vec3, 3> axes;
    for(size_t axis = 0; axis < axes.size(); ++axis) {
        axes[axis] = JPH::Vec3(world.At(axis,0), world.At(axis,1), world.At(axis,2));
        pose->scale[axis] = axes[axis].Length();
        if(!ValidScale(pose->scale[axis])) return std::nullopt;
        axes[axis] /= pose->scale[axis];
    }
    constexpr float basisTolerance = 1e-5f;
    if(std::abs(axes[0].Dot(axes[1])) > basisTolerance ||
        std::abs(axes[1].Dot(axes[2])) > basisTolerance ||
        std::abs(axes[2].Dot(axes[0])) > basisTolerance ||
        axes[0].Cross(axes[1]).Dot(axes[2]) <= 0.f) return std::nullopt;

    pose->position = JPH::Vec3(world.At(3,0), world.At(3,1), world.At(3,2));
    if(!Finite(pose->position)) return std::nullopt;
    pose->rotation = JPH::Mat44(JPH::Vec4(axes[0], 0.f), JPH::Vec4(axes[1], 0.f),
        JPH::Vec4(axes[2], 0.f), JPH::Vec4(0, 0, 0, 1)).GetQuaternion().Normalized();
    return pose;
}
/*-----------------------------------------------------------------------------------------
 * JoltRegistration
 * - Engineが利用するProcess共通の型・allocator登録をRAIIで保持する
 * - 各Worldの生成より先に確立し、終了時はWorld破棄後に登録を解除する
 *---------------------------------------------------------------------------------------*/
struct JoltRegistration {
    JoltRegistration() {
        // 他の所有者のFactoryを上書きするとallocatorと型情報の寿命が崩れるため拒否する。
        if(JPH::Factory::sInstance) throw std::logic_error("Jolt Factory is already owned outside Nexus Physics.");
        JPH::RegisterDefaultAllocator();
        auto factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = factory.get();
        try { JPH::RegisterTypes(); }
        catch(...) { JPH::Factory::sInstance = nullptr; throw; }
        static_cast<void>(factory.release());
    }
    ~JoltRegistration() {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
};
/** 所属layerとWorld専用の共通表だけで接触を決める。旧個別maskやSceneへのpointerは参照しない。 */
class CollisionMaskFilter final : public JPH::GroupFilter {
public:
    CollisionMatrix matrix = DefaultCollisionMatrix(); //< solver専用の不変コピー。Editor Worldへ参照しない
    bool CanCollide(const JPH::CollisionGroup& first, const JPH::CollisionGroup& second) const override;
};
bool CollisionMaskFilter::CanCollide(const JPH::CollisionGroup& first, const JPH::CollisionGroup& second) const {
    return first.GetSubGroupID() < 32 && second.GetSubGroupID() < 32 &&
        (matrix[first.GetSubGroupID()] & (uint32_t{1} << second.GetSubGroupID())) != 0 &&
        (matrix[second.GetSubGroupID()] & (uint32_t{1} << first.GetSubGroupID())) != 0;
}
class RayLayerFilter final : public JPH::BodyFilter {
public:
    RayLayerFilter(uint32_t mask, bool includeTriggers, EntityId exclude);
    bool ShouldCollideLocked(const JPH::Body& body) const override;
private:
    uint32_t mask_;
    bool includeTriggers_;
    EntityId exclude_;
};
RayLayerFilter::RayLayerFilter(uint32_t mask, bool includeTriggers, EntityId exclude)
    : mask_(mask), includeTriggers_(includeTriggers), exclude_(exclude) {
}
bool RayLayerFilter::ShouldCollideLocked(const JPH::Body& body) const {
    // 最近傍hitを確定する前に除外する。Triggerや自身の背後にある床も探索できる。
    if(!includeTriggers_ && body.IsSensor()) {
        return false;
    }
    const auto key = body.GetUserData();
    const EntityId entity{static_cast<uint32_t>(key), static_cast<uint32_t>(key >> 32)};
    if(entity == exclude_) {
        return false;
    }
    const auto layer = body.GetCollisionGroup().GetSubGroupID();
    return layer < 32 && (mask_ & (uint32_t{1} << layer)) != 0;
}
}
/*-----------------------------------------------------------------------------------------
 * PhysicsWorld::Impl
 * - Jolt solver、衝突filter、作業領域とEntityIdからBodyへの派生索引を所有する
 * - Entityの保存値を持つECSではなく、Sceneを交換したら再構築する計算用状態に限定する
 *---------------------------------------------------------------------------------------*/
struct PhysicsWorld::Impl {
    /** 直前の同期値。外部からのpose/速度変更とsolver自身の結果を区別するために保持する。 */
    struct Body {
        JPH::BodyID id; //< solver所有bodyへの識別子。外部には公開しない
        RigidBodyComponent settings; //< 変更検出用のコピー。ゲーム状態の正本はScene
        std::array<float,3> scale; //< 形状再生成の判定に使う前回scale
        JPH::RVec3 position; //< solverから最後に書き戻した位置
        JPH::Quat rotation; //< solverから最後に書き戻した回転
        JPH::Vec3 center; //< 前回のスケール済み形状中心
        JPH::Quat localRotation; //< 前回の形状ローカル回転
        std::string meshAsset; //< 形状変更の検出用の参照名。CPU model pointerは保持しない
    };
    std::thread::id thread=std::this_thread::get_id(); //< solver/APIを同じ所有threadに限定する
    Scene* scene=nullptr; //< 所有しない。交換時は参照を比較するだけで旧objectをdereferenceしない
    JPH::BroadPhaseLayerInterfaceTable layers{2,2}; //< Staticと移動bodyを分ける派生layer
    JPH::ObjectLayerPairFilterTable pairs{2}; //< Static同士のsimulation接触は作らない
    JPH::Ref<CollisionMaskFilter> collisionMasks = new CollisionMaskFilter(); //< Bodyの参照がなくなるまで保持する
    std::unique_ptr<JPH::ObjectVsBroadPhaseLayerFilterTable> broad; //< solverより長く保持するfilter
    JPH::TempAllocatorImpl allocator{16*1024*1024}; //< World専用のstep作業領域
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs}; //< 既存の逐次実行契約を維持するbackend
    PhysicsContactCollector contacts; //< solverより長く生存する値収集listener。ゲームcallbackを呼ばない
    JPH::PhysicsSystem physics; //< JoltのBody/Shapeと接触cacheを所有する
    std::map<uint64_t,Body> bodies; //< solver実体へのIDだけ。別ECSのゲーム状態Storageにはしない
    ModelSource models; //< Hostが所有する既存ModelAssetLibraryへの同期借用
    using MeshKey=std::tuple<std::string,int,std::array<float,3>>;
    std::map<MeshKey,CookedPhysicsMesh> meshShapes; //< 同じ参照・形状・scaleのcookingをWorld内で共有する
    std::map<MeshKey, JPH::ShapeRefC> wireframeMeshes; //< 編集中もcooked形状を保持し、同じmeshを毎frame再cookingしない。
    uint32_t meshTriangles=0; //< cache全体の上限。未参照shapeは追加時に回収する
    /** \brief filterをsolverより先に確定し、CPU solverを初期化する */
    explicit Impl(ModelSource source):models(std::move(source)) {
        layers.MapObjectToBroadPhaseLayer(0,JPH::BroadPhaseLayer(0)); layers.MapObjectToBroadPhaseLayer(1,JPH::BroadPhaseLayer(1));
        pairs.EnableCollision(0,1); pairs.EnableCollision(1,1);
        broad=std::make_unique<JPH::ObjectVsBroadPhaseLayerFilterTable>(layers,2,pairs,2);
        physics.Init(16384,0,65536,16384,layers,*broad,pairs);
        physics.SetContactListener(&contacts);
        physics.SetGravity(JPH::Vec3(0,-9.81f,0));
    }
    /** \brief Bodyを解除してからsolverとfilterを逆順破棄する */
    ~Impl() { Clear(); }
    /** \brief 旧Sceneを参照せずに全Bodyを解除・破棄する */
    void Clear() {
        auto& api=physics.GetBodyInterface(); for(auto& [key,body]:bodies) { static_cast<void>(key); api.RemoveBody(body.id); api.DestroyBody(body.id); } bodies.clear();
        wireframeMeshes.clear();
        meshShapes.clear(); meshTriangles=0;
        contacts.Clear();
    }
    /** \brief CPU modelの既存cacheを借用し、World所有のJolt形状へ一度だけcookingする */
    Result<JPH::ShapeRefC> Mesh(std::string_view reference,int shape,const std::array<float,3>& scale) {
        const MeshKey key{std::string(reference),shape,scale};
        if(auto found=meshShapes.find(key);found!=meshShapes.end()) return found->second.shape;
        if(!models) return std::unexpected(Failure("Mesh Collider requires the Host model source."));
        for(auto it=meshShapes.begin();it!=meshShapes.end();) {
            if(it->second.shape->GetRefCount()==1) { meshTriangles-=it->second.triangles; it=meshShapes.erase(it); }
            else ++it;
        }
        if(meshShapes.size()>=128) return std::unexpected(Failure("Physics mesh shape cache capacity exceeded."));
        auto source=models(reference); if(!source) return std::unexpected(source.error());
        if(!*source) return std::unexpected(Failure("Physics model source returned an empty asset."));
        auto cooked=CookPhysicsMesh(**source,shape,scale); if(!cooked) return std::unexpected(cooked.error());
        if(uint64_t(meshTriangles)+cooked->triangles>1000000) return std::unexpected(Failure("Physics mesh triangle cache capacity exceeded."));
        meshTriangles+=cooked->triangles;
        return meshShapes.emplace(key,std::move(*cooked)).first->second.shape;
    }
    /** \brief shape/material変更時だけ再生成する。速度と力は既存bodyの値として更新する */
    static bool Same(const Body& body,const RigidBodyComponent& value,const std::array<float,3>& scale) {
        const auto& old=body.settings;
        return old.motion==value.motion && old.shape==value.shape && old.halfExtent==value.halfExtent && old.radius==value.radius && old.halfHeight==value.halfHeight &&
            (value.motion != 1 || (old.positionConstraints == value.positionConstraints && old.rotationConstraints == value.rotationConstraints)) &&
            old.mass==value.mass && old.friction==value.friction && old.restitution==value.restitution && old.gravityScale==value.gravityScale && old.sensor==value.sensor && old.continuous==value.continuous && body.scale==scale && old.collisionLayer==value.collisionLayer;
    }
    /** \brief 全入力を検証後、同じScene内の世代付きEntityIdをBodyへ同期する */
    Result<void> Sync(Scene& value) {
        if(thread!=std::this_thread::get_id()) return std::unexpected(Failure("Physics requires its owner thread."));
        const auto* rigidStorage = value.FindStorage<RigidBodyComponent>();
        const auto* colliderStorage = value.FindStorage<ColliderComponent>();
        const auto rigidCount = rigidStorage ? rigidStorage->GetSize() : 0;
        const auto colliderCount = colliderStorage ? colliderStorage->GetSize() : 0;
        std::vector<uint32_t> candidateIndices;
        candidateIndices.reserve((std::min)(rigidCount + colliderCount, value.GetEntityCount()));
        if (rigidCount + colliderCount > value.entitySlots_.size() / 4) {
            // 対象の密度が高いSceneではslot順の一走査で候補を確定し、ソートを避ける。
            for (size_t i = 0; i < value.entitySlots_.size(); ++i) {
                const auto index = static_cast<uint32_t>(i);
                if (value.entitySlots_[i].alive &&
                    ((rigidStorage && rigidStorage->Get(index)) || (colliderStorage && colliderStorage->Get(index)))) {
                    candidateIndices.push_back(index);
                }
            }
        } else {
            // 疎なSceneでは物理Componentだけを読み、元のForEachEntityと同じslot順に揃える。
            if (rigidStorage) {
                const auto indices = rigidStorage->GetEntityIndices();
                candidateIndices.insert(candidateIndices.end(), indices.begin(), indices.end());
            }
            if (colliderStorage) {
                for (const auto index : colliderStorage->GetEntityIndices()) {
                    if (!rigidStorage || !rigidStorage->Get(index)) {
                        candidateIndices.push_back(index);
                    }
                }
            }
            std::sort(candidateIndices.begin(), candidateIndices.end());
        }
        const auto forEachCandidate = [&](const auto& inspect) {
            // 検証・適用ともに元の構造変更ガードを維持する。
            Scene::IterationGuard guard(value.iterationDepth_);
            for (const auto index : candidateIndices) {
                inspect(value.GetEntity({index, value.entitySlots_[index].generation}));
            }
        };
        // 全入力を先に検証する。不正Entityの検出前に一部bodyだけ更新しない。
        bool valid=true; size_t count=0; std::set<uint64_t> keep;
        forEachCandidate([&](Entity entity) {
            RigidBodyComponent component;
            if(!ResolvePhysicsBody(entity,component)) return;
            keep.insert(Key(entity.GetId()));
            ++count;
            const auto pose=ResolveBodyPose(value, entity, component.motion);
            const auto* rigid=entity.GetComponent<RigidBodyComponent>();
            const auto* collider=entity.GetComponent<ColliderComponent>();
            if((rigid && !rigid->IsValid()) ||
                (collider && (!collider->IsValid() || (collider->shape >= 3 && collider->meshAsset.empty()))) ||
                !pose || (component.shape == 3 && component.motion == 1)) {
                valid = false;
                return;
            }
            const auto& scale = pose->scale;
            if(!Finite(pose->position + pose->rotation * LocalCenter(collider, scale))) valid=false;
            // 極端に小さい形状や積算overflowをsolverへ渡さない。形状寸法はscale適用後も検査する。
            const auto supported=[](float dimension) { return std::isfinite(dimension) && dimension>=0.0001f && dimension<=100000; };
            if(component.shape==0) {
                for(size_t i=0;i<3;++i) if(!supported(component.halfExtent[i]*scale[i])) valid=false;
            } else if(component.shape<3) {
                const float radius=component.radius*(component.shape==1 ? (std::max)({scale[0],scale[1],scale[2]}) : (std::max)(scale[0],scale[2]));
                if(!supported(radius)) valid=false;
                if(component.shape==2 && component.halfHeight!=0 && !supported(component.halfHeight*scale[1])) valid=false;
            }

        });
        if(!valid || count > 16384) {
            return std::unexpected(Failure("Invalid RigidBody/Collider or pose. Dynamic/Kinematic bodies require root Entities; parented Static bodies require a shear-free positive-scale world transform; Mesh/Convex requires Collision Mesh; Triangle Mesh requires Static/Kinematic motion."));
        }
        if(scene!=&value) { Clear(); scene=&value; }
        auto& api=physics.GetBodyInterface(); std::optional<Error> cookingError; bool wakeDynamics=false;
        // 削除済みEntityを生成より先に解放する。上限数のWorldでもslotを再利用できるようにする。
        for(auto it=bodies.begin();it!=bodies.end();) {
            if(keep.contains(it->first)) { ++it; continue; }
            wakeDynamics=true;
            api.RemoveBody(it->second.id); api.DestroyBody(it->second.id); it=bodies.erase(it);
        }
        forEachCandidate([&](Entity entity) {
            RigidBodyComponent component;
            if(!ResolvePhysicsBody(entity,component)) return;
            const auto pose=ResolveBodyPose(value, entity, component.motion);
            const auto* collider=entity.GetComponent<ColliderComponent>();
            const std::string_view mesh=collider ? collider->meshAsset : std::string_view{};
            const auto& scale = pose->scale;
            const JPH::RVec3 position(pose->position);
            const auto rotation = pose->rotation;
            const auto center = LocalCenter(collider, scale);
            const auto localRotation = LocalRotation(collider);
            const auto key = Key(entity.GetId());
            auto found = bodies.find(key);
            const bool rebuild = found != bodies.end() && (!Same(found->second, component, scale) ||
                found->second.center != center || found->second.localRotation != localRotation ||
                (component.shape >= 3 && found->second.meshAsset != mesh));
            if(found == bodies.end() || rebuild) {
                wakeDynamics |= component.motion==0;
                JPH::ShapeRefC shape;
                if(component.shape>=3) {
                    auto cooked=Mesh(mesh,component.shape,scale); if(!cooked) { valid=false; cookingError=cooked.error(); return; }
                    shape=std::move(*cooked);
                } else if(component.shape==0) shape=new JPH::BoxShape(JPH::Vec3(component.halfExtent[0]*scale[0],component.halfExtent[1]*scale[1],component.halfExtent[2]*scale[2]));
                else if(component.shape==1) shape=new JPH::SphereShape(component.radius*(std::max)({scale[0],scale[1],scale[2]}));
                else if(component.halfHeight==0) shape=new JPH::SphereShape(component.radius*(std::max)(scale[0],scale[2]));
                else shape=new JPH::CapsuleShape(component.halfHeight*scale[1],component.radius*(std::max)(scale[0],scale[2]));
                // Bodyの位置にはEntity原点を渡し、質量中心への変換はJoltに任せる。
                if(center != JPH::Vec3::sZero() || localRotation != JPH::Quat::sIdentity()) {
                    shape = new JPH::RotatedTranslatedShape(center, localRotation, shape.GetPtr());
                }
                // Cookingで失敗した場合は既存Bodyを保持する。形状の準備後にIDを入れ替える。
                if(rebuild) {
                    wakeDynamics = true;
                    api.RemoveBody(found->second.id);
                    api.DestroyBody(found->second.id);
                    bodies.erase(found);
                }
                const auto motion=component.motion==0?JPH::EMotionType::Static:component.motion==1?JPH::EMotionType::Dynamic:JPH::EMotionType::Kinematic;
                JPH::BodyCreationSettings settings(shape,position,rotation,motion,static_cast<JPH::ObjectLayer>(component.motion==0?0:1));
                settings.mCollisionGroup = JPH::CollisionGroup(collisionMasks, UINT32_MAX, static_cast<uint32_t>(component.collisionLayer));
                settings.mFriction=component.friction; settings.mRestitution=component.restitution; settings.mGravityFactor=component.gravityScale; settings.mIsSensor=component.sensor;
                // 減衰と休止はJoltの積分・island管理に委ね、ECS側で二重に減衰させない。
                settings.mLinearDamping = component.linearDamping;
                settings.mAngularDamping = component.angularDamping;
                settings.mAllowSleeping = component.allowSleeping;
                if(component.motion == 1) {
                    // Joltの6軸ビットは並進、回転の順。固定軸を許可ビットから外す。
                    const int locked = component.positionConstraints | (component.rotationConstraints << 3);
                    settings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(static_cast<int>(JPH::EAllowedDOFs::All) & ~locked);
                }
                settings.mMotionQuality=component.continuous && component.motion==1 ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
                settings.mCollideKinematicVsNonDynamic=component.motion==2;
                settings.mLinearVelocity=Vector(component.velocity); settings.mAngularVelocity=Vector(component.angularVelocity); settings.mUserData=key;
                if(component.motion!=0) { settings.mOverrideMassProperties=JPH::EOverrideMassProperties::CalculateInertia; settings.mMassPropertiesOverride.mMass=component.mass; }
                auto id=api.CreateAndAddBody(settings,JPH::EActivation::Activate); if(id.IsInvalid()) { valid=false; return; }
                found=bodies.emplace(key,Body{id,component,scale,position,rotation,center,localRotation,std::string(mesh)}).first;
            } else {
                if(position!=found->second.position || rotation!=found->second.rotation) {
                    wakeDynamics |= component.motion==0;
                    api.SetPositionAndRotation(found->second.id,position,rotation,JPH::EActivation::Activate);
                }
                // solver結果を毎frame再設定すると静止bodyまで起床するため、外部変更だけ適用する。
                if(component.motion!=0 && component.velocity!=found->second.settings.velocity) api.SetLinearVelocity(found->second.id,Vector(component.velocity));
                if(component.motion!=0 && component.angularVelocity!=found->second.settings.angularVelocity) api.SetAngularVelocity(found->second.id,Vector(component.angularVelocity));
                const auto& previous = found->second.settings;
                if(component.motion == 1 && (component.linearDamping != previous.linearDamping ||
                    component.angularDamping != previous.angularDamping || component.allowSleeping != previous.allowSleeping)) {
                    {
                        // 設定だけを書き換え、Body IDと接触キャッシュは維持する。
                        JPH::BodyLockWrite lock(physics.GetBodyLockInterface(), found->second.id);
                        if(lock.Succeeded()) {
                            auto& body = lock.GetBody();
                            body.GetMotionProperties()->SetLinearDamping(component.linearDamping);
                            body.GetMotionProperties()->SetAngularDamping(component.angularDamping);
                            if(component.allowSleeping != previous.allowSleeping) {
                                body.SetAllowSleeping(component.allowSleeping);
                            }
                        }
                    }
                    // 既に休止しているBodyは休止禁止へ切り替えた時だけ起床させる。
                    // ActivateBodyは自身でlockを取得するため、上のwrite lock解放後に呼ぶ。
                    if(previous.allowSleeping && !component.allowSleeping) {
                        api.ActivateBody(found->second.id);
                    }
                }
                found->second.settings=component;
                found->second.position=position; found->second.rotation=rotation;
            }
        });
        for(auto it=bodies.begin();it!=bodies.end();) { if(keep.contains(it->first)) { ++it; continue; } api.RemoveBody(it->second.id); api.DestroyBody(it->second.id); it=bodies.erase(it); }
        if(cookingError) return std::unexpected(*cookingError);
        if(!valid) return std::unexpected(Failure("Invalid RigidBody, pose, parent hierarchy, or physics capacity."));
        // Staticの移動/撤去でも、その上でsleep中のDynamicを宙に残さない。空間最適化は計測後に検討する。
        if(wakeDynamics) for(const auto& [key,body]:bodies) { static_cast<void>(key); if(body.settings.motion==1) api.ActivateBody(body.id); }
        return {};
    }
};
PhysicsWorld::WireframeStats PhysicsWorld::CollectWireframe(Scene& scene, const WireframeOptions& options, std::vector<DebugDrawLine>& output) {
    output.clear();
    WireframeStats stats;
    const size_t budget = std::min(options.maxLines, size_t{65536});
    std::set<uint64_t> selected;
    for(const auto id : options.selected) {
        selected.insert(Key(id));
    }
    const auto collect = [&](Entity entity) {
        if(!entity.IsAlive()) {
            return;
        }
        const auto* rigid = entity.GetComponent<RigidBodyComponent>();
        const auto* collider = entity.GetComponent<ColliderComponent>();
        if(!rigid && !collider) {
            return;
        }
        const bool enabled = (!rigid || rigid->enabled) && (!collider || collider->enabled);
        if(!enabled && !options.includeDisabled) {
            return;
        }
        if(stats.truncated) {
            return;
        }
        auto settings = rigid ? *rigid : RigidBodyComponent{};
        if(!rigid) {
            settings.motion = 0;
        }
        if(collider) {
            collider->ApplyTo(settings);
        }
        const auto pose = ResolveBodyPose(scene, entity, settings.motion);
        if(!pose || (rigid && !rigid->IsValid()) || (collider && !collider->IsValid()) ||
            (settings.shape == 3 && settings.motion == 1)) {
            ++stats.skipped;
            return;
        }
        const auto& scale = pose->scale;
        const auto entityRotation = pose->rotation;
        const JPH::Vec3 position = pose->position + entityRotation * LocalCenter(collider, scale);
        const JPH::Quat rotation = entityRotation * LocalRotation(collider);
        const auto supported = [](float dimension) {
            return std::isfinite(dimension) && dimension >= .0001f && dimension <= 100000;
        };
        bool valid = Finite(position) && rotation.IsNormalized();
        const float radius = settings.radius * (settings.shape == 1 ? std::max({scale[0], scale[1], scale[2]}) : std::max(scale[0], scale[2]));
        const float height = settings.halfHeight * scale[1];
        if(settings.shape == 0) {
            for(size_t axis = 0; axis < 3; ++axis) {
                valid &= supported(settings.halfExtent[axis] * scale[axis]);
            }
        } else if(settings.shape < 3) {
            valid &= supported(radius) && (settings.shape != 2 || settings.halfHeight == 0 || supported(height));
        }
        if(!valid) {
            ++stats.skipped;
            return;
        }
        const std::array<float, 4> color = !enabled ? std::array<float, 4>{.55f, .55f, .55f, .8f} :
            settings.sensor ? std::array<float, 4>{1, .7f, .15f, 1} : std::array<float, 4>{.2f, 1, .35f, 1};
        const auto before = output.size();
        std::set<std::array<float, 6>> edges;
        const auto line = [&](std::array<float, 3> first, std::array<float, 3> second) {
            if(first == second || stats.truncated) {
                return;
            }
            if(second < first) {
                std::swap(first, second);
            }
            if(!edges.insert({first[0], first[1], first[2], second[0], second[1], second[2]}).second) {
                return;
            }
            if(output.size() >= budget) {
                stats.truncated = true;
                return;
            }
            const auto start = Array(position + rotation * Vector(first));
            const auto end = Array(position + rotation * Vector(second));
            output.push_back({start, end, color, false});
        };
        constexpr float pi = 3.14159265359f;
        constexpr int segments = 32;
        if(settings.shape == 0) {
            std::array<std::array<float, 3>, 8> corners{};
            for(size_t corner = 0; corner < corners.size(); ++corner) {
                for(size_t axis = 0; axis < 3; ++axis) {
                    corners[corner][axis] = (corner & (size_t{1} << axis) ? 1.f : -1.f) * settings.halfExtent[axis] * scale[axis];
                }
            }
            for(size_t corner = 0; corner < corners.size(); ++corner) {
                for(size_t axis = 0; axis < 3; ++axis) {
                    const auto other = corner ^ (size_t{1} << axis);
                    if(corner < other) {
                        line(corners[corner], corners[other]);
                    }
                }
            }
        } else if(settings.shape == 1 || (settings.shape == 2 && settings.halfHeight == 0)) {
            // 非一様scaleでもJolt Sphereは最大軸の半径。楕円体を表示して判定と食い違わせない。
            for(size_t plane = 0; plane < 3; ++plane) {
                for(int segment = 0; segment < segments; ++segment) {
                    const float a = 2 * pi * segment / segments, b = 2 * pi * (segment + 1) / segments;
                    std::array<float, 3> first{}, second{};
                    first[plane] = radius * std::cos(a);
                    first[(plane + 1) % 3] = radius * std::sin(a);
                    second[plane] = radius * std::cos(b);
                    second[(plane + 1) % 3] = radius * std::sin(b);
                    line(first, second);
                }
            }
        } else if(settings.shape == 2) {
            for(float sign : {-1.f, 1.f}) {
                for(int segment = 0; segment < segments; ++segment) {
                    const float a = 2 * pi * segment / segments, b = 2 * pi * (segment + 1) / segments;
                    line({radius * std::cos(a), sign * height, radius * std::sin(a)},
                         {radius * std::cos(b), sign * height, radius * std::sin(b)});
                }
                for(size_t plane = 0; plane < 2; ++plane) {
                    for(int segment = 0; segment < segments / 2; ++segment) {
                        const float a = pi * segment / (segments / 2), b = pi * (segment + 1) / (segments / 2);
                        std::array<float, 3> first{}, second{};
                        first[plane * 2] = radius * std::cos(a);
                        first[1] = sign * (height + radius * std::sin(a));
                        second[plane * 2] = radius * std::cos(b);
                        second[1] = sign * (height + radius * std::sin(b));
                        line(first, second);
                    }
                }
            }
            for(int side = 0; side < 4; ++side) {
                const float angle = pi * side / 2;
                line({radius * std::cos(angle), -height, radius * std::sin(angle)},
                     {radius * std::cos(angle), height, radius * std::sin(angle)});
            }
        } else {
            const Impl::MeshKey key{collider->meshAsset, settings.shape, scale};
            auto found = impl_->wireframeMeshes.find(key);
            if(found == impl_->wireframeMeshes.end()) {
                // debug用の借用も上限付き。solverのBody・速度・接触cacheには触れない。
                if(impl_->wireframeMeshes.size() >= 32) {
                    impl_->wireframeMeshes.erase(impl_->wireframeMeshes.begin());
                }
                auto shape = impl_->Mesh(collider->meshAsset, settings.shape, scale);
                if(!shape) {
                    ++stats.skipped;
                    return;
                }
                found = impl_->wireframeMeshes.emplace(key, *shape).first;
            }
            const auto& shape = *found->second;
            JPH::Shape::GetTrianglesContext triangles;
            // Joltの三角形は重心基準。COM offsetを戻してからEntityのposeを適用する。
            shape.GetTrianglesStart(triangles, JPH::AABox::sBiggest(), shape.GetCenterOfMass(), JPH::Quat::sIdentity(), JPH::Vec3::sReplicate(1));
            JPH::Float3 vertices[96];
            while(!stats.truncated) {
                const int count = shape.GetTrianglesNext(triangles, 32, vertices);
                if(count == 0) {
                    break;
                }
                for(int triangle = 0; triangle < count; ++triangle) {
                    for(int edge = 0; edge < 3; ++edge) {
                        const auto& first = vertices[triangle * 3 + edge];
                        const auto& second = vertices[triangle * 3 + (edge + 1) % 3];
                        line({first.x, first.y, first.z}, {second.x, second.y, second.z});
                    }
                }
            }
        }
        if(output.size() > before) {
            ++stats.drawn;
        }
    };
    // 線数制限がある全体表示でも、選択対象を先に描き編集箇所を見失わないようにする。
    std::set<uint64_t> visited;
    for(const auto id : options.selected) {
        if(visited.insert(Key(id)).second) {
            collect(scene.GetEntity(id));
        }
    }
    if(options.all) {
        scene.ForEachEntity([&](Entity entity) {
            if(!selected.contains(Key(entity.GetId()))) {
                collect(entity);
            }
        });
    }
    return stats;
}

PhysicsWorld::PhysicsWorld(ModelSource models, CollisionMatrix matrix) {
    // 登録はProcess共通だがWorld/solverは個別所有。DLL/Managed callbackをJoltへ登録しない。
    static JoltRegistration registration;
    impl_=std::make_unique<Impl>(std::move(models));
    impl_->collisionMasks->matrix = matrix;
}
PhysicsWorld::~PhysicsWorld()=default;
Result<void> PhysicsWorld::Step(Scene& scene,float deltaTime) {
    if(!std::isfinite(deltaTime)||deltaTime<0||deltaTime>1) return std::unexpected(Failure("Physics delta time must be between zero and one second."));
    if(deltaTime>0) impl_->contacts.BeginFrame();
    auto synced=impl_->Sync(scene); if(!synced) return synced;
    if(deltaTime==0) return {};
    auto& api=impl_->physics.GetBodyInterface();
    scene.ForEach<RigidBodyComponent>([&](Entity entity,RigidBodyComponent& value) {
        const auto found=impl_->bodies.find(Key(entity.GetId())); if(found==impl_->bodies.end()||value.motion!=1) return;
        if(value.force!=std::array<float,3>{}) api.AddForce(found->second.id,Vector(value.force));
        if(value.impulse!=std::array<float,3>{}) api.AddImpulse(found->second.id,Vector(value.impulse));
        value.force={}; value.impulse={};
    });
    const int steps=(std::max)(1,static_cast<int>(std::ceil(deltaTime*60)));
    if(impl_->physics.Update(deltaTime,steps,&impl_->allocator,&impl_->jobs)!=JPH::EPhysicsUpdateError::None) return std::unexpected(Failure("Jolt simulation capacity exceeded."));
    impl_->contacts.FinishFrame(impl_->physics.GetBodyLockInterface());
    for(auto& [key,body]:impl_->bodies) {
        auto entity=scene.GetEntity({static_cast<uint32_t>(key),static_cast<uint32_t>(key>>32)});
        auto* value=entity.GetComponent<RigidBodyComponent>(); auto* transform=entity.GetComponent<TransformComponent>(); if(!value||!transform) continue;
        body.position=api.GetPosition(body.id); body.rotation=api.GetRotation(body.id);
        transform->translation={body.position.GetX(),body.position.GetY(),body.position.GetZ()}; transform->rotation={body.rotation.GetX(),body.rotation.GetY(),body.rotation.GetZ(),body.rotation.GetW()};
        if(value->motion!=0) { value->velocity=Array(api.GetLinearVelocity(body.id)); value->angularVelocity=Array(api.GetAngularVelocity(body.id)); }
        body.settings.velocity=value->velocity; body.settings.angularVelocity=value->angularVelocity;
    }
    return {};
}
Result<PhysicsWorld::Hit> PhysicsWorld::Raycast(Scene& scene,const std::array<float,3>& origin,const std::array<float,3>& direction,float distance,uint32_t layerMask,bool includeTriggers,EntityId exclude) {
    for(const auto* vector:{&origin,&direction}) for(float value:*vector) if(!std::isfinite(value)) return std::unexpected(Failure("Ray contains nonfinite values."));
    const auto vector=Vector(direction); const float length=vector.Length(); if(!std::isfinite(length)||length<1e-6f||!std::isfinite(distance)||distance<=0||distance>1000000) return std::unexpected(Failure("Invalid ray direction or distance."));
    auto synced=impl_->Sync(scene); if(!synced) return std::unexpected(synced.error());
    JPH::RRayCast ray(JPH::RVec3(origin[0],origin[1],origin[2]),vector*(distance/length)); JPH::RayCastResult result;
    const RayLayerFilter filter(layerMask, includeTriggers, exclude);
    if(!impl_->physics.GetNarrowPhaseQuery().CastRay(ray,result,{}, {},filter)) return Hit{};
    const auto key=impl_->physics.GetBodyInterface().GetUserData(result.mBodyID); Hit hit; hit.entity={static_cast<uint32_t>(key),static_cast<uint32_t>(key>>32)};
    const auto point=ray.GetPointOnRay(result.mFraction); hit.point={point.GetX(),point.GetY(),point.GetZ()}; hit.distance=distance*result.mFraction;
    JPH::BodyLockRead lock(impl_->physics.GetBodyLockInterface(),result.mBodyID); if(lock.Succeeded()) hit.normal=Array(lock.GetBody().GetWorldSpaceSurfaceNormal(result.mSubShapeID2,point));
    return hit;
}
std::span<const PhysicsWorld::Contact> PhysicsWorld::Contacts() const noexcept { return impl_->contacts.Events(); }
uint32_t PhysicsWorld::DroppedContacts() const noexcept { return impl_->contacts.Dropped(); }
}
