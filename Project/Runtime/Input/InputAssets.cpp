#include "InputAssets.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <bit>

namespace NexusEngine {
namespace {
using ProjectJson::Json;
Error Invalid(const std::string& text) {
    return Error(ErrorCategory::Resource, 280, "EnhancedInput: " + text);
}
void CheckName(const std::string& name) {
    if(name.empty() || name.size() > 63 || std::any_of(name.begin(), name.end(), [](unsigned char ch) {
        return ch <= 32 || ch == 127;
    })) {
        throw std::runtime_error("Action/Context ID must contain 1..63 UTF-8 bytes without whitespace.");
    }
}
Json Modifiers(const std::vector<InputModifier>& values) {
    auto result = Json::array();
    for(const auto& value : values) {
        result.push_back({{"kind", static_cast<uint32_t>(value.kind)}, {"value", value.value}});
    }
    return result;
}
std::vector<InputModifier> Modifiers(const Json& array) {
    if(!array.is_array() || array.size() > 16) {
        throw std::runtime_error("At most 16 Modifiers are supported.");
    }
    std::vector<InputModifier> values;
    for(const auto& entry : array) {
        ProjectJson::Keys(entry, {"kind", "value"});
        if(!entry.at("kind").is_number_integer()) {
            throw std::runtime_error("Modifier kind must be an integer.");
        }
        const auto kind = entry.at("kind").get<int64_t>();
        const auto value = entry.at("value").get<std::array<float, 2>>();
        if(kind < 0 || kind > static_cast<int64_t>(InputModifierKind::UnitNormalize) || !std::isfinite(value[0]) || !std::isfinite(value[1]) ||
            std::abs(value[0]) > 100 || std::abs(value[1]) > 100 ||
            (kind == 3 && (value[0] < 0 || value[0] >= 1)) || (kind == 5 && value[0] <= 0) ||
            (kind == static_cast<int64_t>(InputModifierKind::ClampMagnitude) && value[0] < 0)) {
            throw std::runtime_error("Invalid Modifier parameters.");
        }
        values.push_back({static_cast<InputModifierKind>(kind), value});
    }
    return values;
}
Json ActionJson(const InputActionAsset& value) {
    Json json = {{"version", 1}, {"name", value.name}, {"type", static_cast<uint32_t>(value.type)},
        {"consumeInput", value.consumeInput}, {"modifiers", Modifiers(value.modifiers)},
        {"trigger", {{"kind", static_cast<uint32_t>(value.trigger.kind)}, {"threshold", value.trigger.threshold},
            {"seconds", value.trigger.seconds}, {"chord", value.trigger.chord}}}};
    if(!value.displayName.empty()) {
        json["displayName"] = value.displayName;
    }
    if(!value.description.empty()) {
        json["description"] = value.description;
    }
    if(value.aggregation != InputAxisAggregation::Sum) {
        json["aggregation"] = static_cast<uint32_t>(value.aggregation);
    }
    return json;
}
InputActionAsset Action(const Json& json) {
    ProjectJson::Keys(json, {"version", "name", "type", "consumeInput", "modifiers", "trigger", "displayName", "description", "aggregation"});
    if(json.at("version") != 1) {
        throw std::runtime_error("Unsupported Input Action version.");
    }
    InputActionAsset value;
    value.name = json.at("name").get<std::string>();
    CheckName(value.name);
    if(json.contains("displayName")) {
        value.displayName = ProjectJson::Text(json, "displayName", true);
    }
    if(json.contains("description")) {
        value.description = ProjectJson::Text(json, "description", true);
    }
    if(value.displayName.size() > 127 || value.description.size() > 511) {
        throw std::runtime_error("Input Action metadata exceeds its UTF-8 byte limit.");
    }
    if(!json.at("type").is_number_integer() || !json.at("trigger").at("kind").is_number_integer()) {
        throw std::runtime_error("Input type and Trigger kind must be integers.");
    }
    const auto type = json.at("type").get<int64_t>();
    if(type < 0 || type > 3) {
        throw std::runtime_error("Invalid Input Action type.");
    }
    value.type = static_cast<InputActionType>(type);
    if(json.contains("aggregation")) {
        const auto& aggregation = json.at("aggregation");
        if(!aggregation.is_number_integer() || (aggregation != 0 && aggregation != 1)) {
            throw std::runtime_error("Invalid axis aggregation.");
        }
        value.aggregation = static_cast<InputAxisAggregation>(aggregation.get<uint32_t>());
    }
    value.consumeInput = json.at("consumeInput").get<bool>();
    value.modifiers = Modifiers(json.at("modifiers"));
    const auto& trigger = json.at("trigger");
    ProjectJson::Keys(trigger, {"kind", "threshold", "seconds", "chord"});
    const auto kind = trigger.at("kind").get<int64_t>();
    value.trigger.threshold = trigger.at("threshold").get<float>();
    value.trigger.seconds = trigger.at("seconds").get<float>();
    value.trigger.chord = trigger.at("chord").get<std::string>();
    if(kind < 0 || kind > static_cast<int64_t>(InputTriggerKind::DoubleTap) || !std::isfinite(value.trigger.threshold) || value.trigger.threshold < 0 ||
        value.trigger.threshold >= 1 || !std::isfinite(value.trigger.seconds) || value.trigger.seconds <= 0 || value.trigger.seconds > 60) {
        throw std::runtime_error("Invalid Trigger parameters.");
    }
    value.trigger.kind = static_cast<InputTriggerKind>(kind);
    if(value.trigger.kind == InputTriggerKind::Chord) {
        CheckName(value.trigger.chord);
    }
    return value;
}
Json ContextJson(const InputMappingContextAsset& value) {
    auto mappings = Json::array();
    for(const auto& mapping : value.mappings) {
        mappings.push_back({{"action", mapping.action}, {"source", static_cast<uint32_t>(mapping.binding.source)},
            {"code", mapping.binding.code}, {"slot", mapping.binding.slot},
            {"scale", mapping.binding.scale[2] == 0 ? Json::array({mapping.binding.scale[0], mapping.binding.scale[1]}) :
                Json(mapping.binding.scale)},
            {"modifiers", Modifiers(mapping.modifiers)}});
    }
    return {{"version", 1}, {"name", value.name}, {"mappings", mappings}};
}
InputMappingContextAsset Context(const Json& json) {
    ProjectJson::Keys(json, {"version", "name", "mappings"});
    if(json.at("version") != 1 || !json.at("mappings").is_array() || json.at("mappings").size() > 256) {
        throw std::runtime_error("Invalid Mapping Context version or mapping count.");
    }
    InputMappingContextAsset value;
    value.name = json.at("name").get<std::string>();
    CheckName(value.name);
    for(const auto& item : json.at("mappings")) {
        ProjectJson::Keys(item, {"action", "source", "code", "slot", "scale", "modifiers"});
        InputAssetMapping mapping;
        mapping.action = item.at("action").get<std::string>();
        for(const auto* key : {"source", "code", "slot"}) {
            if(!item.at(key).is_number_integer() || item.at(key).get<int64_t>() < 0 || item.at(key).get<uint64_t>() > UINT32_MAX) {
                throw std::runtime_error("Invalid binding integer.");
            }
        }
        const auto& scale = item.at("scale");
        if(!scale.is_array() || (scale.size() != 2 && scale.size() != 3)) {
            throw std::runtime_error("Input binding scale requires two or three components.");
        }
        mapping.binding = {static_cast<InputBindingSource>(item.at("source").get<uint32_t>()),
            item.at("code").get<uint32_t>(), item.at("slot").get<uint32_t>(),
            {scale[0].get<float>(), scale[1].get<float>(), scale.size() == 3 ? scale[2].get<float>() : 0.f}};
        const auto& binding = mapping.binding;
        if(mapping.action.empty() || mapping.action.size() > 1024 || static_cast<uint32_t>(binding.source) > 10 ||
            binding.slot > 3 || (binding.source == InputBindingSource::Key && binding.code > 255) ||
            (binding.source == InputBindingSource::GamepadButton && (binding.code == 0 || (binding.code & ~0xf3ffu) || (binding.code & (binding.code - 1)))) ||
            std::ranges::any_of(binding.scale, [](float axis) {
                return !std::isfinite(axis) || std::abs(axis) > 100;
            })) {
            throw std::runtime_error("Invalid Mapping Context binding or Action reference.");
        }
        mapping.modifiers = Modifiers(item.at("modifiers"));
        value.mappings.push_back(std::move(mapping));
    }
    return value;
}
// 3D長を使い、従来のXY入力はゼロのZ成分として扱う。
float Magnitude(const std::array<float, 3>& value) {
    return std::hypot(value[0], value[1], value[2]);
}
std::array<float, 3> Modify(std::array<float, 3> value, const std::vector<InputModifier>& modifiers) {
    // Modifierが空のMappingでも、異常なdeltaや積算結果をABIへ漏らさない。
    for(auto& axis : value) {
        axis = std::isfinite(axis) ? std::clamp(axis, -1000000.f, 1000000.f) : 0;
    }
    for(const auto& modifier : modifiers) {
        const float length = Magnitude(value);
        switch(modifier.kind) {
        case InputModifierKind::Scale:
            value[0] *= modifier.value[0];
            value[1] *= modifier.value[1];
            break;
        case InputModifierKind::Negate:
            value[0] = -value[0];
            value[1] = -value[1];
            value[2] = -value[2];
            break;
        case InputModifierKind::Swizzle:
            std::swap(value[0], value[1]);
            break;
        case InputModifierKind::DeadZone:
            if(length <= modifier.value[0]) {
                value = {};
            } else {
                const float scale = (length - modifier.value[0]) / ((1 - modifier.value[0]) * length);
                value[0] *= scale;
                value[1] *= scale;
                value[2] *= scale;
            }
            break;
        case InputModifierKind::Normalize:
            if(length > 1) {
                value[0] /= length;
                value[1] /= length;
                value[2] /= length;
            }
            break;
        case InputModifierKind::UnitNormalize:
            if(length > 0) {
                value[0] /= length;
                value[1] /= length;
                value[2] /= length;
            }
            break;
        case InputModifierKind::ClampMagnitude:
            if(length > modifier.value[0]) {
                const float scale = modifier.value[0] / length;
                value[0] *= scale;
                value[1] *= scale;
                value[2] *= scale;
            }
            break;
        case InputModifierKind::ResponseCurve:
            for(auto& axis : value) {
                axis = std::copysign(std::pow(std::abs(axis), modifier.value[0]), axis);
            }
            break;
        }
        // マウスdeltaは1へclampしない。異常な積算・powだけを有限値へ抑える。
        for(auto& axis : value) {
            axis = std::isfinite(axis) ? std::clamp(axis, -1000000.f, 1000000.f) : 0;
        }
    }
    return value;
}
struct Sample {
    float value = 0;
    bool tap = false;
};
Sample Read(const InputBinding& binding, const InputFrame& input) {
    if(!input.focused) {
        return {};
    }
    switch(binding.source) {
    case InputBindingSource::Key: return {input.down[binding.code] ? 1.f : 0.f, input.pressed[binding.code] != 0};
    case InputBindingSource::MouseX: return {input.deltaX};
    case InputBindingSource::MouseY: return {input.deltaY};
    case InputBindingSource::Wheel: return {input.wheel};
    default: break;
    }
    const auto& pad = input.gamepads[binding.slot];
    if(!pad.connected) {
        return {};
    }
    switch(binding.source) {
    case InputBindingSource::GamepadButton: return {(pad.down & binding.code) ? 1.f : 0.f, (pad.pressed & binding.code) != 0};
    case InputBindingSource::LeftX: return {pad.leftStick[0]};
    case InputBindingSource::LeftY: return {pad.leftStick[1]};
    case InputBindingSource::RightX: return {pad.rightStick[0]};
    case InputBindingSource::RightY: return {pad.rightStick[1]};
    case InputBindingSource::LeftTrigger: return {pad.leftTrigger};
    case InputBindingSource::RightTrigger: return {pad.rightTrigger};
    default: return {};
    }
}
size_t SourceIndex(const InputBinding& binding) {
    if(binding.source == InputBindingSource::Key) {
        return binding.code;
    }
    if(binding.source == InputBindingSource::GamepadButton) {
        return 256 + binding.slot * 32 + std::countr_zero(binding.code);
    }
    return 384 + static_cast<size_t>(binding.source) * 4 +
        (binding.source >= InputBindingSource::MouseX ? 0 : binding.slot);
}
}
Result<InputActionAsset> InputAssets::LoadAction(const std::filesystem::path& file) {
    const auto json = ProjectJson::Read(file);
    if(!json) {
        return std::unexpected(json.error());
    }
    try {
        return Action(*json);
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
bool InputAssets::IsValid(const EnhancedInputDefinition& definition) noexcept {
    try {
        if(definition.actions.size() > 32 || definition.contexts.size() > 32) {
            return false;
        }
        std::set<std::string> names, contexts;
        for(const auto& action : definition.actions) {
            static_cast<void>(Action(ActionJson(action)));
            if(!names.insert(action.name).second) {
                return false;
            }
        }
        for(const auto& context : definition.contexts) {
            static_cast<void>(Context(ContextJson(context.value)));
            if(context.actions.size() != context.value.mappings.size() || !contexts.insert(context.value.name).second) {
                return false;
            }
            for(const auto index : context.actions) {
                if(index >= definition.actions.size()) {
                    return false;
                }
            }
        }
        // Chord依存の循環は実行前に拒否する。Holdなどの時間状態を再帰的に進めない。
        for(size_t index = 0; index < definition.actions.size(); ++index) {
            std::set<size_t> chain;
            size_t current = index;
            while(definition.actions[current].trigger.kind == InputTriggerKind::Chord) {
                if(!chain.insert(current).second) {
                    return false;
                }
                const auto& name = definition.actions[current].trigger.chord;
                const auto found = std::ranges::find(definition.actions, name, &InputActionAsset::name);
                if(found == definition.actions.end()) {
                    return false;
                }
                current = static_cast<size_t>(found - definition.actions.begin());
            }
        }
        return true;
    } catch(...) {
        return false;
    }
}
Result<InputMappingContextAsset> InputAssets::LoadContext(const std::filesystem::path& file) {
    const auto json = ProjectJson::Read(file);
    if(!json) {
        return std::unexpected(json.error());
    }
    try {
        return Context(*json);
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
Result<void> InputAssets::Save(const std::filesystem::path& file, const InputActionAsset& value) {
    try {
        const auto json = ActionJson(value);
        static_cast<void>(Action(json));
        return ProjectJson::Write(file, json);
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
Result<void> InputAssets::Save(const std::filesystem::path& file, const InputMappingContextAsset& value) {
    try {
        const auto json = ContextJson(value);
        static_cast<void>(Context(json));
        return ProjectJson::Write(file, json);
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
Result<void> InputAssets::SaveProject(const std::filesystem::path& file, const std::vector<InputContextReference>& contexts) {
    if(contexts.size() > 32) {
        return std::unexpected(Invalid("At most 32 Contexts are supported."));
    }
    auto values = Json::array();
    for(const auto& context : contexts) {
        values.push_back({{"asset", context.asset}, {"priority", context.priority}, {"active", context.active}});
    }
    return ProjectJson::Write(file, {{"version", 2}, {"contexts", values}});
}
////////////////////////////
// 参照の内容だけを読み、参照先の検証はRuntimeの構成読込まで行わない
////////////////////////////
Result<std::vector<InputContextReference>> InputAssets::LoadProjectReferences(const std::filesystem::path& file) {
    const auto json = ProjectJson::Read(file);
    if(!json) {
        return std::unexpected(json.error());
    }
    try {
        ProjectJson::Keys(*json, {"version", "contexts"});
        if(json->at("version") != 2 || !json->at("contexts").is_array() || json->at("contexts").size() > 32) {
            throw std::runtime_error("Invalid Input configuration version or Context count.");
        }
        std::vector<InputContextReference> references;
        for(const auto& entry : json->at("contexts")) {
            ProjectJson::Keys(entry, {"asset", "priority", "active"});
            references.push_back({entry.at("asset").get<std::string>(), entry.at("priority").get<int32_t>(),
                entry.at("active").get<bool>()});
        }
        return references;
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
Result<InputConfiguration> InputAssets::LoadProject(const std::filesystem::path& file, const std::filesystem::path& assets) {
    const auto references = LoadProjectReferences(file);
    if(!references) {
        return std::unexpected(references.error());
    }
    try {
        auto definition = std::make_shared<EnhancedInputDefinition>();
        std::map<std::filesystem::path, size_t> actionFiles;
        std::set<std::filesystem::path> contextFiles;
        std::set<std::string> names, contextNames;
        for(const auto& reference : *references) {
            EnhancedInputContext context;
            context.reference = reference;
            auto path = ResolveAssetReference(assets, context.reference.asset);
            if(!path || path->extension() != ".inputcontext" || !contextFiles.insert(*path).second) {
                throw std::runtime_error("Invalid or duplicate Input Mapping Context reference: " + context.reference.asset);
            }
            const auto loaded = LoadContext(*path);
            if(!loaded) {
                throw std::runtime_error(loaded.error().GetMessageText());
            }
            context.value = *loaded;
            context.assetReference = ReadAssetIdentity(std::filesystem::weakly_canonical(assets), *path);
            if(!contextNames.insert(context.value.name).second) {
                throw std::runtime_error("Duplicate Mapping Context ID.");
            }
            for(const auto& mapping : context.value.mappings) {
                const auto actionPath = ResolveAssetReference(assets, mapping.action);
                if(!actionPath || actionPath->extension() != ".inputaction") {
                    throw std::runtime_error("Unresolved Input Action: " + mapping.action);
                }
                auto found = actionFiles.find(*actionPath);
                if(found == actionFiles.end()) {
                    auto action = LoadAction(*actionPath);
                    if(!action) {
                        throw std::runtime_error(action.error().GetMessageText());
                    }
                    if(definition->actions.size() >= 32 || !names.insert(action->name).second) {
                        throw std::runtime_error("Duplicate Input Action ID or more than 32 Actions.");
                    }
                    found = actionFiles.emplace(*actionPath, definition->actions.size()).first;
                    action->assetReference = ReadAssetIdentity(std::filesystem::weakly_canonical(assets), *actionPath);
                    definition->actions.push_back(std::move(*action));
                }
                context.actions.push_back(found->second);
            }
            definition->contexts.push_back(std::move(context));
        }
        for(const auto& action : definition->actions) {
            if(action.trigger.kind == InputTriggerKind::Chord &&
                (action.trigger.chord == action.name || !names.contains(action.trigger.chord))) {
                throw std::runtime_error("Chord must refer to another loaded Input Action.");
            }
        }
        InputConfiguration map;
        map.enhanced = std::move(definition);
        if(!map.IsValid()) {
            throw std::runtime_error("Invalid Input definition or cyclic Chord dependency.");
        }
        return map;
    } catch(const std::exception& error) {
        return std::unexpected(Invalid(error.what()));
    }
}
EnhancedInputRuntime::EnhancedInputRuntime(std::shared_ptr<const EnhancedInputDefinition> definition) : definition_(std::move(definition)) {
    frame_.frame.count = static_cast<uint32_t>(definition_->actions.size());
    for(size_t index = 0; index < definition_->actions.size(); ++index) {
        const auto& action = definition_->actions[index];
        std::memcpy(frame_.frame.actions[index].name, action.name.data(), action.name.size());
        frame3D_.kinds[index] = static_cast<uint32_t>(action.type);
        if(action.assetReference.size() == 44) {
            // Game Servicesの4 KiB上限内に収まるよう、UUIDを16バイトで格納する。
            const auto digit = [](char character) -> uint8_t {
                return static_cast<uint8_t>(character >= 'a' ? character - 'a' + 10 : character - '0');
            };
            size_t offset = 8;
            for(auto& byte : frame3D_.actionAssets[index]) {
                if(action.assetReference[offset] == '-') {
                    ++offset;
                }
                byte = static_cast<uint8_t>(digit(action.assetReference[offset]) * 16 + digit(action.assetReference[offset + 1]));
                offset += 2;
            }
        }
        // 旧SDKのXY投影は従来のAxis2Dとして公開し、値型のABI検証を通す。
        frame_.frame.actions[index].kind = static_cast<uint32_t>(
            action.type == InputActionType::Axis3D ? InputActionType::Axis2D : action.type);
        if(action.trigger.kind == InputTriggerKind::Chord) {
            // 定義は構成時に検証済み。参照IDの検索を入力frameから外す。
            const auto required = std::ranges::find(definition_->actions, action.trigger.chord, &InputActionAsset::name);
            chordActions_[index] = static_cast<size_t>(required - definition_->actions.begin());
        }
    }
    for(size_t index = 0; index < definition_->contexts.size(); ++index) {
        pending_[index] = definition_->contexts[index].reference.active;
        pendingPriorities_[index] = definition_->contexts[index].reference.priority;
    }
}
bool EnhancedInputRuntime::AddContext(std::string_view name, int32_t priority) noexcept {
    for(size_t index = 0; index < definition_->contexts.size(); ++index) {
        const auto& context = definition_->contexts[index];
        if(context.value.name == name || context.reference.asset == name || (!name.empty() && context.assetReference == name)) {
            pending_[index] = true;
            pendingPriorities_[index] = priority;
            return true;
        }
    }
    return false;
}
bool EnhancedInputRuntime::RemoveContext(std::string_view name) noexcept {
    for(size_t index = 0; index < definition_->contexts.size(); ++index) {
        const auto& context = definition_->contexts[index];
        if(context.value.name == name || context.reference.asset == name || (!name.empty() && context.assetReference == name)) {
            pending_[index] = false;
            return true;
        }
    }
    return false;
}
void EnhancedInputRuntime::ClearContexts() noexcept {
    pending_.fill(false);
}
const NexusInputActionsFrameV1& EnhancedInputRuntime::Frame() const noexcept {
    return frame_.frame;
}
const NexusEnhancedInputFrameV1& EnhancedInputRuntime::EnhancedFrame() const noexcept {
    return frame_;
}
////////////////////////////
// 診断の領域は評価の外で確保し、要求されたframeでだけ値を記録する
////////////////////////////
const InputDebugFrame* EnhancedInputRuntime::RequestDebugFrame() {
    if(!debugFrame_) {
        auto debug = std::make_unique<InputDebugFrame>();
        debug->contexts.reserve(definition_->contexts.size());
        size_t capacity = 0;
        for(const auto& context : definition_->contexts) {
            capacity += context.value.mappings.size();
        }
        debug->mappings.reserve(capacity);
        debugFrame_ = std::move(debug);
    }
    debugRequested_ = true;
    return debugAvailable_ ? debugFrame_.get() : nullptr;
}

////////////////////////////
// 同一評価frameのXYZを公開する
////////////////////////////
const NexusEnhancedInputFrameV2& EnhancedInputRuntime::EnhancedFrame3D() const noexcept {
    return frame3D_;
}
void EnhancedInputRuntime::Advance(const InputFrame& input) noexcept {
    auto* debug = debugRequested_ ? debugFrame_.get() : nullptr;
    debugRequested_ = false;
    debugAvailable_ = debug != nullptr;
    if(debug) {
        debug->contexts.clear();
        debug->mappings.clear();
    }
    const auto count = definition_->actions.size();
    std::array<std::array<float, 3>, 32> values{};
    std::array<bool, 32> taps{}, available{};
    std::array<size_t, 32> ownerContext{};
    ownerContext.fill(32);
    std::array<size_t, 32> order{};
    for(size_t index = 0; index < definition_->contexts.size(); ++index) {
        order[index] = index;
    }
    // 同じpriorityは設定順で確定する。frame中にContext要求が来ても現在のsnapshotは変えない。
    std::sort(order.begin(), order.begin() + definition_->contexts.size(), [&](size_t a, size_t b) {
        return pendingPriorities_[a] == pendingPriorities_[b] ? a < b : pendingPriorities_[a] > pendingPriorities_[b];
    });
    std::array<bool, 512> consumed{};
    const bool resumed = inputWasSuppressed_ && input.focused;
    inputWasSuppressed_ = !input.focused;
    frame_.frame.focused = input.focused ? 1u : 0u;
    std::memset(frame_.frame.context, 0, sizeof(frame_.frame.context));
    bool named = false;
    for(size_t position = 0; position < definition_->contexts.size(); ++position) {
        const auto index = order[position];
        if(!pending_[index]) {
            blocked_[index].fill(true);
            continue;
        }
        const auto& context = definition_->contexts[index];
        if(debug) {
            debug->contexts.push_back({context.value.name, pendingPriorities_[index]});
        }
        if(!named) {
            std::memcpy(frame_.frame.context, context.value.name.data(), context.value.name.size());
            named = true;
        }
        auto nextConsumed = consumed;
        for(size_t mappingIndex = 0; mappingIndex < context.value.mappings.size(); ++mappingIndex) {
            const auto& mapping = context.value.mappings[mappingIndex];
            const auto actionIndex = context.actions[mappingIndex];
            const auto& action = definition_->actions[actionIndex];
            InputDebugFrame::Mapping* trace = nullptr;
            if(debug) {
                trace = &debug->mappings.emplace_back(context.value.name, action.name, mappingIndex,
                    InputDebugFrame::MappingState::Invalid);
            }
            if(ownerContext[actionIndex] != 32 && ownerContext[actionIndex] != index) {
                blocked_[index][mappingIndex] = true;
                if(trace) {
                    trace->state = InputDebugFrame::MappingState::Shadowed;
                }
                continue;
            }
            const size_t source = SourceIndex(mapping.binding);
            const bool wasBlocked = blocked_[index][mappingIndex];
            blocked_[index][mappingIndex] = consumed[source];
            if(consumed[source]) {
                if(trace) {
                    trace->state = InputDebugFrame::MappingState::Consumed;
                }
                continue;
            }
            // 切断は中立入力とは区別する。唯一の入力元が切断された場合は解放Triggerの代わりに取消へ進む。
            const auto device = mapping.binding.source;
            const bool gamepad = device >= InputBindingSource::GamepadButton && device <= InputBindingSource::RightTrigger;
            if(gamepad && !input.gamepads[mapping.binding.slot].connected) {
                suppressedBindings_[index][mappingIndex] = true;
                if(trace) {
                    trace->state = InputDebugFrame::MappingState::Disconnected;
                }
                continue;
            }
            const auto sample = Read(mapping.binding, input);
            if(!std::isfinite(sample.value)) {
                continue;
            }
            // Action全体ではなくMappingごとに保持の持ち越しを抑える。
            // キーボードが遮断されても、別Pad bindingの存在で再発火しないようにする。
            auto& suppressed = suppressedBindings_[index][mappingIndex];
            // Padのedgeはfocus復帰時に再生成されるため、中立に戻るまで押しっぱなしを遮断する。
            const bool resumedHeldInput = resumed && (gamepad || (device == InputBindingSource::Key && !sample.tap));
            if(sample.value != 0 && (resumedHeldInput || (wasBlocked && !sample.tap))) {
                suppressed = true;
            }
            if(sample.value == 0) {
                suppressed = false;
            }
            if(suppressed) {
                if(trace) {
                    trace->state = InputDebugFrame::MappingState::Suppressed;
                }
                continue;
            }
            // 利用可能な入力元だけが下位Contextを遮断する。
            ownerContext[actionIndex] = index;
            if(action.consumeInput) {
                nextConsumed[source] = true;
            }
            available[actionIndex] = true;
            const std::array<float, 3> contribution{
                sample.value * mapping.binding.scale[0], sample.value * mapping.binding.scale[1],
                action.type == InputActionType::Axis3D ? sample.value * mapping.binding.scale[2] : 0.f};
            const auto value = Modify(contribution, mapping.modifiers);
            if(trace) {
                trace->state = InputDebugFrame::MappingState::Evaluated;
                trace->before = contribution;
                trace->after = value;
            }
            if(action.type == InputActionType::Button) {
                values[actionIndex][0] = std::max(values[actionIndex][0], std::abs(value[0]));
            } else if(action.aggregation == InputAxisAggregation::Strongest) {
                // 同じ強さのMappingは先頭を優先する。1Dで破棄するYは比較へ含めない。
                auto& current = values[actionIndex];
                const bool multiAxis = action.type == InputActionType::Axis2D || action.type == InputActionType::Axis3D;
                const float nextMagnitude = multiAxis ? Magnitude(value) : std::abs(value[0]);
                const float currentMagnitude = multiAxis ? Magnitude(current) : std::abs(current[0]);
                if(nextMagnitude > currentMagnitude) {
                    current = value;
                }
            } else {
                values[actionIndex][0] += value[0];
                values[actionIndex][1] += value[1];
                values[actionIndex][2] += value[2];
            }
            taps[actionIndex] = taps[actionIndex] || (sample.tap && Magnitude({mapping.binding.scale[0], mapping.binding.scale[1], action.type == InputActionType::Axis3D ? mapping.binding.scale[2] : 0.f}) > action.trigger.threshold);
        }
        consumed = nextConsumed;
    }
    for(size_t index = 0; index < count; ++index) {
        if(debug) {
            debug->beforeActionModifiers[index] = values[index];
        }
        values[index] = Modify(values[index], definition_->actions[index].modifiers);
        if(debug) {
            debug->afterActionModifiers[index] = values[index];
        }
        const auto type = definition_->actions[index].type;
        if(type == InputActionType::Button || type == InputActionType::Axis1D) {
            values[index][1] = 0;
        }
    }
    const float dt = std::isfinite(input.deltaSeconds) && input.deltaSeconds > 0 ? std::min(input.deltaSeconds, 60.f) : 0;
    std::array<bool, 32> downs{}, fires{}, starts{};
    std::array<float, 32> durations{};
    std::array<uint32_t, 32> doubleTapEvents{};
    for(size_t index = 0; index < count; ++index) {
        const auto& action = definition_->actions[index];
        const bool previous = actuated_[index];
        bool down = available[index] && input.focused && Magnitude(values[index]) > action.trigger.threshold;
        downs[index] = down;
        starts[index] = !previous && (down || taps[index]);
        durations[index] = held_[index] + (down ? dt : 0);
        switch(action.trigger.kind) {
        case InputTriggerKind::Down: fires[index] = down || taps[index]; break;
        case InputTriggerKind::Pressed: fires[index] = starts[index]; break;
        case InputTriggerKind::Released: fires[index] = previous && !down && input.focused && available[index]; break;
        case InputTriggerKind::Hold: fires[index] = down && durations[index] >= action.trigger.seconds; break;
        case InputTriggerKind::Tap: fires[index] = ((previous && !down && held_[index] <= action.trigger.seconds) || (taps[index] && !down)) && input.focused && available[index]; break;
        case InputTriggerKind::Chord: fires[index] = down; break;
        case InputTriggerKind::DoubleTap: {
            auto& gesture = doubleTaps_[index];
            auto& events = doubleTapEvents[index];
            const float limit = action.trigger.seconds;
            const bool usable = input.focused && available[index];

            // フォーカスや割り当て先のContextが変わったら、直前の短押しを引き継がない。
            if(gesture.pending && (!usable || gesture.context != ownerContext[index])) {
                gesture = {};
                events |= NEXUS_INPUT_CANCELED;
            }
            if(!usable) {
                break;
            }
            if(gesture.firstReleased) {
                gesture.elapsed += dt;
                if(gesture.elapsed > limit) {
                    gesture = {};
                    events |= NEXUS_INPUT_CANCELED;
                }
            }
            if(!gesture.pending && starts[index]) {
                gesture.pending = true;
                gesture.context = ownerContext[index];
                events |= NEXUS_INPUT_STARTED;
            }
            if(!gesture.pending) {
                break;
            }

            // 同じ入力frame内に押下と解放があった場合も1回の短押しとして扱う。
            if(!down && ((previous && held_[index] <= limit) || (!previous && taps[index]))) {
                if(gesture.firstReleased) {
                    fires[index] = true;
                    events |= NEXUS_INPUT_TRIGGERED | NEXUS_INPUT_COMPLETED;
                    gesture = {};
                } else {
                    gesture.firstReleased = true;
                }
            } else if(down && !gesture.firstReleased && durations[index] > limit) {
                gesture = {};
                events |= NEXUS_INPUT_CANCELED;
            }
            if(gesture.pending && !(events & NEXUS_INPUT_STARTED)) {
                events |= NEXUS_INPUT_ONGOING;
            }
            break;
        }
        }
    }
    // Chordは他Actionの今回のTrigger結果を使う。Asset列挙順に依存させない。
    std::array<uint8_t, 32> visited{};
    const auto resolveChord = [&](auto&& self, size_t index) -> bool {
        if(visited[index] == 2) {
            return fires[index];
        }
        if(visited[index] == 1) {
            return false;
        }
        visited[index] = 1;
        const auto& action = definition_->actions[index];
        if(action.trigger.kind == InputTriggerKind::Chord) {
            const size_t required = chordActions_[index];
            fires[index] = fires[index] && required < count && self(self, required);
        }
        visited[index] = 2;
        return fires[index];
    };
    for(size_t index = 0; index < count; ++index) {
        static_cast<void>(resolveChord(resolveChord, index));
    }
    for(size_t index = 0; index < count; ++index) {
        const auto& action = definition_->actions[index];
        auto& state = frame_.frame.actions[index];
        const bool previous = actuated_[index];
        const bool previousTriggered = triggered_[index];
        const bool down = downs[index], fire = fires[index], started = starts[index];
        const float duration = durations[index];
        const bool canceled = previous && !down && (!available[index] || !input.focused || (!previousTriggered && !fire));
        const bool completed = !down && (previous || started) && (previousTriggered || fire) && !canceled;
        uint32_t events = started ? NEXUS_INPUT_STARTED : 0;
        if(down && !fire && (action.trigger.kind == InputTriggerKind::Hold || action.trigger.kind == InputTriggerKind::Tap)) {
            events |= NEXUS_INPUT_ONGOING;
        }
        if(fire) {
            events |= NEXUS_INPUT_TRIGGERED;
        }
        if(canceled) {
            events |= NEXUS_INPUT_CANCELED;
        }
        if(completed) {
            events |= NEXUS_INPUT_COMPLETED;
        }
        if(action.trigger.kind == InputTriggerKind::DoubleTap) {
            events = doubleTapEvents[index];
        }
        frame_.events[index] = events;
        const bool priorFire = state.down != 0;
        state.down = fire && down ? 1u : 0u;
        state.pressed = fire && !priorFire ? 1u : 0u;
        state.released = (priorFire && !fire) || (events & (NEXUS_INPUT_COMPLETED | NEXUS_INPUT_CANCELED)) ? 1u : 0u;
        // Hold待機中もアナログ値を診断できる。ゲーム処理はTriggeredと組み合わせて読む。
        state.value[0] = action.type == InputActionType::Button ? (fire ? 1.f : 0.f) : values[index][0];
        state.value[1] = values[index][1];
        frame3D_.z[index] = values[index][2];
        held_[index] = down ? duration : 0;
        actuated_[index] = down;
        triggered_[index] = down && (previousTriggered || fire);
    }
}
}
