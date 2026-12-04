#pragma once
#include "TerminalSettings.h"
#include <filesystem>
#include <memory>
#include <string_view>

namespace NexusEngine {
/// ConPTYのプロセスと入出力スレッドを所有する。
class TerminalBackend final {
public:
    TerminalBackend(TerminalShell shell, std::filesystem::path directory, int columns, int rows);
    ~TerminalBackend();
    void Send(std::string_view bytes);
    void Resize(int columns, int rows);
    std::string Read();
    void Stop();
    bool Finished() const;
    unsigned long Error() const;
    unsigned long ExitCode() const;
    static bool Available(TerminalShell shell);
    static std::filesystem::path GitExecutable();
    static void OpenDirectory(const std::filesystem::path& directory);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
