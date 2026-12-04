#pragma once
#include <string>

namespace NexusEngine {
enum class TerminalShell { CommandPrompt, PowerShell, GitBash, Engine };

/// User.settingsに保存されるTerminalの個人設定。
struct TerminalSettings {
    TerminalShell shell = TerminalShell::CommandPrompt;
    std::string directory;
    int font = 0;
    float fontSize = 16;
    float lineSpacing = 2;
    int cursor = 0;
    bool blink = true;
    int scrollback = 3000;
    int palette = 0;
    bool followOutput = true;
    bool showBranch = true;
};
}
