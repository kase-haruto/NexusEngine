#include "TerminalBackend.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <shellapi.h>
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace NexusEngine {
namespace {
namespace fs = std::filesystem;
constexpr size_t QueueLimit = 256 * 1024;

struct Handle {
    ~Handle();
    void Close();
    HANDLE value = nullptr;
};

Handle::~Handle() {
    Close();
}

void Handle::Close() {
    if (value) {
        CloseHandle(value);
        value = nullptr;
    }
}

fs::path Search(const wchar_t* name) {
    wchar_t found[32768];
    const auto length = SearchPathW(nullptr, name, nullptr, static_cast<DWORD>(std::size(found)), found, nullptr);
    return length && length < std::size(found) ? fs::path(found) : fs::path{};
}

fs::path ShellPath(TerminalShell shell) {
    wchar_t system[32768];
    const auto length = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)));
    const auto root = length && length < std::size(system) ? fs::path(system) : fs::path{};
    if (shell == TerminalShell::CommandPrompt) {
        return root / L"cmd.exe";
    }
    if (shell == TerminalShell::PowerShell) {
        if (const auto pwsh = Search(L"pwsh.exe"); !pwsh.empty()) {
            return pwsh;
        }
        return root / L"WindowsPowerShell/v1.0/powershell.exe";
    }
    if (shell == TerminalShell::GitBash) {
        const auto git = Search(L"git.exe");
        std::error_code error;
        if (!git.empty()) {
            const auto bash = git.parent_path().parent_path() / L"bin/bash.exe";
            if (fs::is_regular_file(bash, error)) {
                return bash;
            }
        }
        for (const auto* name : {L"ProgramW6432", L"ProgramFiles", L"LOCALAPPDATA"}) {
            wchar_t folder[32768];
            const auto size = GetEnvironmentVariableW(name, folder, static_cast<DWORD>(std::size(folder)));
            if (size == 0 || size >= std::size(folder)) {
                continue;
            }
            for (const auto* relative : {L"Git/bin/bash.exe", L"Programs/Git/bin/bash.exe"}) {
                const auto bash = fs::path(folder) / relative;
                if (fs::is_regular_file(bash, error)) {
                    return bash;
                }
            }
        }
    }
    return {};
}

std::wstring Arguments(TerminalShell shell) {
    switch (shell) {
    case TerminalShell::CommandPrompt:
        // OSC 9;9の後ろに通常のCMDプロンプトを表示する。
        return LR"( /k prompt $E]9;9;$P$E\$P$G)";
    case TerminalShell::PowerShell:
        return LR"( -NoExit -Command "$global:NexusTerminalPrompt = $function:prompt; function global:prompt { if ($PWD.Provider.Name -eq 'FileSystem') { [Console]::Write(([char]27 + ']9;9;' + $PWD.ProviderPath + [char]7)) }; & $global:NexusTerminalPrompt }")";
    case TerminalShell::GitBash:
        return L" --login -i";
    default:
        return {};
    }
}

struct CaseInsensitive {
    bool operator()(const std::wstring& left, const std::wstring& right) const;
};

bool CaseInsensitive::operator()(const std::wstring& left, const std::wstring& right) const {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
}

std::wstring Environment(TerminalShell shell) {
    // 親Editorや他セッションの環境には触れず、CreateProcess用のUnicode環境ブロックを組み立てる。
    std::map<std::wstring, std::wstring, CaseInsensitive> values;
    if (auto* inherited = GetEnvironmentStringsW()) {
        for (auto* next = inherited; *next;) {
            const std::wstring entry(next);
            const auto equals = entry.find(L'=', 1);
            if (equals != entry.npos) {
                values[entry.substr(0, equals)] = entry.substr(equals + 1);
            }
            next += entry.size() + 1;
        }
        FreeEnvironmentStringsW(inherited);
    }
    values[L"TERM"] = L"xterm-256color";
    values[L"COLORTERM"] = L"truecolor";
    if (shell == TerminalShell::GitBash) {
        values[L"CHERE_INVOKING"] = L"1";
    }
    if (Search(L"git.exe").empty()) {
        const auto bash = ShellPath(TerminalShell::GitBash);
        if (!bash.empty()) {
            values[L"PATH"] += L";" + (bash.parent_path().parent_path() / L"cmd").wstring();
        }
    }
    std::wstring block;
    for (const auto& [name, value] : values) {
        block += name + L'=' + value + L'\0';
    }
    block.push_back(L'\0');
    return block;
}
}

struct TerminalBackend::State {
    void Run(TerminalShell shell, const fs::path& directory);
    void ReadOutput(HANDLE pipe);
    void WriteInput(HANDLE pipe);

    std::mutex mutex;
    std::condition_variable wake;
    std::string input, output;
    COORD size{};
    std::atomic<bool> stopping{false}, finished{false};
    std::atomic<unsigned long> error{0}, exitCode{0};
    std::thread worker;
};

void TerminalBackend::State::ReadOutput(HANDLE pipe) {
    char buffer[8192];
    DWORD count = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &count, nullptr) && count) {
        std::unique_lock lock(mutex);
        // バックプレッシャーでVTストリームを保つ。終了時は読取りを続けながら破棄する。
        wake.wait(lock, [&] { return stopping.load() || output.size() + count <= QueueLimit; });
        if (!stopping) {
            output.append(buffer, count);
        }
    }
}

void TerminalBackend::State::WriteInput(HANDLE pipe) {
    for (;;) {
        std::string bytes;
        {
            std::unique_lock lock(mutex);
            wake.wait(lock, [&] { return stopping.load() || !input.empty(); });
            if (stopping) {
                return;
            }
            bytes.swap(input);
        }
        for (size_t offset = 0; offset < bytes.size() && !stopping;) {
            DWORD written = 0;
            if (!WriteFile(pipe, bytes.data() + offset, static_cast<DWORD>(bytes.size() - offset), &written, nullptr) || !written) {
                return;
            }
            offset += written;
        }
    }
}

void TerminalBackend::State::Run(TerminalShell shell, const fs::path& directory) {
    const auto executable = ShellPath(shell);
    if (executable.empty()) {
        error = ERROR_FILE_NOT_FOUND;
        return;
    }
    Handle childInput, hostInput, hostOutput, childOutput;
    if (!CreatePipe(&childInput.value, &hostInput.value, nullptr, 0) ||
        !CreatePipe(&hostOutput.value, &childOutput.value, nullptr, 0)) {
        error = GetLastError();
        return;
    }
    COORD current;
    {
        const std::lock_guard lock(mutex);
        current = size;
    }
    HPCON console = nullptr;
    const auto result = CreatePseudoConsole(current, childInput.value, childOutput.value, 0, &console);
    if (FAILED(result)) {
        error = static_cast<unsigned long>(result);
        return;
    }
    // CreateProcessとClosePseudoConsoleの最中も、ホストからの出力を排出する。
    std::thread reader(&State::ReadOutput, this, hostOutput.value);
    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    std::vector<std::byte> storage(attributeSize);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    PROCESS_INFORMATION process{};
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job.value && !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
        job.Close();
    }
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize)) {
        error = GetLastError();
    } else {
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                       console, sizeof(console), nullptr, nullptr)) {
            error = GetLastError();
        } else {
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof(startup);
            // 親の標準入出力がリダイレクトされていても、NULLからConPTY側のハンドルを割り当てる。
            startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            startup.lpAttributeList = attributes;
            auto command = L"\"" + executable.wstring() + L"\"" + Arguments(shell);
            auto environment = Environment(shell);
            if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                                EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED,
                                environment.data(), directory.c_str(), &startup.StartupInfo, &process)) {
                error = GetLastError();
            } else {
                if (job.value && !AssignProcessToJobObject(job.value, process.hProcess)) {
                    // Editorが制約付きのJobに属する環境ではConPTYの終了通知で終了する。
                    job.Close();
                }
                if (ResumeThread(process.hThread) == static_cast<DWORD>(-1)) {
                    error = GetLastError();
                    TerminateProcess(process.hProcess, error);
                }
            }
        }
        DeleteProcThreadAttributeList(attributes);
    }
    childInput.Close();
    childOutput.Close();

    Handle processHandle{process.hProcess}, processThread{process.hThread};
    std::thread writer;
    if (processHandle.value) {
        writer = std::thread(&State::WriteInput, this, hostInput.value);
        while (!stopping && WaitForSingleObject(processHandle.value, 25) == WAIT_TIMEOUT) {
            COORD next;
            {
                const std::lock_guard lock(mutex);
                next = size;
            }
            if (next.X != current.X || next.Y != current.Y) {
                ResizePseudoConsole(console, next);
                current = next;
            }
        }
        DWORD code = 0;
        if (GetExitCodeProcess(processHandle.value, &code)) {
            exitCode = code;
        }
    }
    job.Close();
    ClosePseudoConsole(console);
    reader.join();
    {
        const std::lock_guard lock(mutex);
        stopping = true;
    }
    wake.notify_all();
    if (writer.joinable()) {
        writer.join();
    }
}

TerminalBackend::TerminalBackend(TerminalShell shell, fs::path directory, int columns, int rows)
    : state_(std::make_unique<State>()) {
    state_->size = {static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
    state_->worker = std::thread([state = state_.get(), shell, directory = std::move(directory)] {
        state->Run(shell, directory);
        state->finished = true;
    });
}

TerminalBackend::~TerminalBackend() {
    Stop();
    state_->worker.join();
}

void TerminalBackend::Send(std::string_view bytes) {
    const std::lock_guard lock(state_->mutex);
    if (!state_->stopping && state_->input.size() + bytes.size() <= QueueLimit) {
        state_->input.append(bytes);
        state_->wake.notify_all();
    }
}

void TerminalBackend::Resize(int columns, int rows) {
    const std::lock_guard lock(state_->mutex);
    state_->size = {static_cast<SHORT>(columns), static_cast<SHORT>(rows)};
}

std::string TerminalBackend::Read() {
    const std::lock_guard lock(state_->mutex);
    std::string bytes;
    bytes.swap(state_->output);
    state_->wake.notify_all();
    return bytes;
}

void TerminalBackend::Stop() {
    {
        const std::lock_guard lock(state_->mutex);
        state_->stopping = true;
    }
    state_->wake.notify_all();
}

bool TerminalBackend::Finished() const {
    return state_->finished;
}

unsigned long TerminalBackend::Error() const {
    return state_->error;
}

unsigned long TerminalBackend::ExitCode() const {
    return state_->exitCode;
}

bool TerminalBackend::Available(TerminalShell shell) {
    return shell == TerminalShell::Engine || !ShellPath(shell).empty();
}

fs::path TerminalBackend::GitExecutable() {
    if (auto git = Search(L"git.exe"); !git.empty()) {
        return git;
    }
    const auto bash = ShellPath(TerminalShell::GitBash);
    if (!bash.empty()) {
        const auto git = bash.parent_path().parent_path() / L"cmd/git.exe";
        std::error_code error;
        if (fs::is_regular_file(git, error)) {
            return git;
        }
    }
    return {};
}

void TerminalBackend::OpenDirectory(const fs::path& directory) {
    ShellExecuteW(nullptr, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
}
