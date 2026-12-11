#include "GameComponentAccess.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Runtime/Level/Level.h"
#include "Runtime/Reflection/TypeRegistry.h"
#include "Runtime/Scene/Components/GameComponentData.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/TimelinePlayerComponent.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>
#include <array>
#include <string>
#include <string_view>
#include <type_traits>

namespace NexusEngine {
namespace {
/** \brief 境界の値をそのままPropertyへ渡さず、UTF-8と制御文字を検査する */
bool ValidText(std::string_view text, bool value = false) {
    for(unsigned char c : text) if(c < 32 && !(value && (c == '\n' || c == '\r' || c == '\t'))) return false;
    return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) > 0;
}
/** \brief 未使用fieldも検査し、別kindを同じbyte配置で解釈する曖昧な入力を拒否する */
bool ValidValue(const NexusComponentValueV1& value, std::string_view text, bool animationBlend = false) {
    if(value.reserved || value.stringLength != text.size()) return false;
    uint32_t numbers = 0;
    switch(value.kind) {
        case NEXUS_COMPONENT_BOOL: if(value.integer != 0 && value.integer != 1) return false; break;
        case NEXUS_COMPONENT_INT: case NEXUS_COMPONENT_ENUM: break;
        case NEXUS_COMPONENT_FLOAT: numbers = 1; break;
        case NEXUS_COMPONENT_VECTOR2: numbers = 2; break;
        case NEXUS_COMPONENT_VECTOR3: numbers = 3; break;
        case NEXUS_COMPONENT_VECTOR4: numbers = 4; break;
        case NEXUS_COMPONENT_STRING: if(!ValidText(text, true)) return false; break;
        default: return false;
    }
    if(value.kind != NEXUS_COMPONENT_STRING && !text.empty() &&
        !(animationBlend && value.kind == NEXUS_COMPONENT_FLOAT && ValidText(text))) return false;
    if(value.kind != NEXUS_COMPONENT_BOOL && value.kind != NEXUS_COMPONENT_INT && value.kind != NEXUS_COMPONENT_ENUM && value.integer) return false;
    for(uint32_t index = 0; index < 4; ++index)
        if(!std::isfinite(value.number[index]) || (index >= numbers && value.number[index] != 0)) return false;
    return true;
}
/** \brief 共通Propertyの意味を維持し、Enum / Color / Asset pathも既存setterで検証する */
uint32_t Kind(PropertyKind kind) {
    switch(kind) {
        case PropertyKind::Bool: return NEXUS_COMPONENT_BOOL;
        case PropertyKind::Int: case PropertyKind::MeshNode: case PropertyKind::ColliderShape: case PropertyKind::CollisionLayer: case PropertyKind::LayerMask: return NEXUS_COMPONENT_INT;
        case PropertyKind::Float: return NEXUS_COMPONENT_FLOAT;
        case PropertyKind::EntityReference:
    case PropertyKind::ComponentReference:
    case PropertyKind::InputActionReference:
    case PropertyKind::PrefabReference:
    case PropertyKind::MaterialAsset:
    case PropertyKind::InputMappingContextReference:
    case PropertyKind::String: case PropertyKind::MeshAsset: case PropertyKind::TextureAsset: return NEXUS_COMPONENT_STRING;
        case PropertyKind::Vector2: return NEXUS_COMPONENT_VECTOR2;
        case PropertyKind::Vector3: return NEXUS_COMPONENT_VECTOR3;
        case PropertyKind::Vector4: case PropertyKind::Rotation: case PropertyKind::Color: return NEXUS_COMPONENT_VECTOR4;
        case PropertyKind::Enum: return NEXUS_COMPONENT_ENUM;
    }
    return 0;
}
PropertyValue Decode(const NexusComponentValueV1& value, std::string_view text) {
    switch(value.kind) {
        case NEXUS_COMPONENT_BOOL: return value.integer != 0;
        case NEXUS_COMPONENT_INT: return static_cast<int>(value.integer);
        case NEXUS_COMPONENT_ENUM: return EnumValue{value.integer};
        case NEXUS_COMPONENT_FLOAT: return value.number[0];
        case NEXUS_COMPONENT_STRING: return std::string(text);
        case NEXUS_COMPONENT_VECTOR2: return std::array<float, 2>{value.number[0], value.number[1]};
        case NEXUS_COMPONENT_VECTOR3: return std::array<float, 3>{value.number[0], value.number[1], value.number[2]};
        default: return std::array<float, 4>{value.number[0], value.number[1], value.number[2], value.number[3]};
    }
}
/** \brief getterの値も境界表現へコピーし、内部PropertyValueやstringの所有権を公開しない */
bool Encode(const PropertyValue& value, uint32_t kind, NexusComponentValueV1& output, std::string& text) {
    output = {}; output.kind = kind;
    return std::visit([&](const auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr(std::is_same_v<T, bool>) { if(kind != NEXUS_COMPONENT_BOOL) return false; output.integer = item ? 1 : 0; }
        else if constexpr(std::is_same_v<T, int>) { if(kind != NEXUS_COMPONENT_INT) return false; output.integer = item; }
        else if constexpr(std::is_same_v<T, EnumValue>) { if(kind != NEXUS_COMPONENT_ENUM) return false; output.integer = item.value; }
        else if constexpr(std::is_same_v<T, float>) { if(kind != NEXUS_COMPONENT_FLOAT) return false; output.number[0] = item; }
        else if constexpr(std::is_same_v<T, std::string>) {
            if(kind != NEXUS_COMPONENT_STRING || item.size() > 3072) return false;
            text = item; output.stringLength = static_cast<uint32_t>(text.size());
        } else {
            constexpr auto count = std::tuple_size_v<T>;
            if(kind != NEXUS_COMPONENT_VECTOR2 + count - 2) return false;
            for(size_t index = 0; index < count; ++index) output.number[index] = item[index];
        }
        return ValidValue(output, text);
    }, value);
}
NexusGameStatus Copy(const void* data, uint32_t size, uint8_t* output, uint32_t capacity, uint32_t* length) {
    *length = size;
    if(capacity < size) return NEXUS_GAME_BUFFER_TOO_SMALL;
    if(size) std::memcpy(output, data, size);
    return NEXUS_GAME_OK;
}
}
NexusGameStatus InvokeGameTransformBatch(Level& level, uint64_t world, NexusEntityHandle target,
    NexusGameBytes request, uint8_t* response, uint32_t capacity, uint32_t* length) noexcept {
    if(!length) return NEXUS_GAME_INVALID_ARGUMENT;
    *length = 0;
    try {
        if(target.world || target.index || target.generation || !request.data || request.length < sizeof(NexusTransformBatchV1) ||
            request.length > 4096 || capacity > 4096 || (capacity && !response)) return NEXUS_GAME_INVALID_ARGUMENT;
        NexusTransformBatchV1 header{}; std::memcpy(&header, request.data, sizeof(header));
        if(header.count > 64 || (header.operation != 1 && header.operation != 2)) return NEXUS_GAME_INVALID_ARGUMENT;
        const size_t elementSize = header.operation == 1 ? sizeof(NexusEntityHandle) : sizeof(NexusTransformUpdateV1);
        if(sizeof(header) + header.count * elementSize != request.length) return NEXUS_GAME_INVALID_ARGUMENT;
        std::array<NexusLocalTransform, 64> values{};
        std::array<TransformComponent*, 64> components{};
        for(uint32_t index = 0; index < header.count; ++index) {
            NexusTransformUpdateV1 update{};
            // 呼出側のalignmentへ依存せず、各入力をNative所有の一時DTOへコピーする。
            std::memcpy(&update, request.data + sizeof(header) + index * elementSize, elementSize);
            if(update.entity.world != world) return NEXUS_GAME_INVALID_HANDLE;
            auto entity = level.GetScene()->GetEntity({update.entity.index, update.entity.generation});
            auto* component = entity.GetComponent<TransformComponent>();
            if(!component) return NEXUS_GAME_INVALID_HANDLE;
            components[index] = component;
            if(header.operation == 1) {
                values[index] = {{component->translation.x, component->translation.y, component->translation.z},
                    {component->rotation.x, component->rotation.y, component->rotation.z, component->rotation.w},
                    {component->scale.x, component->scale.y, component->scale.z}};
            } else {
                // 全要素のfinite / Quaternion検査が終わるまでWorldを変更しない。
                for(float item : update.transform.translation) if(!std::isfinite(item)) return NEXUS_GAME_INVALID_ARGUMENT;
                for(float item : update.transform.scale) if(!std::isfinite(item)) return NEXUS_GAME_INVALID_ARGUMENT;
                float squared = 0;
                for(float item : update.transform.rotation) { if(!std::isfinite(item)) return NEXUS_GAME_INVALID_ARGUMENT; squared += item * item; }
                if(!std::isfinite(squared) || squared < 1.0e-12f) return NEXUS_GAME_INVALID_ARGUMENT;
                const auto inverse = 1.0f / std::sqrt(squared);
                for(auto& item : update.transform.rotation) item *= inverse;
                values[index] = update.transform;
            }
        }
        if(header.operation == 1) return Copy(values.data(), static_cast<uint32_t>(header.count * sizeof(NexusLocalTransform)), response, capacity, length);
        // このscope内では構造変更や外部callbackを呼ばない。検証済みの既存Componentだけを更新する。
        for(uint32_t index = 0; index < header.count; ++index) {
            const auto& value = values[index]; auto& component = *components[index];
            component.translation = {value.translation[0], value.translation[1], value.translation[2]};
            component.rotation = {value.rotation[0], value.rotation[1], value.rotation[2], value.rotation[3]};
            component.scale = {value.scale[0], value.scale[1], value.scale[2]};
        }
        return NEXUS_GAME_OK;
    } catch(...) { *length = 0; return NEXUS_GAME_FAILED; }
}
/** 読み取り時も共有 Controller 定義で型を検査し、個体の上書き値を優先する。 */
template<class Component>
static NexusGameStatus ReadAnimation(Level& level, Component* component, std::string_view operation,
    uint8_t* response, uint32_t capacity, uint32_t* length) {
    if(!component) {
        return NEXUS_GAME_INVALID_HANDLE;
    }
    const auto separator = operation.find(':');
    if(separator != std::string_view::npos) {
        const auto type = operation.substr(0, separator);
        const std::string name(operation.substr(separator + 1));
        const auto definition = level.Animations().Controller(component->controllerAsset);
        if(!definition || !component->controller.SetParameters(component->controllerParameters)) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        const auto result = component->controller.GetParameter(**definition, name, type);
        if(!result) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        return Copy(&*result, sizeof(float), response, capacity, length);
    }
    const bool controlled = !component->directPlayback && component->runtimeDriven;
    if(operation == "CurrentState" || operation == "NextState") {
        if(!controlled) {
            return NEXUS_GAME_OK;
        }
        const auto& name = operation == "CurrentState" ? component->controller.State() : component->controller.NextState();
        if(name.empty()) {
            return NEXUS_GAME_OK;
        }
        return Copy(name.data(), static_cast<uint32_t>(name.size()), response, capacity, length);
    }
    if(operation == "IsFinished") {
        const uint32_t finished = !controlled && component->playback.IsCompleted() ? 1u : 0u;
        return Copy(&finished, sizeof(finished), response, capacity, length);
    }
    if(operation == "IsPaused") {
        const uint32_t paused = component->IsPaused() ? 1u : 0u;
        return Copy(&paused, sizeof(paused), response, capacity, length);
    }
    if(operation == "CurrentTime") {
        const float time = controlled ? static_cast<float>(component->controller.Elapsed()) :
            static_cast<float>(component->playback.Time());
        return Copy(&time, sizeof(time), response, capacity, length);
    }
    if(operation == "BlendWeight" || operation == "IsTransitioning") {
        float weight = controlled ? component->controller.BlendWeight() : 0.0f;
        bool transitioning = controlled && !component->controller.NextState().empty();
        if constexpr (std::is_same_v<Component, SkeletalAnimationComponent>) {
            if(!controlled) {
                weight = component->blendWeight;
                transitioning = component->transitioning;
            }
        }
        if(operation == "BlendWeight") {
            return Copy(&weight, sizeof(weight), response, capacity, length);
        }
        const uint32_t active = transitioning ? 1u : 0u;
        return Copy(&active, sizeof(active), response, capacity, length);
    }
    if(operation == "CurrentClip" || operation == "Duration" || operation == "NormalizedTime") {
        // Controllerの複数入力からは最も重みの大きい入力を読み取る。
        const std::string* asset = controlled ? nullptr : &component->clipAsset;
        float sampleTime = static_cast<float>(component->playback.Time());
        float weight = 0.0f;
        if(controlled) {
            for(const auto& sample : component->controller.Samples()) {
                if(sample.weight > weight) {
                    weight = sample.weight;
                    asset = &sample.asset;
                    sampleTime = sample.time;
                }
            }
        }
        if(operation == "CurrentClip") {
            if(!asset || asset->empty()) {
                return NEXUS_GAME_OK;
            }
            return Copy(asset->data(), static_cast<uint32_t>(asset->size()), response, capacity, length);
        }
        float duration = 0.0f;
        if(asset && !asset->empty()) {
            if(const auto clip = level.Animations().PlaybackClip(*asset)) {
                duration = (*clip)->duration;
            }
        }
        const float result = operation == "Duration" ? duration :
            duration > 0.0f ? std::clamp(sampleTime / duration, 0.0f, 1.0f) : 0.0f;
        return Copy(&result, sizeof(result), response, capacity, length);
    }
    return NEXUS_GAME_INVALID_ARGUMENT;
}
/** 一つの評価結果をEntity別にページングする。複数Scriptからの読み取りで消費しない。 */
static NexusGameStatus ReadAnimationNotifies(const AnimationRuntime& animation, Entity entity, uint32_t offset,
    uint8_t* response, uint32_t capacity, uint32_t* length) {
    struct Header {
        uint64_t revision;
        uint32_t next;
        uint32_t count;
    };
    static_assert(sizeof(Header) == 16);
    const auto& events = animation.Events();
    if(offset > events.size() || capacity < sizeof(Header)) {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    Header header{animation.EventRevision(), UINT32_MAX, 0};
    uint32_t cursor = sizeof(Header);
    for(auto index = offset; index < events.size(); ++index) {
        const auto& event = events[index];
        if(event.entity != entity) {
            continue;
        }
        if(sizeof(uint32_t) + event.name.size() > capacity - sizeof(Header)) {
            return NEXUS_GAME_BUFFER_TOO_SMALL;
        }
        const auto size = static_cast<uint32_t>(event.name.size());
        if(sizeof(size) + size > capacity - cursor) {
            header.next = index;
            break;
        }
        std::memcpy(response + cursor, &size, sizeof(size));
        cursor += sizeof(size);
        std::memcpy(response + cursor, event.name.data(), size);
        cursor += size;
        ++header.count;
    }
    std::memcpy(response, &header, sizeof(header));
    *length = cursor;
    return NEXUS_GAME_OK;
}
/** Timelineの照会はRuntimeで使う共有定義を参照する。 */
static NexusGameStatus ReadTimelinePlayer(Level& level, const TimelinePlayerComponent* component,
    std::string_view operation, uint8_t* response, uint32_t capacity, uint32_t* length) {
    if(!component) {
        return NEXUS_GAME_INVALID_HANDLE;
    }
    const auto timeline = level.Animations().Timeline(component->timelineAsset);
    if(operation == "Duration") {
        const float duration = timeline ? (*timeline)->duration : 0.0f;
        return Copy(&duration, sizeof(duration), response, capacity, length);
    }
    if(operation == "IsFinished") {
        const uint32_t finished = timeline && component->IsFinished((*timeline)->duration, (*timeline)->loop) ? 1u : 0u;
        return Copy(&finished, sizeof(finished), response, capacity, length);
    }
    return NEXUS_GAME_INVALID_ARGUMENT;
}
/** Timelineの再生要求を既存コンポーネントに適用する。 */
static NexusGameStatus ControlTimelinePlayer(TimelinePlayerComponent* component, std::string_view operation,
    const NexusComponentValueV1& value) {
    if(!component) {
        return NEXUS_GAME_INVALID_HANDLE;
    }
    if(operation == "SetTime" && value.kind == NEXUS_COMPONENT_FLOAT) {
        return component->Seek(value.number[0]) ? NEXUS_GAME_OK : NEXUS_GAME_INVALID_ARGUMENT;
    }
    if(value.kind != NEXUS_COMPONENT_BOOL || value.integer != 1) {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    if(operation == "Play" || operation == "Resume") {
        component->Play();
    } else if(operation == "Pause") {
        component->Pause();
    } else if(operation == "Stop") {
        component->Stop();
    } else if(operation == "Restart") {
        component->Restart();
    } else {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    return NEXUS_GAME_OK;
}
/** 世代検証済みの Entity から取得した個体へ、ランタイムと同じ再生操作を適用する。 */
template<class Component>
static NexusGameStatus ControlAnimation(Level& level, Component* component, std::string_view operation,
    const NexusComponentValueV1& value, std::string_view text) {
    if(!component) {
        return NEXUS_GAME_INVALID_HANDLE;
    }
    const auto separator = operation.find(':');
    if(separator != std::string_view::npos) {
        const auto type = operation.substr(0, separator);
        const std::string name(operation.substr(separator + 1));
        const auto definition = level.Animations().Controller(component->controllerAsset);
        if(!definition || !component->controller.SetParameters(component->controllerParameters)) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        float input = 0;
        if(type == "Float" && value.kind == NEXUS_COMPONENT_FLOAT) {
            input = value.number[0];
        } else if((type == "Bool" || type == "Trigger") && value.kind == NEXUS_COMPONENT_BOOL) {
            input = static_cast<float>(value.integer);
        } else if(type == "Int" && value.kind == NEXUS_COMPONENT_INT) {
            input = static_cast<float>(value.integer);
        } else {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        if(!component->controller.SetParameter(**definition, name, type, input)) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        component->controllerParameters = component->controller.Parameters();
        return NEXUS_GAME_OK;
    }
    if(operation == "PlayClip" && value.kind == NEXUS_COMPONENT_STRING && !text.empty()) {
        component->PlayClip(std::string(text));
        return NEXUS_GAME_OK;
    }
    if(operation == "PlayState" && value.kind == NEXUS_COMPONENT_STRING && !text.empty()) {
        const auto definition = level.Animations().Controller(component->controllerAsset);
        if(!definition || !component->PlayState(**definition, std::string(text))) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        return NEXUS_GAME_OK;
    }
    if constexpr (std::is_same_v<Component, SkeletalAnimationComponent>) {
        if(operation == "CrossFadeClip" && value.kind == NEXUS_COMPONENT_FLOAT &&
            !text.empty() && value.number[0] >= 0.0f && value.number[0] <= 1e12f) {
            const std::string asset(text);
            const auto clip = level.Animations().PlaybackClip(asset);
            if(!clip || EffectiveAnimationClipKind(**clip) != AnimationClipKind::Skeletal) {
                return NEXUS_GAME_INVALID_ARGUMENT;
            }
            component->CrossFadeClip(asset, value.number[0], component->playbackSpeed, component->loop);
            return NEXUS_GAME_OK;
        }
    }
    if(operation == "SetTime" && value.kind == NEXUS_COMPONENT_FLOAT && value.number[0] >= 0 && value.number[0] <= 1e12f) {
        component->Seek(value.number[0]);
        return NEXUS_GAME_OK;
    }
    if(operation == "SetNormalizedTime" && value.kind == NEXUS_COMPONENT_FLOAT) {
        const auto clip = level.Animations().PlaybackClip(component->clipAsset);
        if(!clip || !component->SeekNormalized(value.number[0], (*clip)->duration)) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        return NEXUS_GAME_OK;
    }
    if(value.kind != NEXUS_COMPONENT_BOOL || value.integer != 1) {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    if(operation == "Play" || operation == "Resume") {
        component->Resume();
    } else if(operation == "Pause") {
        component->Pause();
    } else if(operation == "Stop") {
        component->Stop();
    } else if(operation == "Restart") {
        component->Restart();
    } else if(operation == "UseController") {
        component->UseController();
    } else {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    return NEXUS_GAME_OK;
}
NexusGameStatus InvokeGameComponent(Level& level, const TypeRegistry& types, uint64_t world, NexusEntityHandle target,
    NexusGameBytes request, uint8_t* response, uint32_t capacity, uint32_t* length) noexcept {
    if(!length) return NEXUS_GAME_INVALID_ARGUMENT;
    *length = 0;
    try {
        // requestは非整列のManaged byte[]でもよい。直接reinterpretせず固定headerをコピーする。
        if(request.length < sizeof(NexusComponentRequestV1) || request.length > 4096 || !request.data || capacity > 4096 || (capacity && !response)) return NEXUS_GAME_INVALID_ARGUMENT;
        NexusComponentRequestV1 header{}; std::memcpy(&header, request.data, sizeof(header));
        if(header.reserved || !header.typeLength || header.typeLength > 512 || header.propertyLength > 512 || header.value.stringLength > 3072 ||
            static_cast<uint64_t>(sizeof(header)) + header.typeLength + header.propertyLength + header.value.stringLength != request.length)
            return NEXUS_GAME_INVALID_ARGUMENT;
        const auto* bytes = reinterpret_cast<const char*>(request.data + sizeof(header));
        const std::string_view typeId(bytes, header.typeLength), propertyId(bytes + header.typeLength, header.propertyLength);
        const std::string_view text(bytes + header.typeLength + header.propertyLength, header.value.stringLength);
        if(!ValidText(typeId) || !ValidText(propertyId)) return NEXUS_GAME_INVALID_ARGUMENT;
        // Scriptの存在照会は安全だが、instance / attachmentの編集は既存専用APIだけが管理する。
        if((typeId == "Script" && header.operation != NEXUS_COMPONENT_HAS && header.operation != NEXUS_COMPONENT_QUERY) ||
            typeId.starts_with("ManagedScript:")) return NEXUS_GAME_INVALID_ARGUMENT;
        const auto* type = types.Find(typeId);
        if(!type || !type->contains) return NEXUS_GAME_INVALID_HANDLE;
        const bool attached = header.operation == NEXUS_COMPONENT_READ_ATTACHED || header.operation == NEXUS_COMPONENT_WRITE_ATTACHED;
        const bool controlAnimation = header.operation == NEXUS_COMPONENT_ANIMATION_CONTROL;
        const bool readAnimation = header.operation == NEXUS_COMPONENT_ANIMATION_READ;
        const bool materialOperation = header.operation >= NEXUS_COMPONENT_MATERIAL_CREATE &&
            header.operation <= NEXUS_COMPONENT_GRAPH_RESET;
        const bool graphOperation = header.operation >= NEXUS_COMPONENT_GRAPH_READ && materialOperation;
        const bool graphSet = header.operation == NEXUS_COMPONENT_GRAPH_SET;
        const bool materialSet = header.operation == NEXUS_COMPONENT_MATERIAL_SET;
        const bool materialCreate = header.operation == NEXUS_COMPONENT_MATERIAL_CREATE;
        const bool materialRead = header.operation == NEXUS_COMPONENT_MATERIAL_READ;
        const bool materialReset = header.operation == NEXUS_COMPONENT_MATERIAL_RESET;
        const bool materialSetById = header.operation == NEXUS_COMPONENT_MATERIAL_SET_BY_ID;
        const bool write = graphSet || materialSet || materialSetById || materialRead || materialReset || controlAnimation ||
            header.operation == NEXUS_COMPONENT_WRITE || header.operation == NEXUS_COMPONENT_WRITE_ATTACHED;
        const bool property = graphOperation || materialSet || readAnimation || controlAnimation || attached || header.operation == NEXUS_COMPONENT_READ || header.operation == NEXUS_COMPONENT_WRITE;
        if(!materialCreate && property != !propertyId.empty()) return NEXUS_GAME_INVALID_ARGUMENT;
        auto checkedValue = header.value;
        if (materialSetById) checkedValue.integer = 0;
        if(!write) {
            const NexusComponentValueV1 empty{};
            if(std::memcmp(&header.value, &empty, sizeof(empty))) return NEXUS_GAME_INVALID_ARGUMENT;
        } else if(!ValidValue(checkedValue, text, controlAnimation &&
            typeId == "SkeletalAnimation" && propertyId == "CrossFadeClip")) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        if(header.operation == NEXUS_COMPONENT_QUERY) {
            if(target.world || target.index || target.generation || !header.limit || header.limit > 255 || header.offset == UINT32_MAX) return NEXUS_GAME_INVALID_ARGUMENT;
            std::vector<NexusEntityHandle> entities; entities.reserve(header.limit);
            // 既存Sceneの生存Entityを反復し、別Query用ECSや永続索引を持たない。
            const auto next = level.GetScene()->ForEachEntityFrom(header.offset, [&](Entity entity) {
                if(!type->contains(entity)) return true;
                const auto id = entity.GetId(); entities.push_back({world, id.index, id.generation});
                return entities.size() < header.limit;
            });
            NexusComponentQueryV1 page{static_cast<uint32_t>(entities.size()), next};
            *length = static_cast<uint32_t>(sizeof(page) + entities.size() * sizeof(NexusEntityHandle));
            if(capacity < *length) return NEXUS_GAME_BUFFER_TOO_SMALL;
            std::memcpy(response, &page, sizeof(page));
            if(!entities.empty()) std::memcpy(response + sizeof(page), entities.data(), entities.size() * sizeof(NexusEntityHandle));
            return NEXUS_GAME_OK;
        }
        const bool readNotifies = readAnimation && typeId == "SkeletalAnimation" && propertyId == "Notifies";
        if((!attached && !materialOperation && (header.limit || (header.offset && !readNotifies))) || target.world != world) {
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        auto entity = level.GetScene()->GetEntity({target.index, target.generation});
        if(!entity.IsAlive()) return NEXUS_GAME_INVALID_HANDLE;
        if (materialOperation) {
            auto* renderer = typeId == "PrimitiveRender" ? entity.GetComponent<PrimitiveRenderComponent>() : nullptr;
            if (!renderer) {
                return NEXUS_GAME_INVALID_HANDLE;
            }
            const uint64_t token = static_cast<uint64_t>(header.offset) | (static_cast<uint64_t>(header.limit) << 32);
            if (header.operation == NEXUS_COMPONENT_MATERIAL_CREATE) {
                if (token) {
                    return NEXUS_GAME_INVALID_ARGUMENT;
                }
                if (capacity < sizeof(token)) {
                    *length = sizeof(token);
                    return NEXUS_GAME_BUFFER_TOO_SMALL;
                }
                const auto created = renderer->CreateDynamicMaterial(propertyId);
                if (!created) {
                    return NEXUS_GAME_INVALID_ARGUMENT;
                }
                return Copy(&created, sizeof(created), response, capacity, length);
            }
            if (!token) {
                return NEXUS_GAME_INVALID_HANDLE;
            }
            if (header.operation == NEXUS_COMPONENT_MATERIAL_RELEASE) {
                renderer->ReleaseDynamicMaterial(token);
                return NEXUS_GAME_OK;
            }
            const auto* current = renderer->GetDynamicMaterial(token);
            if (!current) {
                return NEXUS_GAME_INVALID_HANDLE;
            }
            auto values = *current;
            const auto& value = header.value;
            if (graphOperation) {
                // Graph は共有材質が割り当てられた Slot でのみ評価される。
                const auto named = std::ranges::find(renderer->dynamicSlots, token, &PrimitiveRenderComponent::RuntimeMaterial::token);
                if (renderer->materialAsset.empty() || (named != renderer->dynamicSlots.end() &&
                    named->target != renderer->materialSlotName)) {
                    return NEXUS_GAME_INVALID_ARGUMENT;
                }
                const auto& project = level.MaterialContentRoot().empty() ? level.InputAssetRoot() : level.MaterialContentRoot();
                const auto material = LoadMaterialAsset(project, level.EngineMaterialContentRoot(), renderer->materialAsset);
                if (!material) {
                    return NEXUS_GAME_INVALID_HANDLE;
                }
                const auto definition = std::ranges::find_if(material->publicValues, [&](const auto& item) {
                    return item.referenceName == propertyId || item.id == propertyId;
                });
                if (definition == material->publicValues.end() || !definition->accessibleFromScript) {
                    return NEXUS_GAME_INVALID_ARGUMENT;
                }
                const auto& parameterId = definition->id;
                auto overridden = std::ranges::find_if(values.graphValues, [&](const auto& entry) { return entry.first == parameterId; });
                if (header.operation == NEXUS_COMPONENT_GRAPH_READ) {
                    auto effective = definition->value;
                    const auto apply = [&](const DynamicGraphValue& input) {
                        if (input.index() == effective.index()) {
                            std::visit([&](const auto& typed) { effective = typed; }, input);
                        }
                    };
                    const auto stored = std::ranges::find(renderer->materialSlotOverrides, renderer->materialSlotName,
                        &MaterialSlotValues::value_type::first);
                    if (stored != renderer->materialSlotOverrides.end()) {
                        for (const auto& [id, input] : stored->second.graphValues) {
                            if (id == parameterId) {
                                apply(input);
                            }
                        }
                    }
                    const auto animated = std::ranges::find(renderer->animatedMaterialSlots, renderer->materialSlotName,
                        &MaterialSlotValues::value_type::first);
                    if (animated != renderer->animatedMaterialSlots.end()) {
                        for (const auto& [id, input] : animated->second.graphValues) {
                            if (id == parameterId) {
                                apply(input);
                            }
                        }
                    }
                    if (overridden != values.graphValues.end()) {
                        apply(overridden->second);
                    }
                    NexusComponentValueV1 result{};
                    if (const auto* scalar = std::get_if<float>(&effective)) {
                        result.kind = NEXUS_COMPONENT_FLOAT;
                        result.number[0] = *scalar;
                    } else if (const auto* color = std::get_if<std::array<float, 4>>(&effective)) {
                        result.kind = NEXUS_COMPONENT_VECTOR4;
                        std::ranges::copy(*color, result.number);
                    } else if (const auto* pair = std::get_if<std::array<float, 2>>(&effective)) {
                        result.kind = NEXUS_COMPONENT_VECTOR2;
                        std::ranges::copy(*pair, result.number);
                    } else if (const auto* triple = std::get_if<std::array<float, 3>>(&effective)) {
                        result.kind = NEXUS_COMPONENT_VECTOR3;
                        std::ranges::copy(*triple, result.number);
                    } else if (const auto* reference = std::get_if<std::string>(&effective)) {
                        result.kind = NEXUS_COMPONENT_STRING;
                        result.stringLength = static_cast<uint32_t>(reference->size());
                        *length = sizeof(result) + result.stringLength;
                        if (capacity < *length) {
                            return NEXUS_GAME_BUFFER_TOO_SMALL;
                        }
                        std::memcpy(response, &result, sizeof(result));
                        std::memcpy(response + sizeof(result), reference->data(), reference->size());
                        return NEXUS_GAME_OK;
                    } else {
                        result.kind = NEXUS_COMPONENT_BOOL;
                        result.integer = std::get<bool>(effective);
                    }
                    return Copy(&result, sizeof(result), response, capacity, length);
                }
                if (graphSet) {
                    DynamicGraphValue updated{};
                    if (definition->value.index() == 0 && value.kind == NEXUS_COMPONENT_FLOAT) {
                        updated = value.number[0];
                    } else if (definition->value.index() == 1 && value.kind == NEXUS_COMPONENT_VECTOR4) {
                        updated = std::array{value.number[0], value.number[1], value.number[2], value.number[3]};
                    } else if (definition->value.index() == 2 && value.kind == NEXUS_COMPONENT_BOOL) {
                        updated = value.integer != 0;
                    } else if (definition->value.index() == 3 && value.kind == NEXUS_COMPONENT_VECTOR2) {
                        updated = std::array{value.number[0], value.number[1]};
                    } else if (definition->value.index() == 4 && value.kind == NEXUS_COMPONENT_VECTOR3) {
                        updated = std::array{value.number[0], value.number[1], value.number[2]};
                    } else if (definition->resourceKind != GraphResourceKind::None && value.kind == NEXUS_COMPONENT_STRING) {
                        if (!ValidText(text) ||
                            (definition->resourceKind == GraphResourceKind::Sampler && !IsGraphSamplerPreset(text))) {
                            return NEXUS_GAME_INVALID_ARGUMENT;
                        }
                        if (definition->resourceKind == GraphResourceKind::Texture && !text.empty() &&
                            !ResolveRuntimeAssetReference(project, level.EngineMaterialContentRoot(), std::string(text))) {
                            return NEXUS_GAME_INVALID_ARGUMENT;
                        }
                        updated = std::string(text);
                    } else {
                        return NEXUS_GAME_INVALID_ARGUMENT;
                    }
                    if (overridden == values.graphValues.end()) {
                        values.graphValues.emplace_back(parameterId, updated);
                    } else {
                        overridden->second = updated;
                    }
                } else if (overridden != values.graphValues.end()) {
                    values.graphValues.erase(overridden);
                }
                return renderer->SetDynamicMaterial(token, values) ? NEXUS_GAME_OK : NEXUS_GAME_INVALID_ARGUMENT;
            }
            int32_t parameterId = value.integer;
            if (materialSet) {
                constexpr std::string_view names[]{"", "baseColor", "emissive", "metallic", "roughness", "normalScale", "occlusionStrength"};
                const auto found = std::ranges::find(names, propertyId);
                if (found == std::end(names)) return NEXUS_GAME_INVALID_ARGUMENT;
                parameterId = static_cast<int32_t>(found - std::begin(names));
            }
            if ((materialRead || materialReset) && value.kind != NEXUS_COMPONENT_INT) return NEXUS_GAME_INVALID_ARGUMENT;
            const auto handle = [&](auto& field, uint32_t kind) {
                using Value = typename std::remove_reference_t<decltype(field)>::value_type;
                if (materialRead) {
                    NexusComponentValueV1 result{};
                    if (field) {
                        result.kind = kind;
                        if constexpr (std::is_same_v<Value, float>) result.number[0] = *field;
                        else std::ranges::copy(*field, result.number);
                    }
                    return Copy(&result, sizeof(result), response, capacity, length);
                }
                if (materialReset) field.reset();
                else if (value.kind == kind) {
                    if constexpr (std::is_same_v<Value, float>) {
                        field = value.number[0];
                    } else {
                        Value updated{};
                        std::copy_n(value.number, updated.size(), updated.begin());
                        field = updated;
                    }
                } else return static_cast<NexusGameStatus>(NEXUS_GAME_INVALID_ARGUMENT);
                return static_cast<NexusGameStatus>(renderer->SetDynamicMaterial(token, values) ? NEXUS_GAME_OK : NEXUS_GAME_INVALID_ARGUMENT);
            };
            switch (parameterId) {
            case NEXUS_MATERIAL_BASE_COLOR: return handle(values.baseColor, NEXUS_COMPONENT_VECTOR4);
            case NEXUS_MATERIAL_EMISSIVE: return handle(values.emissive, NEXUS_COMPONENT_VECTOR3);
            case NEXUS_MATERIAL_METALLIC: return handle(values.metallic, NEXUS_COMPONENT_FLOAT);
            case NEXUS_MATERIAL_ROUGHNESS: return handle(values.roughness, NEXUS_COMPONENT_FLOAT);
            case NEXUS_MATERIAL_NORMAL_SCALE: return handle(values.normalScale, NEXUS_COMPONENT_FLOAT);
            case NEXUS_MATERIAL_OCCLUSION_STRENGTH: return handle(values.occlusionStrength, NEXUS_COMPONENT_FLOAT);
            default: return NEXUS_GAME_INVALID_ARGUMENT;
            }
        }
        if(readNotifies) {
            return ReadAnimationNotifies(level.Animations(), entity, header.offset, response, capacity, length);
        }
        if(readAnimation && typeId == "SkeletalAnimation" && propertyId == "NotifyRevision") {
            const auto revision = level.Animations().EventRevision();
            return Copy(&revision, sizeof(revision), response, capacity, length);
        }
        if(readAnimation) {
            if(typeId == "TimelinePlayer") {
                return ReadTimelinePlayer(level, entity.GetComponent<TimelinePlayerComponent>(), propertyId, response, capacity, length);
            }
            if(typeId == "SkeletalAnimation") {
                return ReadAnimation(level, entity.GetComponent<SkeletalAnimationComponent>(), propertyId, response, capacity, length);
            }
            if(typeId == "KeyframeAnimation") {
                return ReadAnimation(level, entity.GetComponent<KeyframeAnimationComponent>(), propertyId, response, capacity, length);
            }
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        if(controlAnimation) {
            if(typeId == "TimelinePlayer") {
                return ControlTimelinePlayer(entity.GetComponent<TimelinePlayerComponent>(), propertyId, header.value);
            }
            if(typeId == "SkeletalAnimation") {
                return ControlAnimation(level, entity.GetComponent<SkeletalAnimationComponent>(), propertyId, header.value, text);
            }
            if(typeId == "KeyframeAnimation") {
                return ControlAnimation(level, entity.GetComponent<KeyframeAnimationComponent>(), propertyId, header.value, text);
            }
            return NEXUS_GAME_INVALID_ARGUMENT;
        }
        if(header.operation == NEXUS_COMPONENT_HAS) {
            const uint32_t present = type->contains(entity) ? 1u : 0u;
            return Copy(&present, sizeof(present), response, capacity, length);
        }
        if(header.operation == NEXUS_COMPONENT_ATTACHMENT || attached) {
            if(!type->valueBacked || !type->contains(entity)) return NEXUS_GAME_INVALID_HANDLE;
            auto* data = entity.GetComponent<GameComponentData>(); if(!data) return NEXUS_GAME_INVALID_HANDLE;
            if(attached) {
                const auto expected = static_cast<uint64_t>(header.offset) | (static_cast<uint64_t>(header.limit) << 32);
                if(!expected || data->FindAttachment(typeId) != expected) return NEXUS_GAME_INVALID_HANDLE;
            } else {
                *length = sizeof(uint64_t); if(capacity < *length) return NEXUS_GAME_BUFFER_TOO_SMALL;
                auto token = data->FindAttachment(typeId);
                if(!token) {
                    token = NextGameComponentAttachment(); if(!token || !data->SetAttachment(std::string(typeId), token)) return NEXUS_GAME_FAILED;
                }
                return Copy(&token, sizeof(token), response, capacity, length);
            }
        }
        if(header.operation == NEXUS_COMPONENT_ADD || header.operation == NEXUS_COMPONENT_REMOVE) {
            // 必須Componentと階層の削除はEntity・永続ID・Transformの整合性を壊すため公開しない。
            if(typeId == "Name" || typeId == "Transform" || typeId == "Hierarchy" || typeId == "PersistentId") return NEXUS_GAME_INVALID_ARGUMENT;
            if(header.operation == NEXUS_COMPONENT_ADD) {
                if(type->contains(entity)) return NEXUS_GAME_OK;
                return type->add && type->add(entity) ? NEXUS_GAME_OK : NEXUS_GAME_FAILED;
            }
            if(!type->contains(entity)) return NEXUS_GAME_INVALID_HANDLE;
            return type->remove && type->remove(entity) ? NEXUS_GAME_OK : NEXUS_GAME_FAILED;
        }
        if(!property) return NEXUS_GAME_INVALID_ARGUMENT;
        if(!type->contains(entity)) return NEXUS_GAME_INVALID_HANDLE;
        for(const auto& descriptor : type->properties) if(descriptor.id == propertyId) {
            const auto kind = Kind(descriptor.kind);
            if(write) {
                if(!kind || kind != header.value.kind || !descriptor.set) return NEXUS_GAME_INVALID_ARGUMENT;
                return descriptor.set(entity, Decode(header.value, text)) ? NEXUS_GAME_OK : NEXUS_GAME_INVALID_ARGUMENT;
            }
            const auto value = descriptor.get ? descriptor.get(entity) : std::nullopt;
            if(!value) return NEXUS_GAME_INVALID_HANDLE;
            NexusComponentValueV1 output{}; std::string content;
            if(!Encode(*value, kind, output, content)) return NEXUS_GAME_FAILED;
            *length = static_cast<uint32_t>(sizeof(output) + content.size());
            if(capacity < *length) return NEXUS_GAME_BUFFER_TOO_SMALL;
            std::memcpy(response, &output, sizeof(output));
            if(!content.empty()) std::memcpy(response + sizeof(output), content.data(), content.size());
            return NEXUS_GAME_OK;
        }
        return NEXUS_GAME_INVALID_HANDLE;
    } catch(...) { *length = 0; return NEXUS_GAME_FAILED; }
}
}
