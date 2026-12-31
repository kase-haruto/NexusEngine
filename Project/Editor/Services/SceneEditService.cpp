#include "SceneEditService.h"
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Model/ModelInstance.h"
#include <cmath>
#include "Runtime/Level/Prefab.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/TransformSystem.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyRendererComponent.h"
#include "Runtime/Scene/Components/SkyAtmosphereComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ExponentialHeightFogComponent.h"

#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/ScriptComponent.h"
#include <algorithm>
#include <map>
#include <set>
#include <fstream>
#include <iterator>

namespace NexusEngine {
namespace {
    std::optional<std::string> ReadPrefabBytes(const std::filesystem::path& path) {
        std::ifstream input(NativeFilePath(path), std::ios::binary);
        if (!input) {
            return std::nullopt;
        }
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    struct PrefabAssetEdit {
        std::filesystem::path file;
        std::string before, after;

        bool Restore(bool undo) const {
            const auto& expected = undo ? after : before;
            const auto& desired = undo ? before : after;
            const auto current = ReadPrefabBytes(file);
            // 外部変更があればUndo位置を進めず、アセットを意図せず上書きしない。
            return current && *current == expected &&
                (expected == desired || WriteFileAtomically(file, desired, true).has_value());
        }
    };
}

bool SceneEditService::AddComponent(const TypeDescriptor& type) {
    return AddComponent(type, session_.Selection().All());
}
bool SceneEditService::AddComponents(std::span<const TypeDescriptor *const> types,
                                     std::span<const PersistentId> targets) {
    if (types.empty() || types.size() > 256 || targets.empty()) {
        return false;
    }
    const std::vector<PersistentId> ids(targets.begin(), targets.end());
    // 複数型と複数Entityも一つのWorld交換へ通し、途中の失敗を全体rollbackする。
    return Execute("edit.addComponent", [types, &ids](Level &level) {
        bool changed = false;
        for (const auto *type : types) {
            if (!type || !type->add || !type->contains) {
                return false;
            }
            for (const auto id : ids) {
                auto entity = level.FindEntity(id);
                if (!entity.IsAlive()) {
                    return false;
                }
                if (type->contains(entity)) {
                    continue;
                }
                if (!type->add(entity)) {
                    return false;
                }
                changed = true;
            }
        }
        return changed;
    });
}
bool SceneEditService::AddScriptInstance(const TypeDescriptor& type) {
    return AddScriptInstance(type, session_.Selection().All());
}
bool SceneEditService::AddScriptInstance(const TypeDescriptor& type, std::span<const PersistentId> targets) {
    if(!type.addInstance) {
        return false;
    }
    const std::vector<PersistentId> ids(targets.begin(), targets.end());
    if (ids.empty()) {
        return false;
    }
    return Execute("edit.addComponent", [&type, &ids](Level& level) {
        for (auto id : ids) {
            auto entity = level.FindEntity(id);
            if (!entity.IsAlive() || !type.addInstance(entity)) {
                return false;
            }
        }
        return true;
    });
}
bool SceneEditService::AttachGeneratedScript(std::string_view type, std::span<const PersistentId> targets) {
    // 生成器の永続IDはビルド前から保存できる。実行型への解決は既存ランタイムが行う。
    if(type.empty() || targets.empty()) {
        return false;
    }
    return Execute("edit.addComponent", [type, targets](Level& level) {
        for(const auto id : targets) {
            auto entity = level.FindEntity(id);
            if(!entity.IsAlive()) {
                return false;
            }
            auto* scripts = entity.GetComponent<ScriptComponent>();
            if(!scripts) {
                scripts = entity.AddComponent<ScriptComponent>();
            }
            if(!scripts || scripts->additional.size() >= 31 || scripts->FindScript(type)) {
                return false;
            }
            if(scripts->scriptType.empty()) {
                scripts->scriptType = type;
            } else {
                ScriptAttachment slot;
                slot.scriptType = type;
                scripts->additional.push_back(std::move(slot));
            }
        }
        return true;
    });
}

bool SceneEditService::RemoveValueComponent(const TypeDescriptor& type) {
    if(!type.valueBacked) {
        return false;
    }
    return RemoveComponent(type);
}
bool SceneEditService::RemoveComponent(const TypeDescriptor& type, std::optional<size_t> occurrence) {
    return RemoveComponentFrom(type, session_.Selection().All(), occurrence);
}
bool SceneEditService::RemoveComponentFrom(const TypeDescriptor& type, std::span<const PersistentId> selectedTargets,
    std::optional<size_t> occurrence) {
    // 追加を公開しない必須型は解除しない。具体的なEngine型名には依存しない。
    if(!type.contains || (!type.add && !type.addInstance) ||
        (occurrence ? (!type.instances || !type.removeInstance) : !type.remove)) {
        return false;
    }
    const std::vector<PersistentId> targets(selectedTargets.begin(), selectedTargets.end());
    if(targets.empty()) {
        return false;
    }
    // Scene複製・交換・Undoは追加と同じtransactionへ通し、失敗時は全対象を復元する。
    return Execute("edit.removeComponent", [&type, &targets, occurrence](Level& level) {
        bool changed = false;
        for(const auto id : targets) {
            auto entity = level.FindEntity(id);
            if(!entity.IsAlive()) {
                return false;
            }
            if(!type.contains(entity)) {
                continue;
            }
            if(occurrence) {
                const auto instances = type.instances(entity);
                if(*occurrence >= instances.size()) {
                    continue;
                }
                if(!type.removeInstance(entity, instances[*occurrence])) {
                    return false;
                }
            } else if(type.instances && type.removeInstance) {
                // 全解除も一つの履歴へまとめる。IDは値コピーし、削除後の参照を使わない。
                const auto instances = type.instances(entity);
                for(const auto instance : instances) {
                    if(!type.removeInstance(entity, instance)) {
                        return false;
                    }
                }
            } else if(!type.remove(entity)) {
                return false;
            }
            changed = true;
        }
        return changed;
    });
}
bool SceneEditService::AddComponent(const TypeDescriptor& type, std::span<const PersistentId> targets) {
    if(!type.add || targets.empty()) return false;
    // World交換で選択サービスの格納領域が変わっても、対象IDの値を保持する。
    const std::vector<PersistentId> ids(targets.begin(), targets.end());
    return Execute("edit.addComponent", [&type, &ids](Level& level) {
        bool changed = false;
        for(auto id : ids) {
            auto entity = level.FindEntity(id);
            if(!entity.IsAlive()) return false;
            if(type.contains(entity)) continue;
            if(!type.add(entity)) return false;
            changed = true;
        }
        return changed;
    });
}
bool SceneEditService::Execute(std::string label, const std::function<bool(Level&)>& apply,
    std::function<bool(bool)> restoreAsset) {
    auto* level = session_.GetLevel();
    if(!level || !level->GetScene() || session_.IsPlaying()) return false;
    properties_.Commit();
    auto candidate = level->GetScene()->Clone();
    if(!candidate) return false;
    const std::vector<PersistentId> selected(session_.Selection().All().begin(), session_.Selection().All().end());
    auto original = level->ExchangeScene(std::move(candidate));
    const auto restoreSelection = [&] {
        // 明示対象編集で元のWorkspace選択がそのままならRevisionも変更しない。
        if (!std::ranges::equal(session_.Selection().All(), selected)) {
            session_.Selection().Replace(selected);
        }
    };
    bool assetCommitted = false;
    try {
        if(!apply(*level)) {
            level->ExchangeScene(std::move(original));
            restoreSelection(); return false;
        }
        auto result = level->GetScene()->Clone();
        if(!result) {
            level->ExchangeScene(std::move(original));
            restoreSelection(); return false;
        }
        // immutable snapshotはUndo/Redo closure間だけで共有。GPU資源は含まない。
        auto beforeSnapshot = original->Clone();
        if (!beforeSnapshot) {
            level->ExchangeScene(std::move(original));
            restoreSelection();
            return false;
        }
        std::shared_ptr<const Scene> before(std::move(beforeSnapshot)), after(std::move(result));
        const std::vector<PersistentId> selectionAfter(session_.Selection().All().begin(), session_.Selection().All().end());
        const auto restore = [this, level, restoreAsset](const std::shared_ptr<const Scene>& snapshot,
            const std::vector<PersistentId>& selection, bool undo) {
            if(session_.GetLevel() != level) {
                return false;
            }
            auto copy = snapshot->Clone();
            if(!copy || (restoreAsset && !restoreAsset(undo))) {
                return false;
            }
            level->ExchangeScene(std::move(copy));
            if (!std::ranges::equal(session_.Selection().All(), selection)) {
                session_.Selection().Replace(selection);
            }
            return true;
        };
        EditorHistory::Operation history{std::move(label),
            [restore, before, selected] { return restore(before, selected, true); },
            [restore, after, selectionAfter] { return restore(after, selectionAfter, false); }};
        // スナップショットと履歴の生成が済むまでアセットを確定しない。
        if (restoreAsset) {
            if (!restoreAsset(false)) {
                level->ExchangeScene(std::move(original));
                restoreSelection();
                return false;
            }
            assetCommitted = true;
        }
        properties_.History().Record(std::move(history));
        return true;
    } catch(...) {
        if (assetCommitted) {
            restoreAsset(true);
        }
        level->ExchangeScene(std::move(original));
        restoreSelection();
        throw;
    }
}
bool SceneEditService::DetachScripts() {
    return DetachScriptsFrom(session_.Selection().All());
}
bool SceneEditService::DetachScriptsFrom(std::span<const PersistentId> selectedTargets) {
    const std::vector<PersistentId> targets(selectedTargets.begin(), selectedTargets.end());
    if(targets.empty()) return false;
    return Execute("script.detach", [&targets](Level& level) {
        bool changed = false;
        for(auto id : targets) {
            auto entity = level.FindEntity(id);
            if(!entity.IsAlive()) return false;
            if(entity.HasComponent<ScriptComponent>()) {
                if(!entity.RemoveComponent<ScriptComponent>()) return false;
                changed = true;
            }
        }
        return changed;
    });
}
bool SceneEditService::DetachScript(const TypeDescriptor& type, PersistentId instance) {
    return DetachScriptFrom(type, session_.Selection().All(), instance);
}
bool SceneEditService::DetachScriptFrom(const TypeDescriptor& type, std::span<const PersistentId> selectedTargets,
    PersistentId instance) {
    if(!type.id.starts_with("ManagedScript:") || !type.remove || !type.contains) return false;
    const std::vector<PersistentId> targets(selectedTargets.begin(), selectedTargets.end());
    if(targets.empty()) return false;
    if(instance.IsValid()) {
        if(!type.instances || !type.removeInstance || !session_.GetLevel()) return false;
        const auto primaryEntity = session_.GetLevel()->FindEntity(targets.back());
        if (!primaryEntity.IsAlive()) {
            return false;
        }
        const auto primary=type.instances(primaryEntity);
        const auto found=std::ranges::find(primary,instance); if(found==primary.end()) return false;
        const auto occurrence=static_cast<size_t>(found-primary.begin());
        return Execute("script.detach",[&type,&targets,occurrence](Level& level) {
            bool changed=false;
            for(auto id:targets) {
                auto entity=level.FindEntity(id); if(!entity.IsAlive()) return false;
                const auto slots=type.instances(entity); if(occurrence>=slots.size()) continue;
                if(!type.removeInstance(entity,slots[occurrence])) return false;
                changed=true;
            }
            return changed;
        });
    }
    return Execute("script.detach", [&type, &targets](Level& level) {
        bool changed = false;
        for(auto id : targets) {
            auto entity = level.FindEntity(id); if(!entity.IsAlive()) return false;
            if(!type.contains(entity)) continue;
            if(!type.remove(entity)) return false; changed = true;
        }
        return changed;
    });
}
Result<void> SceneEditService::CreatePrefab(const std::filesystem::path& assets,
    const std::filesystem::path& folder, PersistentId root, const std::filesystem::path& name) {
    auto* level = session_.GetLevel();
    if(session_.IsPlaying() || (root.IsValid() && !level)) {
        return std::unexpected(Error(ErrorCategory::Scene, 50, "Prefab creation requires edit mode."));
    }
    properties_.Commit();
    Level empty("Prefab");
    if(!root.IsValid()) {
        if(auto loaded = empty.LoadEmpty(); !loaded) {
            return loaded;
        }
    }
    Entity entity = root.IsValid() ? level->FindEntity(root) : empty.CreateEntity("Prefab");
    if(!entity.IsAlive()) {
        return std::unexpected(Error(ErrorCategory::Scene, 50, "Prefab root was not found."));
    }
    for(size_t index = 1; index < 10000; ++index) {
        const auto file = folder / (name.empty() ? std::filesystem::path("Prefab" + std::to_string(index) + ".nxprefab") : name.filename());
        const auto relative = file.lexically_relative(assets).generic_u8string();
        auto checked = ResolveFileWithinRoot(assets, std::string(relative.begin(), relative.end()));
        if(!checked) {
            return std::unexpected(checked.error());
        }
        std::error_code error;
        if(std::filesystem::exists(*checked, error)) {
            if (!name.empty()) {
                return std::unexpected(Error(ErrorCategory::Scene, 50, "Prefab already exists."));
            }
            continue;
        }
        if(auto saved = PrefabSerializer::Save(*checked, root.IsValid() ? *level : empty, entity); !saved) {
            return saved;
        }
        auto reference = EnsureAssetIdentity(assets, *checked);
        if(!reference) {
            return std::unexpected(reference.error());
        }
        if(root.IsValid() && !session_.IsEditingPrefab() && !Execute("prefab.create", [&](Level& editing) {
            // 保存時のlocal IDは元Entityの永続ID。元データを維持したまま対応情報を付与する。
            auto target = editing.FindEntity(root);
            std::vector<Entity> members{target};
            std::unordered_map<uint32_t, std::vector<Entity>> children;
            editing.GetScene()->ForEach<HierarchyComponent>([&](Entity child, const HierarchyComponent& hierarchy) {
                if(editing.GetScene()->IsAlive(hierarchy.parent)) {
                    children[hierarchy.parent.index].push_back(child);
                }
            });
            for(size_t index = 0; index < members.size(); ++index) {
                auto member = members[index];
                const auto local = member.GetComponent<PersistentIdComponent>()->value;
                auto* link = member.GetComponent<PrefabInstanceComponent>();
                 if(link) {
                    *link = {*reference, root, local};
                } else if(!member.AddComponent<PrefabInstanceComponent>(PrefabInstanceComponent{*reference, root, local})) {
                    return false;
                }
                if(const auto found = children.find(member.GetId().index); found != children.end()) {
                    members.insert(members.end(), found->second.begin(), found->second.end());
                }
            }
            return PrefabSerializer::RecordBaseline(editing, target).has_value();
        })) {
            return std::unexpected(Error(ErrorCategory::Scene, 50, "Prefab was saved, but the source could not be linked."));
        }
        return {};
    }
    return std::unexpected(Error(ErrorCategory::FileSystem, 50, "Cannot allocate a Prefab filename."));
}

Result<void> SceneEditService::CreatePrefabVariant(const std::filesystem::path& assets,
    const std::filesystem::path& base, const std::filesystem::path& name) {
    auto* level = session_.GetLevel();
    if (!level || session_.IsPlaying() || base.extension() != ".nxprefab") {
        return std::unexpected(Error(ErrorCategory::Scene, 50, "Select a Prefab asset in edit mode."));
    }
    for (size_t index = 1; index < 10000; ++index) {
        auto suffix = std::wstring(L" Variant");
        if (index > 1) {
            suffix += L" " + std::to_wstring(index);
        }
        const auto file = base.parent_path() / (name.empty() ? std::filesystem::path(base.stem().wstring() + suffix + L".nxprefab") : name.filename());
        const auto relative = file.lexically_relative(assets).generic_u8string();
        auto checked = ResolveFileWithinRoot(assets, std::string(relative.begin(), relative.end()));
        if (!checked) {
            return std::unexpected(checked.error());
        }
        std::error_code error;
        if (std::filesystem::exists(*checked, error)) {
            if (!name.empty()) {
                return std::unexpected(Error(ErrorCategory::Scene, 50, "Prefab already exists."));
            }
            continue;
        }
        if (auto saved = PrefabSerializer::SaveVariant(*checked, *level, assets, base); !saved) {
            return saved;
        }
        if (auto identity = EnsureAssetIdentity(assets, *checked); !identity) {
            return std::unexpected(identity.error());
        }
        return {};
    }
    return std::unexpected(Error(ErrorCategory::FileSystem, 50, "Cannot allocate a Prefab Variant filename."));
}

Result<void> SceneEditService::UpdatePrefab(const std::filesystem::path& assets, PersistentId entity,
    PrefabSerializer::Update operation) {
    const auto label = operation == PrefabSerializer::Update::Apply ? "prefab.apply" :
        operation == PrefabSerializer::Update::Revert ? "prefab.revert" : "prefab.refresh";
    const bool apply = operation == PrefabSerializer::Update::Apply;
    std::shared_ptr<PrefabAssetEdit> assetEdit;
    std::function<bool(bool)> restoreAsset;
    if (apply) {
        auto* level = session_.GetLevel();
        const auto selected = level ? level->FindEntity(entity) : Entity{};
        const auto* link = selected.GetComponent<PrefabInstanceComponent>();
        if (!link) {
            return std::unexpected(Error(ErrorCategory::Scene, 50, "Select a Prefab instance."));
        }
        const auto path = ResolveAssetIdentity(assets, link->assetId);
        if (!path) {
            return std::unexpected(path.error());
        }
        auto before = ReadPrefabBytes(*path);
        if (!before) {
            return std::unexpected(Error(ErrorCategory::FileSystem, 50, "Could not read the Prefab asset."));
        }
        assetEdit = std::make_shared<PrefabAssetEdit>(PrefabAssetEdit{*path, *before, *before});
        restoreAsset = [assetEdit](bool undo) {
            return assetEdit->Restore(undo);
        };
    }
    Result<void> result;
    bool changed = true;
    const auto edited = Execute(label, [&](Level& level) {
        const auto update = PrefabSerializer::UpdateEditingCandidate(assets, level, level.FindEntity(entity),
            operation, [&](const std::filesystem::path& path, std::string bytes) -> Result<void> {
                if (!assetEdit || path != assetEdit->file) {
                    return std::unexpected(Error(ErrorCategory::FileSystem, 50, "Prefab asset path changed during Apply."));
                }
                assetEdit->after = std::move(bytes);
                return {};
            });
        if (!update) {
            result = std::unexpected(update.error());
            return false;
        }
        changed = *update;
        return changed;
    }, std::move(restoreAsset));
    if (!edited && changed && result) {
        return std::unexpected(Error(ErrorCategory::Scene, 50, "Could not complete the Prefab operation."));
    }
    return result;
}

bool SceneEditService::DuplicatePrefab(PersistentId root) {
    return Execute("prefab.duplicate", [this, root](Level& level) {
        auto entity = level.DuplicatePrefab(level.FindEntity(root));
        if(!entity) {
            NEXUS_LOG_WARNING("Prefab", entity.error().GetMessageText());
            return false;
        }
        session_.Selection().Select(entity->GetComponent<PersistentIdComponent>()->value);
        return true;
    });
}

bool SceneEditService::UnpackPrefab(PersistentId selected) {
    return Execute("prefab.unpack", [selected](Level& level) {
        auto entity = level.FindEntity(selected);
        const auto* link = entity.GetComponent<PrefabInstanceComponent>();
        if(!link) {
            return false;
        }
        // Componentを列挙中には外さず、同一インスタンスのEntityだけを後で更新する。
        const auto instance = link->instance;
        const auto asset = link->assetId;
        std::vector<Entity> members;
        level.GetScene()->ForEach<PrefabInstanceComponent>([&](Entity member, const PrefabInstanceComponent& data) {
            if(data.instance == instance && data.assetId == asset) {
                members.push_back(member);
            }
        });
        for(auto member : members) {
            if(!member.RemoveComponent<PrefabInstanceComponent>()) {
                return false;
            }
        }
        return true;
    });
}

bool SceneEditService::PlacePrefabs(std::span<const std::string> references, PersistentId parent, bool viewport, std::optional<Vector3> position) {
    if(references.empty() || references.size() > 256) {
        return false;
    }
    return Execute("prefab.place", [this, references, parent, viewport, position](Level& level) {
        auto target = level.FindEntity(parent);
        if(parent.IsValid() && !target.IsAlive()) {
            return false;
        }
        if (session_.IsEditingPrefab()) {
            // Prefab文書には一つのルートだけを残し、空白へのdropもその配下へ配置する。
            if (!target.IsAlive()) {
                level.GetScene()->ForEachEntity([&](Entity entity) {
                    const auto* hierarchy = entity.GetComponent<HierarchyComponent>();
                    if (!hierarchy || !hierarchy->parent.IsValid()) {
                        target = entity;
                    }
                });
            }
            if (!target.IsAlive() || !session_.GetLevelDocument()->GetFilePath()) {
                return false;
            }
            const auto assets = level.InputAssetRoot().empty() ? level.ResourceRoot() / "Assets" : level.InputAssetRoot();
            const auto document = *session_.GetLevelDocument()->GetFilePath();
            auto identity = EnsureAssetIdentity(assets, document);
            if (!identity || std::ranges::find(references, *identity) != references.end()) {
                return false;
            }
        }
        std::vector<PersistentId> selected;
        for(const auto& reference : references) {
            PrefabPlacement placement;
            placement.parent = target;
            if(viewport) {
                // モデルと同じ配置間隔で並べ、回転・scaleはPrefabから受け継ぐ。
                const auto index = selected.size();
                placement.translation = position.value_or(Vector3{}) + Vector3{static_cast<float>(index % 8) * 2, 0,
                    static_cast<float>(index / 8) * 2};
            }
            auto placed = level.Instantiate(PrefabReference{reference}, placement);
            if(!placed) {
                NEXUS_LOG_WARNING("Prefab", placed.error().GetMessageText());
                return false;
            }
            selected.push_back(placed->GetComponent<PersistentIdComponent>()->value);
        }
        session_.Selection().Replace(selected);
        return true;
    });
}

bool SceneEditService::CreateModels(std::span<const std::pair<std::string, std::string>> models, std::optional<Vector3> position) {
    if (models.empty() || models.size() > 256) {
        return false;
    }
    return Execute("cb.dropModels", [this, models, position](Level &level) {
        std::vector<PersistentId> created;
        size_t index = 0;
        for (const auto &[name, reference] : models) {
            auto entity = level.CreateEntity(name);
            if (!entity.IsAlive()) {
                return false;
            }
            auto *component = entity.AddComponent<PrimitiveRenderComponent>();
            if (!component) {
                return false;
            }
            component->meshAsset = reference;
            // 重なった複数modelを後で選択できるよう、配置を一定間隔で並べる。
            entity.GetComponent<TransformComponent>()->translation = position.value_or(Vector3{}) + Vector3{static_cast<float>(index % 8) * 2, 0,
                                                                      static_cast<float>(index / 8) * 2};
            created.push_back(entity.GetComponent<PersistentIdComponent>()->value);
            ++index;
        }
        session_.Selection().Replace(created);
        return true;
    });
}
Result<size_t> SceneEditService::AssignHierarchyMaterial(std::span<const PersistentId> roots,
    const std::filesystem::path& assets, const std::filesystem::path& engineContent, const std::string& reference) {
    const auto invalid = [](const char* message) {
        return std::unexpected(Error(ErrorCategory::Scene, 1, message));
    };
    auto* level = session_.GetLevel();
    if (!level || !level->GetScene() || session_.IsPlaying() || session_.HasAnimationPreview() || roots.empty()) {
        return invalid("Drop a single material onto a scene object or folder in edit mode.");
    }
    const auto material = LoadMaterialAsset(assets, engineContent, reference);
    if (!material) return std::unexpected(material.error());
    std::vector<Entity> pending;
    for (const auto id : roots) {
        const auto entity = level->FindEntity(id);
        if (!entity.IsAlive()) return invalid("The target object is no longer in the scene.");
        pending.push_back(entity);
    }

    using EntityKey = std::pair<uint32_t, uint32_t>;
    const auto key = [](EntityId id) { return EntityKey{id.index, id.generation}; };
    std::map<EntityKey, std::vector<Entity>> children;
    level->GetScene()->ForEach<HierarchyComponent>([&](Entity entity, const auto& hierarchy) {
        if (hierarchy.parent.IsValid()) children[key(hierarchy.parent)].push_back(entity);
    });
    ModelAssetLibrary models(std::make_shared<ModelAssetData>(), assets, {}, engineContent);
    struct ModelBindings {
        const ModelAssetData* model;
        SubmeshMaterials parts;
        std::string encoded;
    };
    std::map<std::string, ModelBindings> modelBindings;
    std::set<EntityKey> visited;
    std::vector<PropertyHandle> handles;
    std::vector<PropertyValue> values;
    size_t changed = 0;
    size_t eligible = 0;
    while (!pending.empty()) {
        const auto entity = pending.back();
        pending.pop_back();
        const auto id = key(entity.GetId());
        if (!visited.insert(id).second) continue;
        if (auto it = children.find(id); it != children.end()) {
            pending.insert(pending.end(), it->second.begin(), it->second.end());
        }
        const auto* renderer = entity.GetComponent<PrimitiveRenderComponent>();
        const auto* owner = entity.GetComponent<PersistentIdComponent>();
        if (!owner || !renderer || (renderer->shape == PrimitiveShape::Asset && renderer->meshAsset.empty())) continue;

        // Slot zero uses the main field. Every instance of one model uses the same
        // remaining bindings; nodeIndex still controls what that entity draws. Distinct
        // per-node binding lists would upload a separate full-model GPU variant per node.
        const SubmeshMaterials* bindings = nullptr;
        const std::string* encoded = nullptr;
        std::string slotName;
        if (renderer->shape == PrimitiveShape::Asset) {
            auto found = modelBindings.find(renderer->meshAsset);
            if (found == modelBindings.end()) {
                const auto model = models.Model(renderer->meshAsset);
                if (!model) return std::unexpected(model.error());
                const auto& data = **model;
                ModelBindings modelPlan{&data, {}, {}};
                for (uint32_t mesh = 0; mesh < data.meshes.size(); ++mesh) {
                    const auto& submeshes = data.meshes[mesh].submeshes;
                    for (uint32_t part = 0; part < submeshes.size(); ++part) {
                        if (submeshes[part].indexCount && submeshes[part].materialSlot != 0)
                            modelPlan.parts.emplace_back(SubmeshKey{mesh, part}, reference);
                    }
                }
                modelPlan.encoded = SerializeSubmeshMaterials(modelPlan.parts);
                found = modelBindings.emplace(renderer->meshAsset, std::move(modelPlan)).first;
            }
            const auto& data = *found->second.model;
            const auto index = renderer->nodeIndex;
            if (index != PrimitiveRenderComponent::kAllNodes && index >= data.nodes.size()) {
                return invalid("A descendant points to a missing model node; no materials were changed.");
            }
            bindings = &found->second.parts;
            encoded = &found->second.encoded;
            if (index != PrimitiveRenderComponent::kAllNodes) {
                uint32_t slot = UINT32_MAX;
                bool multiSlot = false;
                for (const auto mesh : data.nodes[index].meshIndices) {
                    if (mesh >= data.meshes.size()) continue;
                    for (const auto& part : data.meshes[mesh].submeshes) {
                        if (!part.indexCount) continue;
                        if (slot == UINT32_MAX) slot = part.materialSlot;
                        else if (slot != part.materialSlot) multiSlot = true;
                    }
                }
                if (!multiSlot && slot < data.materials.size()) {
                    const auto& name = data.materials[slot].name;
                    if (slot == 0 || (!name.empty() && std::ranges::count(data.materials, name, &ModelMaterialAssetData::name) == 1)) {
                        if (slot != 0) slotName = name;
                        bindings = nullptr;
                        encoded = nullptr;
                    }
                }
            }
        }
        ++eligible;
        if (renderer->materialAsset == reference && renderer->materialSlotName == slotName &&
            (bindings ? renderer->submeshMaterials == *bindings : renderer->submeshMaterials.empty())) continue;
        ++changed;
        handles.push_back({owner->value, "PrimitiveRender", "materialAsset"});
        handles.push_back({owner->value, "PrimitiveRender", "materialSlotName"});
        handles.push_back({owner->value, "PrimitiveRender", "submeshMaterials"});
        values.emplace_back(reference);
        values.emplace_back(std::move(slotName));
        values.emplace_back(encoded ? *encoded : "[]");
    }
    if (eligible == 0) return invalid("No renderable objects under this target.");
    if (changed != 0) {
        properties_.Commit();
        if (!properties_.PreviewValues(handles, values)) {
            properties_.Cancel();
            return invalid("Material assignment was rejected; no materials were changed.");
        }
        properties_.Commit();
    }
    return changed;
}

Result<void> SceneEditService::PlaceModelNodes(std::string name, std::string reference, const ModelAssetData& model,
    Vector3 position) {
    const auto invalid = [](const char* message) {
        return std::unexpected(Error(ErrorCategory::Scene, 1, message));
    };
    if (reference.empty() || model.nodes.empty() || model.nodes.size() > 4096 || model.meshes.empty()) {
        return invalid("Expected a mesh asset with 1 to 4096 model nodes.");
    }
    if (!model.skins.empty() || !model.animations.empty()) {
        return invalid("Animated or skinned models must be placed as a single Model.");
    }
    ModelInstance bindPose;
    if (const auto initialized = bindPose.Initialize(model); !initialized) {
        return std::unexpected(initialized.error());
    }
    const auto& matrices = bindPose.GetNodeWorldTransforms();
    const auto center = [&](size_t index) {
        const auto& matrix = matrices[index];
        return Vector3{matrix.At(3, 0), matrix.At(3, 1), matrix.At(3, 2)};
    };
    const auto finite = [](Vector3 value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    if (!finite(position)) {
        return invalid("The requested model placement is not finite.");
    }
    for (size_t index = 0; index < model.nodes.size(); ++index) {
        const auto parent = model.nodes[index].parentIndex;
        if ((parent != ModelNodeAssetData::kNoParent && parent >= index) || !finite(center(index))) {
            return invalid("The imported model node hierarchy is invalid.");
        }
        if (parent != ModelNodeAssetData::kNoParent && !finite(center(index) - center(parent))) {
            return invalid("The imported model node offset is not finite.");
        }
    }
    // Keep the source affine transforms in the shared mesh. Transferring only pivot
    // positions avoids decomposing the shear caused by rotated, non-uniformly scaled nodes.
    const bool placed = Execute("cb.placeEditableModelNodes", [&](Level& level) {
        auto group = level.CreateEntity(name);
        if (!group.IsAlive()) {
            return false;
        }
        group.GetComponent<TransformComponent>()->translation = position;
        std::vector<Entity> created;
        created.reserve(model.nodes.size());
        TransformSystem transforms;
        for (size_t index = 0; index < model.nodes.size(); ++index) {
            const auto& node = model.nodes[index];
            auto entity = level.CreateEntity(node.name.empty() ? "Node " + std::to_string(index + 1) : node.name);
            if (!entity.IsAlive()) {
                return false;
            }
            const bool isRoot = node.parentIndex == ModelNodeAssetData::kNoParent;
            if (!transforms.SetParent(*level.GetScene(), entity, isRoot ? group : created[node.parentIndex])) {
                return false;
            }
            const auto pivot = center(index);
            entity.GetComponent<TransformComponent>()->translation = isRoot ? pivot : pivot - center(node.parentIndex);
            if (!node.meshIndices.empty()) {
                auto* render = entity.AddComponent<PrimitiveRenderComponent>();
                if (!render) {
                    return false;
                }
                render->meshAsset = reference;
                render->nodeIndex = static_cast<uint32_t>(index);
                render->nodePivotOffset = {-pivot.x, -pivot.y, -pivot.z};
                render->useModelNodePivot = true;
                render->staticLighting = false;
            }
            created.push_back(entity);
        }
        session_.Selection().Select(group.GetComponent<PersistentIdComponent>()->value);
        return true;
    });
    if (!placed) {
        return invalid("Unable to place the model node hierarchy in the editing scene.");
    }
    return {};
}

std::span<const SceneEditService::Placeable> SceneEditService::Placeables() {
    static constexpr Placeable entries[]{
        {"Entity", "basic", "scene.entity"},
        {"Model", "basic", "scene.model"},
        {"Camera", "basic", "scene.camera"},
        {"DirectionalLight", "lights", "scene.light"},
        {"SkyLight", "lights", "details.SkyLight"},
        {"Sky", "environment", "scene.sky"},
        {"HeightFog", "environment", "details.ExponentialHeightFog"},
        {"Cube", "shapes", "scene.model", PrimitiveShape::Cube},
        {"Sphere", "shapes", "place.sphere", PrimitiveShape::Sphere},
        {"Plane", "shapes", "place.plane", PrimitiveShape::Plane},
        {"Cylinder", "shapes", "place.cylinder", PrimitiveShape::Cylinder},
        {"Cone", "shapes", "place.cone", PrimitiveShape::Cone},
        {"Floor", "blockout", "place.plane", PrimitiveShape::Cube, {4.f, .2f, 4.f}, true},
        {"Wall", "blockout", "place.plane", PrimitiveShape::Cube, {4.f, 3.f, .2f}, true},
        {"Stairs", "blockout", "place.stairs", PrimitiveShape::Stairs, {2.f, 1.4f, 2.4f}, true},
        {"Ramp", "blockout", "place.ramp", PrimitiveShape::Ramp, {2.f, 1.f, 3.f}, true},
        {"DoorFrame", "blockout", "place.door", PrimitiveShape::DoorFrame, {1.2f, 2.3f, .25f}, true},
        {"WindowFrame", "blockout", "place.window", PrimitiveShape::WindowFrame, {1.5f, 1.2f, .2f}, true},
        {"BlockoutCylinder", "blockout", "place.cylinder", PrimitiveShape::Cylinder, {1.f, 2.f, 1.f}, true},
        {"Tube", "blockout", "place.tube", PrimitiveShape::Tube, {1.5f, 2.f, 1.5f}, true},
        {"Ceiling", "blockout", "place.plane", PrimitiveShape::Cube, {4.f, .2f, 4.f}, true},
        {"Platform", "blockout", "place.plane", PrimitiveShape::Cube, {2.f, .5f, 2.f}, true},
        {"Pillar", "blockout", "scene.model", PrimitiveShape::Cube, {.5f, 3.f, .5f}, true}
    };
    return entries;
}

std::span<const std::string_view> SceneEditService::RecentlyPlaced() const {
    return recentlyPlaced_;
}

bool SceneEditService::PlaceActor(std::string_view id, Vector3 position, Quaternion rotation) {
    const auto entries = Placeables();
    const auto entry = std::ranges::find(entries, id, &Placeable::id);
    if (entry == entries.end()) {
        return false;
    }
    const auto placePrimitive = [&] {
        return Execute("edit.create", [&](Level& level) {
            auto entity = level.CreateEntity(std::string(entry->id));
            if (!entity.IsAlive()) {
                return false;
            }
            auto* renderer = entity.AddComponent<PrimitiveRenderComponent>();
            if (!renderer) {
                return false;
            }
            auto* transform = entity.GetComponent<TransformComponent>();
            renderer->shape = entry->shape;
            if (entry->staticCollider) {
                auto* collider = entity.AddComponent<ColliderComponent>();
                if (!collider) {
                    return false;
                }
                // 箱形はBox Colliderを維持し、開口や段差のある形は表示メッシュで衝突を解決する。
                if (entry->shape != PrimitiveShape::Cube) {
                    constexpr int triangleMeshShape = 3;
                    collider->shape = triangleMeshShape;
                    collider->meshAsset = ModelAssetLibrary::PrimitiveReference(entry->shape);
                }
                // 配置プリセットは共有アセットを指し、上書き値は各Entityに分離する。
                renderer->materialAsset = "engine://asset://8f01036e-c0d8-4c7a-8e5d-b4450093ed0b";
            }
            transform->translation = position;
            transform->rotation = rotation;
            transform->scale = entry->dimensions;
            session_.Select(entity.GetComponent<PersistentIdComponent>()->value);
            return true;
        });
    };
    if (!(entry->shape == PrimitiveShape::Asset ? Create(entry->id, {}, position) : placePrimitive())) {
        return false;
    }
    // 表示順は確定した配置だけを履歴に反映する。IDは静的な登録情報を参照する。
    std::erase(recentlyPlaced_, entry->id);
    recentlyPlaced_.insert(recentlyPlaced_.begin(), entry->id);
    return true;
}

bool SceneEditService::Create(std::string_view kind, std::string_view name, std::optional<Vector3> position) {
    if(kind != "Entity" && kind != "Camera" && kind != "DirectionalLight" && kind != "Model" && kind != "Sky" && kind != "SkyLight" && kind != "HeightFog") return false;
    if(name.size() > 1024 || name.find('\0') != name.npos) return false;
    return Execute("edit.create", [this, kind, name, position](Level& level) {
        auto entity = level.CreateEntity(std::string(name.empty() ? kind : name));
        if(!entity.IsAlive()) return false;
        if(kind == "Camera") {
            auto* camera = entity.AddComponent<CameraComponent>();
            if(!camera) return false;
            // 複数primaryで描画抽出が失敗しないよう、追加Cameraは非primaryにする。
            camera->primary = true;
            level.GetScene()->ForEach<CameraComponent>([&](Entity other, const auto& existing) {
                if(other.GetId() != entity.GetId() && existing.primary && existing.enabled) camera->primary = false;
            });
            entity.GetComponent<TransformComponent>()->translation = {0, 2, -10};
        }
        if(kind == "Model" && !entity.AddComponent<PrimitiveRenderComponent>()) return false;
        if(kind == "Sky") {
            auto* sky = entity.AddComponent<SkyRendererComponent>();
            if(!sky) return false;
            level.GetScene()->ForEach<SkyRendererComponent>([&](Entity other, const auto& existing) {
                if(other.GetId() != entity.GetId() && existing.enabled) sky->enabled = false;
            });
        }
        if(kind == "Sky") {
            bool hasAtmosphere = false, hasSkyLight = false, hasHeightFog = false;
            level.GetScene()->ForEach<SkyAtmosphereComponent>([&](Entity, const auto&) { hasAtmosphere = true; });
            level.GetScene()->ForEach<SkyLightComponent>([&](Entity, const auto&) { hasSkyLight = true; });
            level.GetScene()->ForEach<ExponentialHeightFogComponent>([&](Entity, const auto&) { hasHeightFog = true; });
            if(!hasAtmosphere && !entity.AddComponent<SkyAtmosphereComponent>()) return false;
            if(!hasSkyLight && !entity.AddComponent<SkyLightComponent>()) return false;
            if(!hasHeightFog && !entity.AddComponent<ExponentialHeightFogComponent>()) return false;
        }
        if(kind == "DirectionalLight") {
            auto* light = entity.AddComponent<DirectionalLightComponent>();
            if(!light) return false;
            level.GetScene()->ForEach<DirectionalLightComponent>([&](Entity other, const auto& existing) {
                if(other.GetId() != entity.GetId() && existing.enabled) light->enabled = false;
            });
        }
        if (kind == "SkyLight") {
            bool exists = false;
            level.GetScene()->ForEach<SkyLightComponent>([&](Entity, const auto&) { exists = true; });
            if (exists || !entity.AddComponent<SkyLightComponent>()) {
                NEXUS_LOG_WARNING("Placement", "Only one Sky Light is supported per scene.");
                return false;
            }
        }
        if (kind == "HeightFog") {
            auto* fog = entity.AddComponent<ExponentialHeightFogComponent>();
            if (!fog) {
                return false;
            }
            level.GetScene()->ForEach<ExponentialHeightFogComponent>([&](Entity other, const auto& existing) {
                if (other.GetId() != entity.GetId() && existing.enabled) {
                    fog->enabled = false;
                }
            });
        }
        if (position) {
            entity.GetComponent<TransformComponent>()->translation = *position;
        }
        session_.Select(entity.GetComponent<PersistentIdComponent>()->value);
        return true;
    });
}
bool SceneEditService::DeleteSelection() {
    const std::vector<PersistentId> ids(session_.Selection().All().begin(), session_.Selection().All().end());
    if (ids.empty()) {
        return false;
    }
    return Execute("edit.delete", [this, ids](Level& level) {
        using EntityKey = std::pair<uint32_t, uint32_t>;
        const auto key = [](EntityId id) { return EntityKey{id.index, id.generation}; };
        std::vector<std::pair<Entity, bool>> pending;
        for (const auto id : ids) {
            const auto entity = level.FindEntity(id);
            if (!entity.IsAlive()) {
                return false;
            }
            pending.emplace_back(entity, false);
        }

        // Build the full subtree before mutating the Scene. Include generations so
        // a stale parent handle cannot pull an unrelated, reused slot into the edit.
        std::map<EntityKey, std::vector<Entity>> children;
        level.GetScene()->ForEach<HierarchyComponent>([&](Entity entity, const auto& hierarchy) {
            if (hierarchy.parent.IsValid()) {
                children[key(hierarchy.parent)].push_back(entity);
            }
        });
        std::set<EntityKey> visited;
        std::vector<Entity> removalOrder;
        while (!pending.empty()) {
            const auto [entity, childrenQueued] = pending.back();
            pending.pop_back();
            if (childrenQueued) {
                removalOrder.push_back(entity);
                continue;
            }
            const auto id = key(entity.GetId());
            if (!visited.insert(id).second) {
                continue;
            }

            // Iterative postorder handles deep trees and overlapping selections
            // without recursion or attempts to delete the same entity twice.
            pending.emplace_back(entity, true);
            if (const auto found = children.find(id); found != children.end()) {
                for (const auto child : found->second) {
                    pending.emplace_back(child, false);
                }
            }
        }
        for (const auto entity : removalOrder) {
            if (!level.DestroyEntity(entity)) {
                return false;
            }
        }
        session_.Selection().Clear();
        return true;
    });
}
bool SceneEditService::Reparent(PersistentId child, PersistentId parent) {
    return Execute("edit.reparent", [child, parent](Level& level) {
        auto entity = level.FindEntity(child);
        if(!entity.IsAlive()) return false;
        if(parent.IsValid()) return static_cast<bool>(TransformSystem{}.SetParent(*level.GetScene(), entity, level.FindEntity(parent)));
        return TransformSystem{}.ClearParent(*level.GetScene(), entity);
    });
}
}
