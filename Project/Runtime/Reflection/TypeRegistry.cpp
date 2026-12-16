#include "TypeRegistry.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyRendererComponent.h"
#include "Runtime/Scene/Components/FogComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"
#include "Runtime/Scene/Components/SkyAtmosphereComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ExponentialHeightFogComponent.h"
#include "Graphics/Color/ColorSpace.h"
#include <cmath>

namespace NexusEngine {
namespace {
template<class Component, class Value, class Getter, class Setter>
PropertyDescriptor Property(std::string id, std::string key, PropertyKind kind, Getter getter, Setter setter) {
    return {std::move(id), std::move(key), kind,
        [getter](Entity entity) -> std::optional<PropertyValue> {
            if(auto* component = entity.GetComponent<Component>()) return PropertyValue(getter(*component));
            return std::nullopt;
        },
        [setter](Entity entity, const PropertyValue& value) {
            auto* component = entity.GetComponent<Component>();
            const auto* typed = std::get_if<Value>(&value);
            return component && typed && setter(*component, *typed);
        }, {}};
}
template<class C> TypeDescriptor Type(const char* id, const char* label) {
    return {id, label, [](Entity entity) { return entity.HasComponent<C>(); }, {}};
}
bool Finite(const std::array<float, 3>& value) { return std::ranges::all_of(value, [](float f) { return std::isfinite(f); }); }
// 元のInstance値を検証前に変更せず、Detailsと専門ページで同じsetterを共有する。
template<class Value>
PropertyDescriptor MaterialProperty(const char* id, const char* label, PropertyKind kind, Value MaterialOverride::*member) {
    return Property<PrimitiveRenderComponent, Value>(id, label, kind,
        [member](const auto& c) { return c.material.*member; },
        [member](auto& c, const Value& value) {
            auto next = c.material; next.*member = value;
            if(!next.IsValid()) return false;
            c.material = next; return true;
        });
}
}
template<class C>
void RegisterEnvironmentType(TypeRegistry& registry, const char* id, const char* label) {
    auto type = Type<C>(id, label);
    type.addUnavailableReason = [](Entity entity) -> std::string {
        bool exists = false;
        entity.GetScene()->ForEach<C>([&](Entity, const auto&) {
            exists = true;
        });
        return exists ? "componentBrowser.worldUnique" : "";
    };
    type.add = [](Entity entity) {
        bool exists = false;
        entity.GetScene()->ForEach<C>([&](Entity, const auto&) { exists = true; });
        return !exists && entity.AddComponent<C>() != nullptr;
    };
    type.properties.push_back(Property<C, bool>("enabled", "property.enabled", PropertyKind::Bool,
        [](const auto& c) { return c.enabled; }, [](auto& c, bool v) { c.enabled = v; return true; }));
    const auto scalar = [&]<class Owner>(const char* key, float Owner::*member) {
        type.properties.push_back(Property<C, float>(key, std::string("atmosphere.") + key, PropertyKind::Float,
            [member](const auto& c) { return c.*member; }, [member](auto& c, float v) {
                auto next = c; next.*member = v;
                if(!next.IsValid()) return false;
                c = next; return true;
            }));
    };
    const auto flag = [&]<class Owner>(const char* key, bool Owner::*member) {
        type.properties.push_back(Property<C, bool>(key, std::string("atmosphere.") + key, PropertyKind::Bool,
            [member](const auto& c) { return c.*member; }, [member](auto& c, bool v) { c.*member = v; return true; }));
    };
    if constexpr(std::is_same_v<C, SkyAtmosphereComponent>) {
        scalar("timeOfDay", &C::timeOfDay); scalar("sunAzimuth", &C::sunAzimuth);
        scalar("sunIntensity", &C::sunIntensity); scalar("skyIntensity", &C::skyIntensity);
        scalar("rayleighScale", &C::rayleighScale); scalar("mieScale", &C::mieScale);
        scalar("mieAnisotropy", &C::mieAnisotropy); scalar("nightIntensity", &C::nightIntensity);
        flag("driveSun", &C::driveSun);
    } else if constexpr(std::is_same_v<C, SkyLightComponent>) {
        scalar("intensity", &C::intensity); flag("useAtmosphere", &C::useAtmosphere);
    } else {
        scalar("density", &C::density); scalar("heightFalloff", &C::heightFalloff);
        scalar("heightOffset", &C::heightOffset); scalar("startDistance", &C::startDistance);
        scalar("maxOpacity", &C::maxOpacity); scalar("cutoffDistance", &C::cutoffDistance);
        scalar("atmosphereContribution", &C::atmosphereContribution);
        type.properties.push_back(Property<C, std::array<float, 3>>("color", "fog.color", PropertyKind::Vector3,
            [](const auto& c) { return c.color; }, [](auto& c, const auto& v) {
                auto next = c; next.color = v; if(!next.IsValid()) return false; c = next; return true;
            }));
    }
    registry.Register(std::move(type));
}
void RegisterSceneTypes(TypeRegistry& registry) {
    // 物理値の保存形式(int)を維持したまま、Detailsで形状名・layer・maskを選べるようにする。
    auto collider = Type<ColliderComponent>("Collider", "component.collider");
    collider.editor.keywords = {"Box", "Sphere", "Capsule", "Mesh", "Convex", "ColliderComponent"};
    collider.add = [](Entity entity) {
        auto* shape = entity.AddComponent<ColliderComponent>();
        if(!shape) {
            return false;
        }
        // 旧データの形状を明示的なColliderに移し、追加操作で接触範囲やレイヤーを変えない。
        if(const auto* body = entity.GetComponent<RigidBodyComponent>()) {
            shape->shape = body->shape;
            shape->halfExtent = body->halfExtent;
            shape->radius = body->radius;
            shape->halfHeight = body->halfHeight;
            shape->friction = body->friction;
            shape->restitution = body->restitution;
            shape->sensor = body->sensor;
            shape->collisionLayer = body->collisionLayer;
            shape->collisionMask = body->collisionMask;
        }
        return true;
    };
    auto colliderShape = Property<ColliderComponent, int>("shape", "Shape", PropertyKind::ColliderShape,
        [](const auto& component) {
            return component.shape;
        }, [](auto& component, int value) {
            auto next = component;
            next.shape = value;
            if(!next.IsValid()) {
                return false;
            }
            component = next;
            return true;
        });
    const auto setColliderShape = colliderShape.set;
    colliderShape.set = [setColliderShape](Entity entity, const PropertyValue& value) {
        const auto* shape = std::get_if<int>(&value);
        const auto* body = entity.GetComponent<RigidBodyComponent>();
        if(shape && *shape == 3 && body && body->motion == 1) {
            return false;
        }
        return setColliderShape(entity, value);
    };
    colliderShape.enumValues = {{0,"physics.shape.box"},{1,"physics.shape.sphere"},{2,"physics.shape.capsule"},{3,"physics.shape.mesh"},{4,"physics.shape.convex"}};
    collider.properties.push_back(std::move(colliderShape));
    collider.properties.push_back(Property<ColliderComponent, std::string>("meshAsset", "Collision Mesh", PropertyKind::MeshAsset,
        [](const auto& component) {
            return component.meshAsset;
        }, [](auto& component, const auto& path) {
            auto next = component;
            next.meshAsset = path;
            if(!next.IsValid()) {
                return false;
            }
            component = next;
            return true;
        }));
    collider.properties.push_back(Property<ColliderComponent, int>("collisionLayer", "Collision Layer", PropertyKind::CollisionLayer,
        [](const auto& component) {
            return component.collisionLayer;
        }, [](auto& component, int value) {
            if(value < 0 || value > 31) {
                return false;
            }
            component.collisionLayer = value;
            return true;
        }));
    collider.properties.push_back(Property<ColliderComponent, int>("collisionMask", "Collides With", PropertyKind::LayerMask,
        [](const auto& component) {
            return component.collisionMask;
        }, [](auto& component, int value) {
            component.collisionMask = value;
            return true;
        }));
    registry.Register(std::move(collider));
    // Collider未追加の既存RigidBodyにも同じlayer/mask UIを用意する。
    auto rigid = Type<RigidBodyComponent>("RigidBody", "component.rigidBody");
    rigid.add = [](Entity entity) {
        auto* body = entity.AddComponent<RigidBodyComponent>();
        const auto* shape = entity.GetComponent<ColliderComponent>();
        // Triangle Meshへ追加する際に、既定Dynamicで直ちに無効な組合せを作らない。
        if(body && shape && shape->shape == 3) {
            body->motion = 0;
        }
        return body != nullptr;
    };
    rigid.properties.push_back(Property<RigidBodyComponent, int>("collisionLayer", "Collision Layer", PropertyKind::CollisionLayer,
        [](const auto& body) {
            return body.collisionLayer;
        }, [](auto& body, int layer) {
            if(layer < 0 || layer > 31) {
                return false;
            }
            body.collisionLayer = layer;
            return true;
        }));
    rigid.properties.push_back(Property<RigidBodyComponent, int>("collisionMask", "Collides With", PropertyKind::LayerMask,
        [](const auto& body) {
            return body.collisionMask;
        }, [](auto& body, int mask) {
            body.collisionMask = mask;
            return true;
        }));
    auto motion = Property<RigidBodyComponent, int>("motion", "Motion", PropertyKind::ColliderShape,
        [](const auto& body) {
            return body.motion;
        }, [](auto& body, int value) {
            if(value < 0 || value > 2) {
                return false;
            }
            body.motion = value;
            return true;
        });
    motion.enumValues = {{0, "physics.motion.static"}, {1, "physics.motion.dynamic"}, {2, "physics.motion.kinematic"}};
    const auto setMotion = motion.set;
    motion.set = [setMotion](Entity entity, const PropertyValue& value) {
        const auto* mode = std::get_if<int>(&value);
        const auto* shape = entity.GetComponent<ColliderComponent>();
        if(mode && *mode == 1 && shape && shape->shape == 3) {
            return false;
        }
        return setMotion(entity, value);
    };
    rigid.properties.push_back(std::move(motion));
    // 固定軸の保存値はビットマスク。Detailsからは有効な組合せだけを選べる。
    for(const auto& [id, member] : {std::pair{"positionConstraints", &RigidBodyComponent::positionConstraints},
        std::pair{"rotationConstraints", &RigidBodyComponent::rotationConstraints}}) {
        auto constraint = Property<RigidBodyComponent, int>(id, id, PropertyKind::ColliderShape,
            [member](const auto& body) {
                return body.*member;
            }, [member](auto& body, int value) {
                auto next = body;
                next.*member = value;
                if(!next.IsValid()) {
                    return false;
                }
                body.*member = value;
                return true;
            });
        constraint.enumValues = {{0, "physics.constraints.none"}, {1, "X"}, {2, "Y"}, {3, "X + Y"},
            {4, "Z"}, {5, "X + Z"}, {6, "Y + Z"}, {7, "X + Y + Z"}};
        rigid.properties.push_back(std::move(constraint));
    }
    registry.Register(std::move(rigid));
    RegisterEnvironmentType<SkyAtmosphereComponent>(registry, "SkyAtmosphere", "component.skyAtmosphere");
    RegisterEnvironmentType<SkyLightComponent>(registry, "SkyLight", "component.skyLight");
    RegisterEnvironmentType<ExponentialHeightFogComponent>(registry, "ExponentialHeightFog", "component.heightFog");

    auto name = Type<NameComponent>("Name", "component.name");
    name.properties.push_back(Property<NameComponent, std::string>("name", "property.name", PropertyKind::String,
        [](const auto& c) { return c.name; }, [](auto& c, const std::string& v) {
            if(v.empty() || v.size() > 1024 || v.find('\0') != v.npos) return false;
            c.name = v; return true;
        }));
    registry.Register(std::move(name));
    auto transform = Type<TransformComponent>("Transform", "component.transform");
    transform.properties.push_back(Property<TransformComponent, std::array<float, 3>>("translation", "property.translation", PropertyKind::Vector3,
        [](const auto& c) { return std::array<float, 3>{c.translation.x, c.translation.y, c.translation.z}; },
        [](auto& c, const auto& v) { if(!Finite(v)) return false; c.translation = {v[0], v[1], v[2]}; return true; }));
    transform.properties.push_back(Property<TransformComponent, std::array<float, 3>>("scale", "property.scale", PropertyKind::Vector3,
        [](const auto& c) { return std::array<float, 3>{c.scale.x, c.scale.y, c.scale.z}; },
        [](auto& c, const auto& v) {
            if(!Finite(v) || std::ranges::any_of(v, [](float f) { return std::abs(f) < 1e-5f; })) return false;
            c.scale = {v[0], v[1], v[2]}; return true;
        }));
    transform.properties.push_back(Property<TransformComponent, std::array<float, 4>>("rotation", "property.rotation", PropertyKind::Rotation,
        [](const auto& c) { return std::array<float, 4>{c.rotation.x, c.rotation.y, c.rotation.z, c.rotation.w}; },
        [](auto& c, const auto& v) {
            float squared = 0;
            for(float f : v) { if(!std::isfinite(f)) return false; squared += f * f; }
            if(!std::isfinite(squared) || squared < 1e-12f) return false;
            const float factor = std::abs(squared - 1) < 1e-6f ? 1.0f : 1.0f / std::sqrt(squared);
            c.rotation = {v[0] * factor, v[1] * factor, v[2] * factor, v[3] * factor}; return true;
        }));
    for(auto& property : transform.properties) {
        property.animatable = true;
    }
    registry.Register(std::move(transform));
    auto primitive = Type<PrimitiveRenderComponent>("PrimitiveRender", "component.primitive");
    primitive.add = [](Entity entity) { return entity.AddComponent<PrimitiveRenderComponent>() != nullptr; };
    auto shape = Property<PrimitiveRenderComponent, EnumValue>("shape", "property.primitiveShape", PropertyKind::Enum,
        [](const auto& c) { return EnumValue{static_cast<int>(c.shape)}; },
        [](auto& c, EnumValue v) {
            auto next = static_cast<PrimitiveShape>(v.value);
            if(!IsValidPrimitiveShape(next)) return false;
            if (c.shape != next) {
                c.dynamicMaterial.reset();
                c.dynamicSlots.clear();
                c.shape = next;
            }
            return true;
        });
    shape.enumValues = {{0,"primitive.asset"},{1,"primitive.cube"},{2,"primitive.sphere"},
        {3,"primitive.plane"},{4,"primitive.cylinder"},{5,"primitive.cone"},
        {6,"primitive.stairs"},{7,"primitive.ramp"},{8,"primitive.tube"},
        {9,"primitive.doorFrame"},{10,"primitive.windowFrame"}};
    primitive.properties.push_back(std::move(shape));
    const auto validPath = [](const std::string& v) {
        return v.size() <= 4096 && v.find('\0') == v.npos && v.find('\n') == v.npos && v.find('\r') == v.npos;
    };
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::string>("meshAsset", "property.mesh", PropertyKind::MeshAsset,
        [](const auto& c) { return c.meshAsset; }, [validPath](auto& c, const auto& v) {
            if (!validPath(v)) {
                return false;
            }
            if (c.meshAsset != v) {
                c.dynamicMaterial.reset();
                c.dynamicSlots.clear();
                c.meshAsset = v;
            }
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, int>("nodeIndex", "property.meshNode", PropertyKind::MeshNode,
        [](const auto& c) { return c.nodeIndex == PrimitiveRenderComponent::kAllNodes ? -1 : static_cast<int>(c.nodeIndex); },
        [](auto& c, int v) { if(v < -1) return false; c.nodeIndex = v == -1 ? PrimitiveRenderComponent::kAllNodes : static_cast<uint32_t>(v); return true; }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::string>("baseColorTexture", "property.baseColorTexture", PropertyKind::TextureAsset,
        [](const auto& c) { return c.baseColorTexture; }, [validPath](auto& c, const auto& v) { if(!validPath(v)) return false; c.baseColorTexture = v; return true; }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::string>("materialAsset", "asset.material", PropertyKind::MaterialAsset,
        [](const auto& component) {
            return component.materialAsset;
        }, [validPath](auto& component, const auto& value) {
            if (!validPath(value) || value.starts_with("editor://")) {
                return false;
            }
            if (component.materialAsset != value) {
                component.dynamicMaterial.reset();
                component.dynamicSlots.clear();
                component.materialAsset = value;
            }
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::string>("materialSlotName",
        "material.assetSlotName", PropertyKind::String,
        [](const auto& component) {
            return component.materialSlotName;
        }, [validPath](auto& component, const auto& value) {
            if (!validPath(value)) {
                return false;
            }
            if (component.materialSlotName != value) {
                component.dynamicMaterial.reset();
                component.dynamicSlots.clear();
                component.materialSlotName = value;
            }
            return true;
        }));
    // Texture置換と同じEntity単位で編集し、材質Overrideの有効状態には依存しない。
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::array<float, 2>>("uvScale", "material.uvScale", PropertyKind::Vector2,
        [](const auto& c) { return c.uvScale; }, [](auto& c, const auto& value) {
            for(float channel : value) {
                if(!std::isfinite(channel)) {
                    return false;
                }
            }
            c.uvScale = value;
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::array<float, 2>>("uvOffset", "material.uvOffset", PropertyKind::Vector2,
        [](const auto& c) { return c.uvOffset; }, [](auto& c, const auto& value) {
            for(float channel : value) {
                if(!std::isfinite(channel)) {
                    return false;
                }
            }
            c.uvOffset = value;
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, float>("worldTileSize", "material.worldTileSize", PropertyKind::Float,
        [](const auto& component) {
            return component.worldTileSize;
        }, [](auto& component, float value) {
            if (!std::isfinite(value) || value < 0) {
                return false;
            }
            component.worldTileSize = value;
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, float>("projectionSharpness", "material.projectionSharpness", PropertyKind::Float,
        [](const auto& component) {
            return component.projectionSharpness;
        }, [](auto& component, float value) {
            if (!std::isfinite(value) || value < 1 || value > 32) {
                return false;
            }
            component.projectionSharpness = value;
            return true;
        }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, bool>("enabled", "property.visible", PropertyKind::Bool,
        [](const auto& c) { return c.enabled; }, [](auto& c, bool v) { c.enabled = v; return true; }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, bool>("staticLighting", "property.staticLighting", PropertyKind::Bool,
        [](const auto& c) { return c.staticLighting; }, [](auto& c, bool v) { c.staticLighting = v; return true; }));
    primitive.properties.push_back(Property<PrimitiveRenderComponent, std::array<float, 4>>("tint", "property.tint", PropertyKind::Color,
        [](const auto& c) { return c.tint; }, [](auto& c, const auto& v) {
            if(!std::ranges::all_of(v, [](float f) { return std::isfinite(f); })) return false;
            c.tint = v; return true;
        }));
    auto materialSlots = Property<PrimitiveRenderComponent, std::string>("materialSlotOverrides", "material.assetSlotName",
        PropertyKind::String, [](const auto& component) { return SerializeMaterialSlots(component.materialSlotOverrides); },
        [](auto& component, const auto& serialized) {
            auto slots = ParseMaterialSlots(serialized);
            if (!slots) {
                return false;
            }
            component.materialSlotOverrides = std::move(*slots);
            return true;
        });
    materialSlots.hiddenInInspector = true;
    primitive.properties.push_back(std::move(materialSlots));
    auto submeshAssets = Property<PrimitiveRenderComponent, std::string>("submeshMaterials", "material.assetSlotName",
        PropertyKind::String, [](const auto& component) { return SerializeSubmeshMaterials(component.submeshMaterials); },
        [](auto& component, const auto& serialized) {
            auto slots = ParseSubmeshMaterials(serialized);
            if (!slots) {
                return false;
            }
            component.submeshMaterials = std::move(*slots);
            return true;
        });
    submeshAssets.hiddenInInspector = true;
    primitive.properties.push_back(std::move(submeshAssets));
    primitive.properties.push_back(MaterialProperty("materialEnabled", "material.override", PropertyKind::Bool, &MaterialOverride::enabled));
    primitive.properties.push_back(MaterialProperty("materialSlot", "material.slot", PropertyKind::Int, &MaterialOverride::slot));
    primitive.properties.push_back(MaterialProperty("materialBaseColor", "material.baseColor", PropertyKind::Color, &MaterialOverride::baseColor));
    primitive.properties.push_back(MaterialProperty("materialMetallic", "material.metallic", PropertyKind::Float, &MaterialOverride::metallic));
    primitive.properties.push_back(MaterialProperty("materialRoughness", "material.roughness", PropertyKind::Float, &MaterialOverride::roughness));
    primitive.properties.push_back(MaterialProperty("materialNormalScale", "material.normalScale", PropertyKind::Float, &MaterialOverride::normalScale));
    primitive.properties.push_back(MaterialProperty("materialEmissive", "material.emissive", PropertyKind::Vector3, &MaterialOverride::emissive));
    primitive.properties.push_back(MaterialProperty("materialOcclusion", "material.occlusion", PropertyKind::Float, &MaterialOverride::occlusionStrength));
    for(auto& property : primitive.properties) {
        property.animatable = property.id == "tint" || property.id == "materialBaseColor" || property.id == "materialMetallic" ||
            property.id == "materialRoughness" || property.id == "materialNormalScale" || property.id == "materialEmissive" || property.id == "materialOcclusion";
    }
    registry.Register(std::move(primitive));
    auto camera = Type<CameraComponent>("Camera", "component.camera");
    camera.add = [](Entity entity) {
        auto* value = entity.AddComponent<CameraComponent>();
        if(!value) return false;
        value->primary = false;
        return true;
    };
    camera.properties.push_back(Property<CameraComponent, float>("fov", "property.fov", PropertyKind::Float,
        [](const auto& c) { return c.verticalFieldOfViewRadians; }, [](auto& c, float v) {
            if(!std::isfinite(v) || v <= 0 || v >= 3.14159265f) return false;
            c.verticalFieldOfViewRadians = v; return true;
        }));
    camera.properties.push_back(Property<CameraComponent, float>("near", "property.near", PropertyKind::Float,
        [](const auto& c) { return c.nearClip; }, [](auto& c, float v) {
            if(!std::isfinite(v) || v <= 0 || v >= c.farClip) return false;
            c.nearClip = v; return true;
        }));
    camera.properties.push_back(Property<CameraComponent, float>("far", "property.far", PropertyKind::Float,
        [](const auto& c) { return c.farClip; }, [](auto& c, float v) {
            if(!std::isfinite(v) || v <= c.nearClip) return false;
            c.farClip = v; return true;
        }));
    auto frustumSize = Property<CameraComponent, EnumValue>("frustumSize", "property.frustumSize", PropertyKind::Enum,
        [](const auto& c) { return EnumValue{c.smallFrustum ? 1 : 0}; },
        [](auto& c, EnumValue v) {
            if(v.value!=0 && v.value!=1) return false;
            c.smallFrustum=v.value==1; return true;
        });
    frustumSize.enumValues={{0,"camera.frustumNormal"},{1,"camera.frustumSmall"}};
    camera.properties.push_back(std::move(frustumSize));
    for(bool primary : {false, true}) {
        PropertyDescriptor flag{primary ? "primary" : "enabled", primary ? "property.primary" : "property.enabled", PropertyKind::Bool,
            [primary](Entity entity) -> std::optional<PropertyValue> {
                if(auto* c = entity.GetComponent<CameraComponent>()) return primary ? c->primary : c->enabled;
                return std::nullopt;
            }, [primary](Entity entity, const PropertyValue& value) {
                auto* c = entity.GetComponent<CameraComponent>(); const auto* v = std::get_if<bool>(&value);
                if(!c || !v) return false;
                bool conflict = false;
                if(*v && (primary ? c->enabled : c->primary)) entity.GetScene()->ForEach<CameraComponent>([&](Entity other, const auto& cameraValue) {
                    if(other.GetId() != entity.GetId() && cameraValue.enabled && cameraValue.primary) conflict = true;
                });
                if(conflict) return false;
                if(primary) c->primary = *v; else c->enabled = *v; return true;
            }, {}};
        camera.properties.push_back(std::move(flag));
    }
    for(auto& property : camera.properties) {
        property.animatable = property.id == "fov";
    }
    registry.Register(std::move(camera));
    auto light = Type<DirectionalLightComponent>("DirectionalLight", "component.light");
    light.add = [](Entity entity) {
        auto* value = entity.AddComponent<DirectionalLightComponent>();
        if(!value) return false;
        entity.GetScene()->ForEach<DirectionalLightComponent>([&](Entity other, const auto& existing) {
            if(other.GetId() != entity.GetId() && existing.enabled) value->enabled = false;
        });
        return true;
    };
    light.properties.push_back(Property<DirectionalLightComponent, float>("intensity", "property.intensity", PropertyKind::Float,
        [](const auto& c) { return c.light.intensity; }, [](auto& c, float v) {
            if(!std::isfinite(v) || v < 0) return false; c.light.intensity = v; return true;
        }));
    light.properties.push_back(Property<DirectionalLightComponent, std::array<float, 3>>("color", "property.color", PropertyKind::Vector3,
        [](const auto& c) { return c.light.color; }, [](auto& c, const auto& v) {
            if(!Finite(v) || std::ranges::any_of(v, [](float f) { return f < 0; })) return false;
            c.light.color = v; return true;
        }));
    light.properties.push_back(Property<DirectionalLightComponent, std::array<float, 3>>("direction", "property.direction", PropertyKind::Vector3,
        [](const auto& c) { return c.light.direction; }, [](auto& c, const auto& v) {
            if(!Finite(v)) return false;
            const auto squared = v[0]*v[0] + v[1]*v[1] + v[2]*v[2];
            if(!std::isfinite(squared) || squared < 1e-12f) return false;
            c.light.direction = v; return true;
        }));
    light.properties.push_back({"enabled", "property.enabled", PropertyKind::Bool,
        [](Entity entity) -> std::optional<PropertyValue> {
            if(auto* c = entity.GetComponent<DirectionalLightComponent>()) return c->enabled;
            return std::nullopt;
        }, [](Entity entity, const PropertyValue& value) {
            auto* c = entity.GetComponent<DirectionalLightComponent>(); const auto* v = std::get_if<bool>(&value);
            if(!c || !v) return false;
            bool conflict = false;
            if(*v) entity.GetScene()->ForEach<DirectionalLightComponent>([&](Entity other, const auto& otherLight) {
                if(other.GetId() != entity.GetId() && otherLight.enabled) conflict = true;
            });
            if(conflict) return false; c->enabled = *v; return true;
        }, {}});
    registry.Register(std::move(light));
    auto sky = Type<SkyRendererComponent>("SkyRenderer", "component.sky");
    sky.add = [](Entity entity) {
        auto* value = entity.AddComponent<SkyRendererComponent>();
        if(!value) return false;
        entity.GetScene()->ForEach<SkyRendererComponent>([&](Entity other, const auto& existing) {
            if(other.GetId() != entity.GetId() && existing.enabled) value->enabled = false;
        });
        return true;
    };
    sky.properties.push_back(Property<SkyRendererComponent, float>("intensity", "property.intensity", PropertyKind::Float,
        [](const auto& c) { return c.intensity; }, [](auto& c, float v) {
            if(!std::isfinite(v) || v < 0) return false; c.intensity = v; return true;
        }));
    sky.properties.push_back({"enabled", "property.enabled", PropertyKind::Bool,
        [](Entity entity) -> std::optional<PropertyValue> {
            if(auto* c = entity.GetComponent<SkyRendererComponent>()) return c->enabled;
            return std::nullopt;
        }, [](Entity entity, const PropertyValue& value) {
            auto* c = entity.GetComponent<SkyRendererComponent>(); const auto* v = std::get_if<bool>(&value);
            if(!c || !v) return false;
            bool conflict = false;
            if(*v) entity.GetScene()->ForEach<SkyRendererComponent>([&](Entity other, const auto& existing) {
                if(other.GetId() != entity.GetId() && existing.enabled) conflict = true;
            });
            if(conflict) return false; c->enabled = *v; return true;
        }, {}});
    registry.Register(std::move(sky));
    auto fog = Type<FogComponent>("Fog", "component.fog");
    fog.add = [](Entity entity) {
        auto* value = entity.AddComponent<FogComponent>();
        if(!value) return false;
        entity.GetScene()->ForEach<FogComponent>([&](Entity other, const auto& existing) {
            if(other.GetId() != entity.GetId() && existing.enabled) value->enabled = false;
        });
        return true;
    };
    fog.properties.push_back({"enabled", "property.enabled", PropertyKind::Bool,
        [](Entity entity) -> std::optional<PropertyValue> {
            if(auto* c = entity.GetComponent<FogComponent>()) return c->enabled;
            return std::nullopt;
        }, [](Entity entity, const PropertyValue& value) {
            auto* c = entity.GetComponent<FogComponent>(); const auto* v = std::get_if<bool>(&value);
            if(!c || !v) return false;
            bool conflict = false;
            if(*v) entity.GetScene()->ForEach<FogComponent>([&](Entity other, const auto& existing) {
                if(other.GetId() != entity.GetId() && existing.enabled) conflict = true;
            });
            if(conflict || (*v && !c->IsValid())) return false;
            c->enabled = *v; return true;
        }, {}});
    for(bool start : {true, false}) {
        fog.properties.push_back(Property<FogComponent, float>(start ? "startDistance" : "endDistance",
            start ? "fog.startDistance" : "fog.endDistance", PropertyKind::Float,
            [start](const auto& c) { return start ? c.startDistance : c.endDistance; },
            [start](auto& c, float v) {
                auto next = c;
                if(start) next.startDistance = v; else next.endDistance = v;
                if(!next.IsValid()) return false;
                c = next; return true;
            }));
    }
    fog.properties.push_back(Property<FogComponent, std::array<float, 4>>("color", "fog.color", PropertyKind::Color,
        [](const auto& c) {
            auto rgb = ColorSpace::LinearToSrgb(c.color);
            return std::array<float, 4>{rgb[0], rgb[1], rgb[2], 1};
        }, [](auto& c, const auto& v) {
            if(!std::ranges::all_of(v, [](float f) { return std::isfinite(f) && f >= 0 && f <= 1; })) return false;
            auto next = c;
            next.color = ColorSpace::SrgbToLinear(std::array<float, 3>{v[0], v[1], v[2]});
            if(!next.IsValid()) return false;
            c = next; return true;
        }));
    registry.Register(std::move(fog));
}
}
