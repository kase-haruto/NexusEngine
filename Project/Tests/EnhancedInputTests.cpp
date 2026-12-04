#include "Runtime/Gameplay/GameApiBridge.h"
#include "Public/Nexus/GameInput.hpp"
#include "Runtime/Level/Level.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <crtdbg.h>
using namespace NexusEngine;
#include "InputConfigurationTests.inl"
/** 入力だけのCPU回帰。Editor全体を起動せず、同じ公開API経路を検証する。 */
int main(int argc, char** argv) {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    InputConfigurationOperations();
    // 手動の移行検証でも既存のRuntime loaderを通す。
    if(argc == 3) {
        const auto converted = InputConfiguration::Load(argv[1], argv[2]);
        assert(converted && converted->IsValid());
        std::cout << "PASS: converted legacy input project\n";
    }
    return 0;
}
