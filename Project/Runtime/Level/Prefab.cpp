#include "Prefab.h"

#include "LevelSerializer.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Reflection/ComponentReflection.h"
#include "Runtime/Reflection/GamePropertyMetadata.h"
#include "Runtime/Scene/Components/GameComponentData.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Runtime/Scene/Components/ScriptComponent.h"
#include "Runtime/Scene/TransformSystem.h"

#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include <cmath>
#include <fstream>
#include <sstream>

namespace NexusEngine {
    bool PrefabInstanceComponent::IsValid() const {
        return IsAssetIdentity(assetId) && instance.IsValid() && localId.IsValid();
    }

    namespace {
        using LocalKey = std::pair<uint64_t, uint64_t>;
        using References = std::map<LocalKey, PersistentId>;

        LocalKey Key(PersistentId id) {
            return {id.high, id.low};
        }

        Error PrefabError(std::string message) {
            return Error(ErrorCategory::Scene, 50, std::move(message));
        }

        // 公開値の型情報から参照だけを置換する。アセット参照や任意の文字列は素通しする。
        void RemapState(std::string& text, const References& references) {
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

        // 先に全Entityを確保し、階層・参照の復元を生成順から分離する。
        Entity CopySubtree(const std::vector<Entity>& source, Level& destination, bool preserveIds,
            Entity parent, const TransformComponent* transform, const PrefabReference* reference = nullptr, bool duplicate = false) {
            ComponentReflection registry;
            destination.GetReflectionRegistration().RegisterComponents(registry);
            auto& scene = *destination.GetScene();
            std::unordered_map<uint32_t, Entity> copies;
            References references;
            std::vector<Entity> created;
            created.reserve(source.size());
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
                            RemapState(slot.propertyState, references);
                        });
                    }
                    if(auto* values = copy.GetComponent<GameComponentData>()) {
                        RemapState(values->propertyState, references);
                    }
                    if(reference) {
                        const auto* existing = duplicate ? original.GetComponent<PrefabInstanceComponent>() : nullptr;
                        if(existing && existing->instance != source.front().GetComponent<PersistentIdComponent>()->value) {
                            throw std::runtime_error("Cannot duplicate a nested Prefab link.");
                        }
                        if(!duplicate || existing) {
                            const auto localId = existing ? existing->localId :
                                original.GetComponent<PersistentIdComponent>()->value;
                            if(!copy.AddComponent<PrefabInstanceComponent>(PrefabInstanceComponent{
                                reference->assetId, created.front().GetComponent<PersistentIdComponent>()->value, localId})) {
                                throw std::runtime_error("Cannot attach prefab instance metadata.");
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

    Result<void> PrefabSerializer::Save(const std::filesystem::path& path, Level& source, Entity root, bool replace) {
        if(path.extension() != ".nxprefab" || !root.IsAlive() || root.GetScene() != source.GetScene()) {
            return std::unexpected(PrefabError("Invalid prefab output path or source root."));
        }
        try {
            Level staging("Prefab", source.GetReflectionRegistration());
            if(auto loaded = staging.LoadEmpty(); !loaded) {
                return loaded;
            }
            CopySubtree(CollectSubtree(root), staging, true, {}, nullptr);
            std::ostringstream output;
            output << "NEXUS_PREFAB 1\n";
            if(auto saved = LevelSerializer::Save(output, staging); !saved) {
                return saved;
            }
            return WriteFileAtomically(path, output.str(), replace);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<void> PrefabSerializer::SaveDocument(const std::filesystem::path& path, Level& level, bool replace) {
        if(!level.GetScene()) {
            return std::unexpected(PrefabError("Prefab document is unloaded."));
        }
        try {
            return Save(path, level, SingleRoot(*level.GetScene()), replace);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
    }

    Result<void> PrefabSerializer::Load(const std::filesystem::path& path, Level& destination) {
        try {
            std::ifstream input(NativeFilePath(path), std::ios::binary);
            std::string header;
            if(path.extension() != ".nxprefab" || !std::getline(input, header) || header != "NEXUS_PREFAB 1") {
                return std::unexpected(PrefabError("Invalid prefab header or version."));
            }
            return LevelSerializer::Load(input, destination, true);
        } catch(const std::exception& exception) {
            return std::unexpected(PrefabError(exception.what()));
        }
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
            auto root = SingleRoot(*found->second.definition->GetScene());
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
