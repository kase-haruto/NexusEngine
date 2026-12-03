#include "GameInput.hpp"
#include <cstring>
#include <cmath>
#include <algorithm>

namespace NexusGame {
const NexusInputActionStateV1* ActionFrame::Find(std::string_view name) const noexcept {
    for(uint32_t index = 0; index < frame_.count; ++index) {
        if(name == frame_.actions[index].name) {
            return &frame_.actions[index];
        }
    }
    return nullptr;
}
bool ActionFrame::Contains(std::string_view name) const noexcept {
    return Find(name) != nullptr;
}
bool ActionFrame::HasEvent(std::string_view name, NexusInputTriggerEvent event) const noexcept {
    const auto* state = Find(name);
    return state && (events_[static_cast<size_t>(state - frame_.actions)] & static_cast<uint32_t>(event)) != 0;
}
bool ActionFrame::Down(std::string_view name) const noexcept {
    const auto* state = Find(name);
    return state && state->down != 0;
}
bool ActionFrame::Pressed(std::string_view name) const noexcept {
    const auto* state = Find(name);
    return state && state->pressed != 0;
}
bool ActionFrame::Released(std::string_view name) const noexcept {
    const auto* state = Find(name);
    return state && state->released != 0;
}
float ActionFrame::Value(std::string_view name) const noexcept {
    const auto* state = Find(name);
    return state ? state->value[0] : 0.f;
}
std::array<float, 2> ActionFrame::Vector2(std::string_view name) const noexcept {
    const auto* state = Find(name);
    if(!state) {
        return {};
    }
    return {state->value[0], state->value[1]};
}
////////////////////////////
// V2 snapshotのZ成分を従来のAction lookupに対応付ける
////////////////////////////
std::array<float, 3> ActionFrame::Vector3(std::string_view name) const noexcept {
    const auto* state = Find(name);
    if(!state) {
        return {};
    }
    return {state->value[0], state->value[1], z_[static_cast<size_t>(state - frame_.actions)]};
}
////////////////////////////
// UUIDをsnapshot内で解決する。空参照はアクションへ結び付けない
////////////////////////////
std::string_view ActionFrame::ActionName(InputActionReference action) const noexcept {
    if(!action.asset.empty()) {
        for(uint32_t index = 0; index < frame_.count; ++index) {
            if(action.asset == assets_[index].data()) {
                return frame_.actions[index].name;
            }
        }
    }
    return {};
}
bool ActionFrame::Contains(InputActionReference action) const noexcept {
    return Contains(ActionName(action));
}
bool ActionFrame::Down(InputActionReference action) const noexcept {
    return Down(ActionName(action));
}
bool ActionFrame::Pressed(InputActionReference action) const noexcept {
    return Pressed(ActionName(action));
}
bool ActionFrame::Released(InputActionReference action) const noexcept {
    return Released(ActionName(action));
}
float ActionFrame::Value(InputActionReference action) const noexcept {
    return Value(ActionName(action));
}
std::array<float, 2> ActionFrame::Vector2(InputActionReference action) const noexcept {
    return Vector2(ActionName(action));
}
std::array<float, 3> ActionFrame::Vector3(InputActionReference action) const noexcept {
    return Vector3(ActionName(action));
}
bool ActionFrame::HasEvent(InputActionReference action, NexusInputTriggerEvent event) const noexcept {
    return HasEvent(ActionName(action), event);
}
std::string_view ActionFrame::Context() const noexcept {
    return frame_.context;
}
////////////////////////////
// Nativeの購読はSDK側の所有オブジェクトに閉じ、RuntimeにDLLのdelegateを残さない
////////////////////////////
void InputActionSubscription::Bind(InputActionReference action, NexusInputTriggerEvent events, Callback callback) {
    asset_ = action.asset;
    events_ = events;
    callback_ = std::move(callback);
}
void InputActionSubscription::Reset() noexcept {
    callback_ = nullptr;
    asset_.clear();
    events_ = {};
}
void InputActionSubscription::Dispatch(const ActionFrame& frame) const {
    if(callback_ && frame.HasEvent(InputActionReference{asset_}, events_)) {
        // コールバック自身がResetしても実行中のcallableを保持する。
        const auto callback = callback_;
        callback(frame);
    }
}
NexusGameStatus Input::ReadActions(ActionFrame& output) const noexcept {
    output = {};
    if(api_.abiVersion != 1 || api_.structSize != sizeof(api_) || !api_.invoke || !client_) {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    NexusInputActionRequestV1 request {};
    request.operation = 8;
    NexusEnhancedInputFrameV2 packet {};
    auto& next = packet.base.frame;
    uint32_t length = 0;
    const auto status = api_.invoke(client_, {NEXUS_INPUT_COMMAND, sizeof(NEXUS_INPUT_COMMAND) - 1}, 1, {},
        {reinterpret_cast<const uint8_t*>(&request), sizeof(request)}, reinterpret_cast<uint8_t*>(&packet), sizeof(packet), &length);
    if(status != NEXUS_GAME_OK) {
        return status;
    }
    if(length != sizeof(packet) || next.count > NEXUS_INPUT_MAX_ACTIONS || next.focused > 1 ||
        !std::memchr(next.context, 0, sizeof(next.context))) {
        return NEXUS_GAME_FAILED;
    }
    for(uint32_t index = 0; index < next.count; ++index) {
        const auto& state = next.actions[index];
        if(!std::memchr(state.name, 0, sizeof(state.name))  || state.kind > 2 || packet.kinds[index] > 3 || packet.base.events[index] > 31 ||
            state.down > 1 || state.pressed > 1 || state.released > 1 ||
            !std::isfinite(state.value[0]) || !std::isfinite(state.value[1]) || !std::isfinite(packet.z[index])) {
            return NEXUS_GAME_FAILED;
        }
    }
    output.frame_ = next;
    std::copy(std::begin(packet.base.events), std::end(packet.base.events), output.events_.begin());
    std::copy(std::begin(packet.z), std::end(packet.z), output.z_.begin());
    for(uint32_t index = 0; index < next.count; ++index) {
        const auto& uuid = packet.actionAssets[index];
        if(std::ranges::all_of(uuid, [](uint8_t byte) { return byte == 0; })) {
            continue;
        }
        auto& asset = output.assets_[index];
        std::memcpy(asset.data(), "asset://", 8);
        constexpr char digits[] = "0123456789abcdef";
        size_t offset = 8;
        for(size_t byte = 0; byte < sizeof(uuid); ++byte) {
            if(byte == 4 || byte == 6 || byte == 8 || byte == 10) {
                asset[offset++] = '-';
            }
            asset[offset++] = digits[uuid[byte] >> 4];
            asset[offset++] = digits[uuid[byte] & 15u];
        }
    }
    return NEXUS_GAME_OK;
}
NexusGameStatus Input::ChangeContext(uint32_t operation, std::string_view context, int32_t priority) const noexcept {
    if(api_.abiVersion != 1 || api_.structSize != sizeof(api_) || !api_.invoke || !client_ || context.size() > 63) {
        return NEXUS_GAME_INVALID_ARGUMENT;
    }
    NexusInputContextRequestV1 request{};
    request.operation = operation;
    request.priority = priority;
    std::memcpy(request.context, context.data(), context.size());
    uint32_t length = 0;
    return api_.invoke(client_, {NEXUS_INPUT_COMMAND, sizeof(NEXUS_INPUT_COMMAND) - 1}, 1, {},
        {reinterpret_cast<const uint8_t*>(&request), sizeof(request)}, nullptr, 0, &length);
}
NexusGameStatus Input::AddMappingContext(std::string_view context, int32_t priority) const noexcept {
    return ChangeContext(5, context, priority);
}
NexusGameStatus Input::RemoveMappingContext(std::string_view context) const noexcept {
    return ChangeContext(6, context, 0);
}
NexusGameStatus Input::AddMappingContext(InputMappingContextReference context, int32_t priority) const noexcept {
    return AddMappingContext(context.asset, priority);
}
NexusGameStatus Input::RemoveMappingContext(InputMappingContextReference context) const noexcept {
    return RemoveMappingContext(context.asset);
}
NexusGameStatus Input::ClearMappingContexts() const noexcept {
    return ChangeContext(7, {}, 0);
}
}
