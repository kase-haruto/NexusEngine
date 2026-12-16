#include "Runtime/Gameplay/GameApiBridge.h"
#include "Public/Nexus/GameInput.hpp"
#include "Runtime/Level/Level.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <crtdbg.h>
using namespace NexusEngine;
#include "InputConfigurationTests.inl"
// 上位の切断と再接続直後の保持抑止のどちらも下位Contextを遮断しない。
static void DisconnectedContextFallback() {
    auto definition = std::make_shared<EnhancedInputDefinition>();
    auto& action = definition->actions.emplace_back();
    action.name = "Axis";
    action.type = InputActionType::Axis2D;
    action.trigger.threshold = 0;
    EnhancedInputContext high;
    high.reference = {"Pad.inputcontext", 10, true};
    high.value.name = "Pad";
    high.value.mappings = {{"Axis.inputaction", {InputBindingSource::GamepadButton, NEXUS_PAD_A, 0, {1, 0}}}};
    high.actions = {0};
    EnhancedInputContext low;
    low.reference = {"Mouse.inputcontext", 0, true};
    low.value.name = "Mouse";
    low.value.mappings = {{"Axis.inputaction", {InputBindingSource::MouseX, 0, 0, {1, 0}}}};
    low.actions = {0};
    definition->contexts = {high, low};
    InputConfigurationRuntime runtime;
    runtime.Configure({definition});
    InputFrame frame{};
    frame.focused = true;
    frame.deltaX = .5f;
    runtime.Advance(frame);
    assert(runtime.Frame().actions[0].value[0] == .5f);
    frame.gamepads[0].connected = true;
    frame.gamepads[0].down = NEXUS_PAD_A;
    runtime.Advance(frame);
    assert(runtime.Frame().actions[0].value[0] == .5f);
    frame.gamepads[0].down = 0;
    runtime.Advance(frame);
    assert(runtime.Frame().actions[0].value[0] == 0.f);
    frame.gamepads[0].down = NEXUS_PAD_A;
    runtime.Advance(frame);
    assert(runtime.Frame().actions[0].value[0] == 1.f);
}

/** 入力だけのCPU回帰。Editor全体を起動せず、同じ公開API経路を検証する。 */
int main(int argc, char** argv) {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    DisconnectedContextFallback();
    InputConfigurationOperations();
    // 手動の移行検証でも既存のRuntime loaderを通す。
    if(argc == 3) {
        const auto converted = InputConfiguration::Load(argv[1], argv[2]);
        assert(converted && converted->IsValid());
        std::cout << "PASS: converted legacy input project\n";
    }
    return 0;
}
