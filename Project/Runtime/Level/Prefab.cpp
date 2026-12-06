#include "Prefab.h"

#include "LevelSerializer.h"
#include "Foundation/Logging/Logger.h"
#include "Foundation/Reflection/ReflectionTextArchive.h"
#include <locale>
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Reflection/ComponentReflection.h"
#include "Runtime/Reflection/EngineGenerated/GeneratedReflection.h"
#include "Runtime/Reflection/GamePropertyMetadata.h"
#include "Runtime/Scene/Components/GameComponentData.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Runtime/Scene/Components/ScriptComponent.h"
#include "Runtime/Scene/TransformSystem.h"

#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include <bit>
#include <cmath>
#include <fstream>
#include <sstream>

namespace NexusEngine {
    bool PrefabInstanceComponent::IsValid() const {
        return IsAssetIdentity(assetId) && instance.IsValid() && localId.IsValid();
    }

    namespace {
        class OverrideConflict : public std::runtime_error {
        public:
            using std::runtime_error::runtime_error;
        };

        using LocalKey = std::pair<uint64_t, uint64_t>;
        using References = std::map<LocalKey, PersistentId>;

        LocalKey Key(PersistentId id) {
            return {id.high, id.low};
        }

        Error PrefabError(std::string message) {
            return Error(ErrorCategory::Scene, 50, std::move(message));
        }

        // 公開値の型情報から参照だけを置換する。アセット参照や任意の文字列は素通しする。
        void RemapState(std::string& text, const References& references, bool keepExternal = false) {
            if(text.empty()) {
                return;
            }
            auto state = GamePropertyMetadata::State(text);
            bool changed = false;
            for(auto& scope : state.at("types")) {
                for(auto& kinds : scope.at("values")) {
                    for(const auto* kind : {"EntityReference", "ComponentReference"}) {
                        auto value = kinds.find(kind);
                        if(value == kinds.end()) {
                            continue;
                        }
                        const auto original = value->get<std::string>();
                        if(original.empty()) {
                            continue;
                        }
                        if(!ValidateReferenceValue(original, std::string_view(kind) == "ComponentReference")) {
                            throw std::runtime_error("Invalid entity reference in prefab.");
                        }
                        const auto id = ParseEntityReference(std::string_view(original).substr(0, 32));
                        const auto found = references.find(Key(*id));
                        if (found == references.end() && keepExternal) {
                            continue;
                        }
                        *value = found == references.end() ? std::string{} :
                            FormatEntityReference(found->second) + original.substr(32);
                        changed = true;
                    }
                }
            }
            if(changed) {
                text = state.dump();
            }
        }

        std::vector<Entity> CollectSubtree(Entity root) {
            auto& scene = *root.GetScene();
            std::unordered_map<uint32_t, std::vector<Entity>> children;
            scene.ForEach<HierarchyComponent>([&](Entity entity, const HierarchyComponent& hierarchy) {
                if(scene.IsAlive(hierarchy.parent)) {
                    children[hierarchy.parent.index].push_back(entity);
                }
            });
            std::vector<Entity> ordered{root};
            std::set<uint32_t> visited{root.GetId().index};
            for(size_t index = 0; index < ordered.size(); ++index) {
                const auto found = children.find(ordered[index].GetId().index);
                if(found == children.end()) {
                    continue;
                }
                for(Entity child : found->second) {
                    if(!visited.insert(child.GetId().index).second) {
                        throw std::runtime_error("Prefab hierarchy contains a cycle.");
                    }
                    ordered.push_back(child);
                }
            }
            return ordered;
        }

        Entity SingleRoot(Scene& scene) {
            Entity root;
            size_t roots = 0;
            scene.ForEachEntity([&](Entity entity) {
                const auto* parent = entity.GetComponent<HierarchyComponent>();
                if(!parent || !parent->parent.IsValid()) {
                    root = entity;
                    ++roots;
                }
            });
            if(roots != 1) {
                throw std::runtime_error("A prefab must have exactly one root.");
            }
            return root;
        }

        using Values = ReflectionValue::Object;

        bool SameValue(const ReflectionValue& lhs, const ReflectionValue& rhs) {
            if (lhs.data.index() != rhs.data.index()) {
                return false;
            }
            if (const auto* object = std::get_if<Values>(&lhs.data)) {
                const auto& other = std::get<Values>(rhs.data);
                return object->size() == other.size() && std::ranges::equal(*object, other,
                    [](const auto& left, const auto& right) {
                        return left.first == right.first && SameValue(left.second, right.second);
                    });
            }
            if (const auto* array = std::get_if<ReflectionValue::Array>(&lhs.data)) {
                return std::ranges::equal(*array, std::get<ReflectionValue::Array>(rhs.data), SameValue);
            }
            return std::visit([&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, Values> || std::is_same_v<T, ReflectionValue::Array>) {
                    return false;
                } else {
                    return value == std::get<T>(rhs.data);
                }
            }, lhs.data);
        }

        const ReflectionValue& Field(const Values& values, const std::string& key) {
            static const ReflectionValue absent;
            const auto found = values.find(key);
            return found == values.end() ? absent : found->second;
        }

        using Json = GamePropertyMetadata::Json;

        Json MergeProperties(const Json& base, const Json& local, const Json& incoming, const std::string& path) {
            if (local == base) {
                return incoming;
            }
            if (incoming == base || incoming == local) {
                return local;
            }
            if (!base.is_object() || !local.is_object() || !incoming.is_object()) {
                throw OverrideConflict("Prefab override conflicts at " + path);
            }
            std::set<std::string> keys;
            for (const auto* object : {&base, &local, &incoming}) {
                for (const auto& item : object->items()) {
                    keys.insert(item.key());
                }
            }
            auto merged = Json::object();
            for (const auto& key : keys) {
                const auto value = MergeProperties(base.value(key, Json{}), local.value(key, Json{}),
                    incoming.value(key, Json{}), path + "/" + key);
                if (!value.is_null()) {
                    merged[key] = value;
                }
            }
            return merged;
        }

        // Component型とProperty名を再帰的に揃える。値の追加・削除も差分に含める。
        ReflectionValue Merge(const ReflectionValue& base, const ReflectionValue& local,
            const ReflectionValue& incoming, const std::string& path = {}) {
            if (SameValue(local, base)) {
                return incoming;
            }
            if (SameValue(incoming, base) || SameValue(incoming, local)) {
                return local;
            }
            if (path.ends_with("/propertyState")) {
                const auto* before = std::get_if<std::string>(&base.data);
                const auto* edited = std::get_if<std::string>(&local.data);
                const auto* updated = std::get_if<std::string>(&incoming.data);
                if (before && edited && updated) {
                    return ReflectionValue(MergeProperties(GamePropertyMetadata::State(*before),
                        GamePropertyMetadata::State(*edited), GamePropertyMetadata::State(*updated), path).dump());
                }
            }
            const auto* before = std::get_if<Values>(&base.data);
            const auto* edited = std::get_if<Values>(&local.data);
            const auto* updated = std::get_if<Values>(&incoming.data);
            if (!before || !edited || !updated) {
                throw OverrideConflict("Prefab override conflicts at " + path);
            }
            std::set<std::string> keys;
            for (const auto* values : {before, edited, updated}) {
                for (const auto& [key, value] : *values) {
                    keys.insert(key);
                }
            }
            Values result;
            for (const auto& key : keys) {
                auto value = Merge(Field(*before, key), Field(*edited, key), Field(*updated, key), path + "/" + key);
                if (!std::holds_alternative<std::monostate>(value.data)) {
                    result.emplace(key, std::move(value));
                }
            }
            return ReflectionValue(std::move(result));
        }

        bool Tracks(const ComponentReflection::Type& type, bool root) {
            return type.nativeType != typeid(PersistentIdComponent) &&
                type.nativeType != typeid(HierarchyComponent) &&
                type.nativeType != typeid(PrefabInstanceComponent) &&
                !(root && type.nativeType == typeid(TransformComponent));
        }

        ReflectionValue CaptureScript(const ScriptComponent& script, const References& references, bool keepExternal) {
            ReflectionValue::Array order;
            Values slots;
            script.ForEachScript([&](const ScriptAttachment& original) {
                auto slot = original;
                const auto id = FormatEntityReference(slot.slotId);
                RemapState(slot.propertyState, references, keepExternal);
                order.emplace_back(id);
                if (!slots.emplace(id, CaptureReflection(slot)).second) {
                    throw std::runtime_error("Duplicate Prefab script slot.");
                }
            });
            return ReflectionValue(Values{{"order", ReflectionValue(std::move(order))},
                {"slots", ReflectionValue(std::move(slots))}});
        }

        ScriptComponent RestoreScript(const ReflectionValue& value, const References& references, bool keepExternal) {
            const auto& order = std::get<ReflectionValue::Array>(value.At("order").data);
            const auto& slots = std::get<Values>(value.At("slots").data);
            if (order.empty() || order.size() != slots.size()) {
                throw std::runtime_error("Prefab script slot order does not match the stored slots.");
            }
            ScriptComponent script;
            for (size_t index = 0; index < order.size(); ++index) {
                const auto& id = std::get<std::string>(order[index].data);
                ScriptAttachment slot;
                RestoreReflection(slots.at(id), slot);
                RemapState(slot.propertyState, references, keepExternal);
                if (index == 0) {
                    static_cast<ScriptAttachment&>(script) = std::move(slot);
                } else {
                    script.additional.push_back(std::move(slot));
                }
            }
            return script;
        }

        ReflectionValue CaptureValues(Entity entity, const ComponentReflection& registry, bool root,
            const References& references, bool keepExternal) {
            Values values;
            for (const auto& [id, type] : registry.Types()) {
                if (!Tracks(type, root) || !type.contains(entity)) {
                    continue;
                }
                if (type.nativeType == typeid(ScriptComponent)) {
                    values.emplace(id, CaptureScript(*entity.GetComponent<ScriptComponent>(), references, keepExternal));
                } else if (type.nativeType == typeid(GameComponentData)) {
                    auto component = *entity.GetComponent<GameComponentData>();
                    RemapState(component.propertyState, references, keepExternal);
                    values.emplace(id, CaptureReflection(component));
                } else {
                    values.emplace(id, type.captureEntity(entity));
                }
            }
            return ReflectionValue(std::move(values));
        }

        void RestoreValues(Entity entity, const ComponentReflection& registry, bool root, const ReflectionValue& values,
            const References& references, bool keepExternal) {
            const auto& object = std::get<Values>(values.data);
            for (const auto& [id, type] : registry.Types()) {
                if (!Tracks(type, root)) {
                    continue;
                }
                auto value = Field(object, id);
                if (std::holds_alternative<std::monostate>(value.data)) {
                    if (type.contains(entity) && !entity.GetScene()->RemoveComponent(entity.GetId(), type.nativeType)) {
                        throw std::runtime_error("Cannot remove Prefab component " + id);
                    }
                    continue;
                }
                if (type.nativeType == typeid(ScriptComponent)) {
                    value = CaptureReflection(RestoreScript(value, references, keepExternal));
                } else if (type.nativeType == typeid(GameComponentData)) {
                    GameComponentData component;
                    RestoreReflection(value, component);
                    RemapState(component.propertyState, references, keepExternal);
                    value = CaptureReflection(component);
                }
                if (type.contains(entity)) {
                    if (SameValue(type.captureEntity(entity), value)) {
                        continue;
                    }
                    if (!entity.GetScene()->RemoveComponent(entity.GetId(), type.nativeType)) {
                        throw std::runtime_error("Cannot replace Prefab component " + id);
                    }
                }
                type.restoreEntity(entity, value);
            }
        }

        std::string EncodeBaseline(const ReflectionValue& value) {
            std::ostringstream output;
            output.imbue(std::locale::classic());
            WriteReflectionTextArchive(output, value);
            return output.str();
        }

        ReflectionValue DecodeBaseline(const std::string& value) {
            std::istringstream input(value);
            input.imbue(std::locale::classic());
            return ReadReflectionTextArchive(input);
        }

        using Members = std::map<std::string, Entity, std::less<>>;

        Members DefinitionMembers(Entity root) {
            Members members;
            for (auto entity : CollectSubtree(root)) {
                const auto id = entity.GetComponent<PersistentIdComponent>()->value;
                members.emplace(FormatEntityReference(id), entity);
            }
            return members;
        }

        Members InstanceMembers(Level& level, Entity root) {
            const auto* rootLink = root.GetComponent<PrefabInstanceComponent>();
            Members members;
            level.GetScene()->ForEach<PrefabInstanceComponent>([&](Entity entity, const PrefabInstanceComponent& link) {
                if (link.instance == rootLink->instance && link.assetId == rootLink->assetId &&
                    !members.emplace(FormatEntityReference(link.localId), entity).second) {
                    throw std::runtime_error("Duplicate Prefab local ID.");
                }
            });
            std::set<uint32_t> branch{root.GetId().index};
            for (auto entity : CollectSubtree(root)) {
                if (entity == root) {
                    continue;
                }
                const auto* parent = entity.GetComponent<HierarchyComponent>();
                const auto* link = entity.GetComponent<PrefabInstanceComponent>();
                // 追加Entityは最も近いPrefabに所属させ、別の入れ子インスタンスには踏み込まない。
                if (!parent || !branch.contains(parent->parent.index) || (link && link->instance != rootLink->instance)) {
                    continue;
                }
                branch.insert(entity.GetId().index);
                if (!link) {
                    const auto id = entity.GetComponent<PersistentIdComponent>()->value;
                    if (!members.emplace(FormatEntityReference(id), entity).second) {
                        throw std::runtime_error("Duplicate Prefab local ID.");
                    }
                }
            }
            return members;
        }

        ReflectionValue CaptureGraph(Entity root, const Members& members, const ComponentReflection& registry,
            bool keepExternal, bool inheritRootTransform = false) {
            References localIds;
            for (const auto& [key, member] : members) {
                localIds.emplace(Key(member.GetComponent<PersistentIdComponent>()->value), *ParseEntityReference(key));
            }
            Values graph;
            for (const auto& [key, member] : members) {
                std::string parent;
                if (member != root) {
                    if (const auto* hierarchy = member.GetComponent<HierarchyComponent>()) {
                        if (const auto* id = member.GetScene()->GetComponent<PersistentIdComponent>(hierarchy->parent)) {
                            const auto found = localIds.find(Key(id->value));
                            if (found != localIds.end()) {
                                parent = FormatEntityReference(found->second);
                            } else if (keepExternal) {
                                parent = "scene:" + FormatEntityReference(id->value);
                            }
                        }
                    }
                }
                graph.emplace(key, ReflectionValue(Values{
                    {"parent", ReflectionValue(std::move(parent))},
                    {"components", CaptureValues(member, registry, member == root && !inheritRootTransform,
                        localIds, keepExternal)}}));
            }
            return ReflectionValue(std::move(graph));
        }

        uint64_t MixPersistentId(uint64_t value) {
            value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
            value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
            return value ^ (value >> 31);
        }

        PersistentId InheritedId(PersistentId instance, PersistentId local) {
            // 子が派生Prefabの読込時に初めて追加されても、同じ派生ルートから同じ保存IDを得る。
            auto high = MixPersistentId(instance.high ^ std::rotl(instance.low, 13) ^ MixPersistentId(local.high));
            auto low = MixPersistentId(instance.low ^ std::rotl(instance.high, 29) ^ MixPersistentId(local.low));
            return {high ? high : 1, low ? low : 1};
        }

        void RestoreGraph(Level& level, Entity root, Members members, const ReflectionValue& graphValue,
            const ComponentReflection& registry, const std::string& rootKey, const Values* assetGraph,
            const std::string& assetId, const std::string& baseline, bool inheritRootTransform) {
            const auto& graph = std::get<Values>(graphValue.data);
            if (!graph.contains(rootKey) || !members.contains(rootKey) || members.at(rootKey) != root) {
                throw std::runtime_error("Cannot change the Prefab root.");
            }
            const auto rootId = root.GetComponent<PersistentIdComponent>()->value;
            References ids;
            for (const auto& [key, node] : graph) {
                const auto local = *ParseEntityReference(key);
                if (!members.contains(key)) {
                    auto created = level.CreateEntity("Prefab Entity");
                    if (!created.IsAlive()) {
                        throw std::runtime_error("Cannot create Prefab entity.");
                    }
                    const auto id = assetGraph ? InheritedId(rootId, local) : local;
                    if (level.FindEntity(id).IsAlive()) {
                        throw std::runtime_error("Prefab entity ID collides with another entity.");
                    }
                    created.GetComponent<PersistentIdComponent>()->value = id;
                    members.emplace(key, created);
                }
                ids.emplace(Key(local), members.at(key).GetComponent<PersistentIdComponent>()->value);
            }

            // 先に変更対象を親から外す。旧階層の順序で一時的な循環が起きるのを避ける。
            for (const auto& [key, member] : members) {
                auto entity = member;
                if (key != rootKey) {
                    static_cast<void>(entity.RemoveComponent<HierarchyComponent>());
                }
            }
            TransformSystem transforms;
            for (const auto& [key, node] : graph) {
                auto entity = members.at(key);
                RestoreValues(entity, registry, entity == root && !inheritRootTransform,
                    node.At("components"), ids, assetGraph != nullptr);
                const auto& parent = std::get<std::string>(node.At("parent").data);
                if (!parent.empty()) {
                    Entity target;
                    if (parent.starts_with("scene:") && assetGraph) {
                        if (const auto id = ParseEntityReference(std::string_view(parent).substr(6))) {
                            target = level.FindEntity(*id);
                        }
                    } else if (graph.contains(parent)) {
                        target = members.at(parent);
                    }
                    if (!target.IsAlive() || !transforms.SetParent(*level.GetScene(), entity, target)) {
                        throw std::runtime_error("Cannot restore Prefab hierarchy at " + key);
                    }
                }
                if (assetGraph && assetGraph->contains(key)) {
                    PrefabInstanceComponent updated{assetId, rootId, *ParseEntityReference(key),
                        key == rootKey ? baseline : std::string{}, entity == root && inheritRootTransform};
                    if (auto* link = entity.GetComponent<PrefabInstanceComponent>()) {
                        *link = std::move(updated);
                    } else if (!entity.AddComponent<PrefabInstanceComponent>(std::move(updated))) {
                        throw std::runtime_error("Cannot update Prefab instance metadata.");
                    }
                }
            }
            for (const auto& [key, member] : members) {
                auto entity = member;
                if (!graph.contains(key)) {
                    auto& scene = *level.GetScene();
                    bool hasChildren = false;
                    scene.ForEach<HierarchyComponent>([&](Entity, const HierarchyComponent& child) {
                        hasChildren = hasChildren || child.parent == entity.GetId();
                    });
                    if (hasChildren || !level.DestroyEntity(entity)) {
                        throw std::runtime_error("Cannot delete a Prefab entity with surviving children.");
                    }
                } else if (assetGraph && !assetGraph->contains(key)) {
                    static_cast<void>(entity.RemoveComponent<PrefabInstanceComponent>());
                }
            }
            if (auto validated = transforms.Update(*level.GetScene()); !validated) {
                throw std::runtime_error(validated.error().GetMessageText());
            }
        }

        void ValidateDependencies(const std::filesystem::path& assets, const std::filesystem::path& path,
            Level& definition, std::set<std::filesystem::path>& active, std::set<std::filesystem::path>& complete) {
            const auto canonical = std::filesystem::weakly_canonical(path);
            if (complete.contains(canonical)) {
                return;
            }
            if (active.size() >= 32 || !active.insert(canonical).second) {
                throw std::runtime_error("Circular or excessively deep Prefab dependency.");
            }
            std::set<std::string> references;
            definition.GetScene()->ForEach<PrefabInstanceComponent>([&](Entity, const PrefabInstanceComponent& link) {
                references.insert(link.assetId);
            });
            for (const auto& reference : references) {
                const auto dependency = ResolveAssetIdentity(assets, reference);
                if (!dependency) {
                    throw std::runtime_error(dependency.error().GetMessageText());
                }
                Level nested("Prefab dependency", definition.GetReflectionRegistration());
                if (auto loaded = PrefabSerializer::Load(*dependency, nested); !loaded) {
                    throw std::runtime_error(loaded.error().GetMessageText());
                }
                ValidateDependencies(assets, *dependency, nested, active, complete);
            }
            active.erase(canonical);
            complete.insert(canonical);
        }

        // 先に全Entityを確保し、階層・参照の復元を生成順から分離する。
        Entity CopySubtree(const std::vector<Entity>& source, Level& destination, bool preserveIds,
            Entity parent, const TransformComponent* transform, const PrefabReference* reference = nullptr, bool duplicate = false,
            bool retainRootLink = false) {
            ComponentReflection registry;
            destination.GetReflectionRegistration().RegisterComponents(registry);
            auto& scene = *destination.GetScene();
            std::unordered_map<uint32_t, Entity> copies;
            References references;
            std::vector<Entity> created;
            created.reserve(source.size());
            std::string baseline;
            if (reference && !duplicate) {
                baseline = EncodeBaseline(CaptureGraph(source.front(), DefinitionMembers(source.front()), registry, false));
            }
            try {
                for(auto entity : source) {
                    const auto* name = entity.GetComponent<NameComponent>();
                    const auto* persistent = entity.GetComponent<PersistentIdComponent>();
                    if(!name || !persistent || !persistent->value.IsValid() || !entity.HasComponent<TransformComponent>()) {
                        throw std::runtime_error("Prefab entity is missing required components.");
                    }
                    const auto localId = persistent->value;
                    auto copy = destination.CreateEntity(name->name);
                    if(!copy.IsAlive()) {
                        throw std::runtime_error("Failed to create prefab entity.");
                    }
                    created.push_back(copy);
                    auto& id = copy.GetComponent<PersistentIdComponent>()->value;
                    if(preserveIds) {
                        id = localId;
                    }
                    if(!references.emplace(Key(localId), id).second) {
                        throw std::runtime_error("Duplicate prefab local ID.");
                    }
                    copies.emplace(entity.GetId().index, copy);
                }
                // Levelが保存できないComponentをPrefabでも黙って捨てない。
                std::set<std::type_index> supported;
                for(const auto& [id, type] : registry.Types()) {
                    supported.insert(type.nativeType);
                }
                source.front().GetScene()->ForEachStorageInfo([&](std::type_index type, size_t size) {
                    if(size && !supported.contains(type)) {
                        throw std::runtime_error("Prefab source contains an unregistered component storage.");
                    }
                });
                for(size_t index = 0; index < source.size(); ++index) {
                    auto original = source[index];
                    auto copy = created[index];
                    const auto& local = index == 0 && transform ? *transform : *original.GetComponent<TransformComponent>();
                    const float transformValues[] = {local.translation.x, local.translation.y, local.translation.z,
                        local.scale.x, local.scale.y, local.scale.z, local.rotation.LengthSquared()};
                    if(!std::ranges::all_of(transformValues, [](float value) {
                           return std::isfinite(value);
                       }) ||
                       local.rotation.LengthSquared() <= 0.0f) {
                        throw std::runtime_error("Invalid prefab transform.");
                    }
                    auto& output = *copy.GetComponent<TransformComponent>();
                    output.translation = local.translation;
                    output.rotation = local.rotation;
                    output.scale = local.scale;
                    for(const auto& [id, type] : registry.Types()) {
                        if(type.nativeType == typeid(NameComponent) || type.nativeType == typeid(PersistentIdComponent) ||
                           type.nativeType == typeid(TransformComponent) || type.nativeType == typeid(HierarchyComponent) ||
                           type.nativeType == typeid(PrefabInstanceComponent)) {
                            continue;
                        }
                        if(type.contains(original)) {
                            type.restoreEntity(copy, type.captureEntity(original));
                        }
                    }
                    if(auto* script = copy.GetComponent<ScriptComponent>()) {
                        script->ForEachScript([&](ScriptAttachment& slot) {
                            RemapState(slot.propertyState, references, duplicate);
                        });
                    }
                    if(auto* values = copy.GetComponent<GameComponentData>()) {
                        RemapState(values->propertyState, references, duplicate);
                    }
                    if (preserveIds) {
                        // Nested Prefabの参照はファイルに残し、ルート自身の参照はVariantの場合だけ残す。
                        if (const auto* nested = original.GetComponent<PrefabInstanceComponent>(); nested &&
                            references.contains(Key(nested->instance)) &&
                            (retainRootLink || nested->instance != source.front().GetComponent<PersistentIdComponent>()->value)) {
                            if (!copy.AddComponent<PrefabInstanceComponent>(*nested)) {
                                throw std::runtime_error("Cannot save nested Prefab metadata.");
                            }
                        }
                    }
                    if (reference && !duplicate) {
                        const auto localId = original.GetComponent<PersistentIdComponent>()->value;
                        const auto instance = created.front().GetComponent<PersistentIdComponent>()->value;
                        if (!copy.AddComponent<PrefabInstanceComponent>(PrefabInstanceComponent{
                            reference->assetId, instance, localId, index == 0 ? baseline : std::string{}})) {
                            throw std::runtime_error("Cannot attach Prefab instance metadata.");
                        }
                    }
                    if (duplicate) {
                        if (const auto* existing = original.GetComponent<PrefabInstanceComponent>()) {
                            const auto instance = references.find(Key(existing->instance));
                            // コピー範囲に属する複数のインスタンスを、それぞれの新しいルートへ付け直す。
                            if (instance != references.end()) {
                                auto link = *existing;
                                link.instance = instance->second;
                                if (!copy.AddComponent<PrefabInstanceComponent>(std::move(link))) {
                                    throw std::runtime_error("Cannot duplicate Prefab instance metadata.");
                                }
                            }
                        }
                    }
                    if(index != 0) {
                        // 検証済みの親優先リストからの接続は循環しない。各Entityで祖先を再走査しない。
                        const auto target = copies.at(original.GetComponent<HierarchyComponent>()->parent.index);
                        if(!copy.AddComponent<HierarchyComponent>(HierarchyComponent{target.GetId()})) {
                            throw std::runtime_error("Cannot restore prefab hierarchy.");
                        }
                    } else if(parent.IsAlive() && !TransformSystem{}.SetParent(scene, copy, parent)) {
                        throw std::runtime_error("Cannot attach the prefab root to its parent.");
                    }
                }
                return created.front();
            } catch(...) {
                // 子から逆順に破棄する。既存Entityには一切書き込まない。
                for(auto it = created.rbegin(); it != created.rend(); ++it) {
                    destination.DestroyEntity(*it);
                }
                throw;
            }
        }
    }

    static Result<std::string> SerializePrefab(const std::filesystem::path& path, Level& source,
        Entity root, bool retainRootLink) {
        if(path.extension() != ".nxprefab" || !root.IsAlive() || root.GetScene() != source.GetScene()) {
            return std::unexpected(PrefabError("Invalid prefab output path or source root."));
        }
        try {
            Level staging("Prefab", source.GetReflectionRegistration());
            if(auto loaded = staging.LoadEmpty(); !loaded) {
                return std::unexpected(loaded.error());
            }
            CopySubtree(CollectSubtree(root), staging, true, {}, nullptr, nullptr, false, retainRootLink);
            if (!source.ResourceRoot().empty() || !source.InputAssetRoot().empty()) {
                const auto assets = source.InputAssetRoot().empty() ? source.ResourceRoot() / "Assets" : source.InputAssetRoot();
                std::set<std::filesystem::path> active, complete;
                ValidateDependencies(assets, path, staging, active, complete);
            }
            std::ostringstream output;
            output << "NEXUS_PREFAB 1\n";
            if(auto saved = LevelSerializer::Save(output, staging); !saved) {
                return std::unexpected(saved.error());
            }
            return output.str();
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<void> PrefabSerializer::Save(const std::filesystem::path& path, Level& source, Entity root,
        bool replace, bool retainRootLink) {
        auto bytes = SerializePrefab(path, source, root, retainRootLink);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        return WriteFileAtomically(path, *bytes, replace);
    }

    Result<void> PrefabSerializer::SaveDocument(const std::filesystem::path& path, Level& level, bool replace) {
        if(!level.GetScene()) {
            return std::unexpected(PrefabError("Prefab document is unloaded."));
        }
        try {
            return Save(path, level, SingleRoot(*level.GetScene()), replace, true);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    static Result<void> ReadPrefabDocument(std::istream& input, const std::filesystem::path& path,
        Level& destination) {
        std::string header;
        if (path.extension() != ".nxprefab" || !std::getline(input, header) || header != "NEXUS_PREFAB 1") {
            return std::unexpected(PrefabError("Invalid prefab header or version."));
        }
        return LevelSerializer::Load(input, destination, true);
    }

    Result<void> PrefabSerializer::Load(const std::filesystem::path& path, Level& destination) {
        try {
            std::ifstream input(NativeFilePath(path), std::ios::binary);
            return ReadPrefabDocument(input, path, destination);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    static Result<void> LoadResolvedPrefab(const std::filesystem::path& path, Level& destination,
        const std::filesystem::path& assets, std::istream* staged = nullptr) {
        // Runtimeとサムネイルのworkerは、それぞれの読込経路だけで循環を検出する。
        thread_local std::vector<std::filesystem::path> resolving;
        try {
            const auto canonical = std::filesystem::weakly_canonical(path);
            if (resolving.size() >= 32 || std::ranges::find(resolving, canonical) != resolving.end()) {
                throw std::runtime_error("Circular or excessively deep Prefab dependency.");
            }
            resolving.push_back(canonical);
            struct PopPath {
                std::vector<std::filesystem::path>& paths;
                ~PopPath() {
                    paths.pop_back();
                }
            } pop{resolving};

            if (auto loaded = staged ? ReadPrefabDocument(*staged, path, destination)
                                     : PrefabSerializer::Load(path, destination); !loaded) {
                return loaded;
            }
            std::vector<PersistentId> instances;
            destination.GetScene()->ForEach<PrefabInstanceComponent, PersistentIdComponent>(
                [&](Entity, const PrefabInstanceComponent& link, const PersistentIdComponent& id) {
                    if (link.instance == id.value) {
                        instances.push_back(id.value);
                    }
                });
            for (const auto id : instances) {
                // 依存先アセットは元のUUIDで解決し、Prefab文書内の上書き値を三者比較で維持する。
                auto updated = PrefabSerializer::UpdateInstance(assets, destination, destination.FindEntity(id),
                    PrefabSerializer::Update::Refresh);
                if (!updated) {
                    return updated;
                }
            }
            return {};
        } catch (const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<void> PrefabSerializer::LoadResolved(const std::filesystem::path& path, Level& destination,
        const std::filesystem::path& assets) {
        return LoadResolvedPrefab(path, destination, assets);
    }

    Result<void> PrefabSerializer::SaveVariant(const std::filesystem::path& path, Level& host,
        const std::filesystem::path& assets, const std::filesystem::path& base) {
        try {
            auto identity = EnsureAssetIdentity(assets, base);
            if (!identity) {
                return std::unexpected(identity.error());
            }
            Level source("Prefab base", host.GetReflectionRegistration());
            if (auto loaded = LoadResolved(base, source, assets); !loaded) {
                return loaded;
            }
            Level variant("Prefab variant", host.GetReflectionRegistration());
            if (auto loaded = variant.LoadEmpty(); !loaded) {
                return loaded;
            }
            const PrefabReference reference{*identity};
            auto baseRoot = SingleRoot(*source.GetScene());
            auto variantRoot = CopySubtree(CollectSubtree(baseRoot), variant, false, {}, nullptr, &reference);
            ComponentReflection registry;
            host.GetReflectionRegistration().RegisterComponents(registry);
            auto* link = variantRoot.GetComponent<PrefabInstanceComponent>();
            link->inheritRootTransform = true;
            link->baseline = EncodeBaseline(CaptureGraph(baseRoot, DefinitionMembers(baseRoot), registry, false, true));
            return SaveDocument(path, variant, false);
        } catch (const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<void> PrefabSerializer::RecordBaseline(Level& level, Entity root) {
        try {
            ComponentReflection registry;
            level.GetReflectionRegistration().RegisterComponents(registry);
            auto* link = root.GetComponent<PrefabInstanceComponent>();
            if (!link) {
                throw std::runtime_error("Prefab root has no link.");
            }
            link->baseline = EncodeBaseline(CaptureGraph(root, InstanceMembers(level, root), registry,
                false, link->inheritRootTransform));
            return {};
        } catch (const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    // 候補Scene内の一つのインスタンスを更新する。競合はSceneを書き換える前に判定する。
    static bool MergeInstance(Level& level, Entity selected, PrefabSerializer::Update operation,
        Level& definition, std::unique_ptr<Scene>* original = nullptr) {
        using Update = PrefabSerializer::Update;
        const auto* selectedLink = selected.GetComponent<PrefabInstanceComponent>();
        if (!selectedLink) {
            throw std::runtime_error("Select a Prefab instance.");
        }
        const auto instance = selectedLink->instance;
        const auto assetId = selectedLink->assetId;
        auto root = level.FindEntity(instance);
        if (!root.IsAlive() || !root.HasComponent<PrefabInstanceComponent>()) {
            throw std::runtime_error("Prefab instance root is missing.");
        }
        const auto* link = root.GetComponent<PrefabInstanceComponent>();
        const auto rootKey = FormatEntityReference(link->localId);
        const bool inheritRootTransform = link->inheritRootTransform;
        const auto sourceRoot = SingleRoot(*definition.GetScene());
        const auto source = DefinitionMembers(sourceRoot);
        ComponentReflection registry;
        level.GetReflectionRegistration().RegisterComponents(registry);
        const auto incoming = CaptureGraph(sourceRoot, source, registry, false, inheritRootTransform);
        const auto current = CaptureGraph(root, InstanceMembers(level, root), registry, true, inheritRootTransform);
        const bool apply = operation == Update::Apply;
        const auto local = apply ? CaptureGraph(root, InstanceMembers(level, root), registry,
            false, inheritRootTransform) : current;
        auto merged = incoming;
        if (operation != Update::Revert) {
            if (link->baseline.empty()) {
                if (!SameValue(current, incoming)) {
                    throw OverrideConflict("Prefab baseline is missing. Revert the instance to establish a baseline.");
                }
            } else {
                merged = Merge(DecodeBaseline(link->baseline), local, incoming);
            }
        }
        const auto& assetValues = apply ? merged : incoming;
        const auto newBaseline = EncodeBaseline(assetValues);
        const auto sceneValues = apply ? Merge(local, current, merged) : merged;
        if (SameValue(sceneValues, current) && newBaseline == link->baseline &&
            (!apply || SameValue(merged, incoming))) {
            return false;
        }
        if (apply) {
            RestoreGraph(definition, sourceRoot, source, merged, registry, rootKey, nullptr, {}, {}, inheritRootTransform);
        }

        // Runtimeの単独更新では、変更が確定した時点でだけ作業用Sceneを作る。
        if (original) {
            auto candidate = level.GetScene()->Clone();
            if (!candidate) {
                throw std::runtime_error("Cannot copy the Prefab instance scene.");
            }
            *original = level.ExchangeScene(std::move(candidate));
            root = level.FindEntity(instance);
        }
        RestoreGraph(level, root, InstanceMembers(level, root), sceneValues, registry, rootKey,
            &std::get<Values>(assetValues.data), assetId, newBaseline, inheritRootTransform);
        return true;
    }

    static Result<bool> UpdateCandidate(const std::filesystem::path& assets, Level& level,
        Entity selected, PrefabSerializer::Update operation, bool refreshPeers,
        const PrefabSerializer::AssetStaging& stage, std::unique_ptr<Scene>* original = nullptr) {
        using Update = PrefabSerializer::Update;
        try {
            const auto* link = selected.GetComponent<PrefabInstanceComponent>();
            if (!link) {
                return std::unexpected(PrefabError("Select a Prefab instance."));
            }
            const auto assetId = link->assetId;
            const auto instance = link->instance;
            auto path = ResolveAssetIdentity(assets, assetId);
            if (!path) {
                return std::unexpected(path.error());
            }
            const auto modified = std::filesystem::last_write_time(*path);
            Level definition("Prefab", level.GetReflectionRegistration());
            if (auto loaded = PrefabSerializer::LoadResolved(*path, definition, assets); !loaded) {
                return std::unexpected(loaded.error());
            }
            if (!MergeInstance(level, selected, operation, definition, original)) {
                return false;
            }
            if (operation != Update::Apply) {
                return true;
            }

            auto bytes = SerializePrefab(*path, definition, SingleRoot(*definition.GetScene()), true);
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (refreshPeers) {
                // 保存後の再読込で初めて発覚していた書式エラーを、アセットの置換前に検出する。
                std::istringstream input(*bytes);
                Level validated("Prefab", level.GetReflectionRegistration());
                if (auto loaded = LoadResolvedPrefab(*path, validated, assets, &input); !loaded) {
                    return std::unexpected(loaded.error());
                }

                std::vector<PersistentId> peers;
                level.GetScene()->ForEach<PrefabInstanceComponent, PersistentIdComponent>(
                    [&](Entity, const PrefabInstanceComponent& other, const PersistentIdComponent& id) {
                        if (other.assetId == assetId && other.instance == id.value && id.value != instance) {
                            peers.push_back(id.value);
                        }
                    });
                for (const auto id : peers) {
                    try {
                        MergeInstance(level, level.FindEntity(id), Update::Refresh, validated);
                    } catch (const OverrideConflict& conflict) {
                        // 編集内容が競合するインスタンスは既存の基準値と上書き値を維持する。
                        NEXUS_LOG_WARNING("Prefab", conflict.what());
                    }
                }
            }
            if (std::filesystem::last_write_time(*path) != modified) {
                return std::unexpected(PrefabError("Prefab asset changed during Apply."));
            }
            if (auto staged = stage(*path, std::move(*bytes)); !staged) {
                return std::unexpected(staged.error());
            }
            return true;
        } catch (const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<bool> PrefabSerializer::UpdateEditingCandidate(const std::filesystem::path& assets, Level& level,
        Entity selected, Update operation, const AssetStaging& stage) {
        return UpdateCandidate(assets, level, selected, operation, true, stage);
    }

    Result<void> PrefabSerializer::UpdateInstance(const std::filesystem::path& assets, Level& level,
        Entity selected, Update operation, bool* changed) {
        if (changed) {
            *changed = false;
        }
        std::unique_ptr<Scene> original;
        const auto updated = UpdateCandidate(assets, level, selected, operation, false,
            [](const std::filesystem::path& path, std::string bytes) {
                return WriteFileAtomically(path, bytes, true);
            }, &original);
        if (!updated && original) {
            level.ExchangeScene(std::move(original));
        }
        if (!updated) {
            return std::unexpected(updated.error());
        }
        if (changed) {
            *changed = *updated;
        }
        return {};
    }

    Result<Entity> Level::DuplicatePrefab(Entity root) {
        if(!root.IsAlive() || root.GetScene() != GetScene()) {
            return std::unexpected(PrefabError("Invalid prefab root."));
        }
        const auto* link = root.GetComponent<PrefabInstanceComponent>();
        if(!link || link->instance != root.GetComponent<PersistentIdComponent>()->value) {
            return std::unexpected(PrefabError("Select the root of a prefab instance."));
        }
        try {
            const auto* hierarchy = root.GetComponent<HierarchyComponent>();
            const auto parent = hierarchy ? GetScene()->GetEntity(hierarchy->parent) : Entity{};
            const PrefabReference reference{link->assetId};
            return CopySubtree(CollectSubtree(root), *this, false, parent, nullptr, &reference, true);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<Entity> Level::Instantiate(const PrefabReference& reference, const PrefabPlacement& placement) {
        if(!GetScene() || ResourceRoot().empty() || !IsAssetIdentity(reference.assetId) ||
           (placement.parent.GetScene() && (!placement.parent.IsAlive() || placement.parent.GetScene() != GetScene()))) {
            return std::unexpected(PrefabError("Invalid prefab reference, destination or parent."));
        }
        try {
            const auto assets = InputAssetRoot().empty() ? ResourceRoot() / "Assets" : InputAssetRoot();
            auto path = ResolveAssetIdentity(assets, reference.assetId);
            if(!path) {
                return std::unexpected(path.error());
            }
            const auto modified = std::filesystem::last_write_time(*path);
            const auto size = std::filesystem::file_size(*path);
            auto found = prefabCache_.find(reference.assetId);
            if(found == prefabCache_.end() || found->second.file != *path ||
               found->second.modified != modified || found->second.size != size) {
                // 参照解決後のファイルに変更があった場合だけ解析する。壊れた新内容へ旧定義を代用しない。
                auto definition = std::make_unique<Level>("Prefab", GetReflectionRegistration());
                if(auto loaded = PrefabSerializer::Load(*path, *definition); !loaded) {
                    return std::unexpected(loaded.error());
                }
                if(prefabCache_.size() >= 32 && found == prefabCache_.end()) {
                    prefabCache_.clear();
                }
                found = prefabCache_.insert_or_assign(reference.assetId,
                    CachedPrefab{*path, modified, size, std::move(definition)}).first;
            }
            Level resolved("Prefab dependencies", GetReflectionRegistration());
            auto* definition = found->second.definition.get();
            bool hasDependencies = false;
            definition->GetScene()->ForEach<PrefabInstanceComponent>([&](Entity, const PrefabInstanceComponent&) {
                hasDependencies = true;
            });
            if (hasDependencies) {
                // 依存先だけが更新された場合にも、親Prefabのキャッシュを使い回さない。
                if (auto loaded = PrefabSerializer::LoadResolved(*path, resolved, assets); !loaded) {
                    return std::unexpected(loaded.error());
                }
                definition = &resolved;
            }
            auto root = SingleRoot(*definition->GetScene());
            auto local = placement.transform.value_or(*root.GetComponent<TransformComponent>());
            if(placement.translation) {
                local.translation = *placement.translation;
            }
            return CopySubtree(CollectSubtree(root), *this, false, placement.parent, &local, &reference);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }
}
