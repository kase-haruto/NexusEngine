#include "GitService.h"
#include "TerminalBackend.h"
#include <fstream>
#include <atomic>
#include <charconv>
#include <Windows.h>

namespace NexusEngine {
namespace {
namespace fs = std::filesystem;

std::string ReadLine(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    char buffer[4096]{};
    if (!stream.getline(buffer, sizeof(buffer))) {
        return {};
    }
    std::string line(buffer);
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

std::pair<std::string, fs::path> FindRepository(fs::path directory) {
    // linked worktreeとsubmoduleでは.gitがディレクトリへの参照ファイルになる。
    while (!directory.empty()) {
        auto git = directory / ".git";
        std::error_code error;
        if (fs::is_regular_file(git, error)) {
            const auto link = ReadLine(git);
            if (!link.starts_with("gitdir: ")) {
                return {};
            }
            try {
                git = directory / fs::path(std::u8string(link.begin() + 8, link.end()));
            } catch (const fs::filesystem_error&) {
                return {};
            }
        }
        const auto head = ReadLine(git / "HEAD");
        if (head.starts_with("ref: refs/heads/")) {
            return {head.substr(16), directory};
        }
        if (!head.empty()) {
            return {head.substr(0, 8), directory};
        }
        const auto parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    return {};
}

void RemoveLog(fs::path& log) {
    if (!log.empty()) {
        std::error_code error;
        fs::remove(log, error);
        log.clear();
    }
}

std::optional<Process> StartGit(const fs::path& root, const std::vector<std::wstring>& args, fs::path& log) {
    static std::atomic<unsigned> sequence{0};
    const auto git = TerminalBackend::GitExecutable();
    std::error_code error;
    const auto temp = fs::temp_directory_path(error);
    if (git.empty() || root.empty() || error) {
        return {};
    }
    log = temp / ("NexusGit-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++sequence) + ".log");
    auto process = Process::Start(git, args, root, true, log, true);
    if (!process) {
        RemoveLog(log);
        return {};
    }
    return std::move(*process);
}

std::wstring Wide(std::string_view value) {
    return fs::path(std::u8string(value.begin(), value.end())).native();
}
}

GitService::GitService(fs::path projectRoot) : directory_(std::move(projectRoot)) {
}

GitService::~GitService() {
    if (process_) {
        (void)process_->Terminate();
        process_.reset();
    }
    if (operation_) {
        (void)operation_->Terminate();
        operation_.reset();
    }
    RemoveLog(log_);
    RemoveLog(operationLog_);
}

void GitService::SetTerminalDirectory(const fs::path& directory) {
    if (directory_ != directory) {
        directory_ = directory;
        nextRefresh_ = {};
        status_ = {};
    }
}

const fs::path& GitService::TerminalDirectory() const {
    return directory_;
}

const GitService::Status& GitService::Changes(bool refresh) {
    const auto now = std::chrono::steady_clock::now();
    if (process_) {
        const auto exit = process_->Poll();
        if (exit && !*exit) {
            status_.loading = true;
            return status_;
        }
        process_.reset();
        if (directory_ == requestDirectory_ && statusGeneration_ == requestGeneration_) {
            status_ = {};
            status_.failed = !exit || **exit != 0;
            status_.ready = !status_.failed;
            if (!status_.failed) {
                // -zのバイト列は、空白・日本語・改行を含むファイル名でも区切りを失わない。
                std::ifstream input(log_, std::ios::binary);
                std::string record;
                while (std::getline(input, record, '\0') && !input.eof()) {
                    if (record.starts_with("## ")) {
                        const auto readCount = [&](std::string_view marker, int& count) {
                            const auto position = record.find(marker);
                            if (position != record.npos) {
                                std::from_chars(record.data() + position + marker.size(), record.data() + record.size(), count);
                            }
                        };
                        if (record.ends_with(']')) {
                            readCount("ahead ", status_.outgoing);
                            readCount("behind ", status_.incoming);
                        }
                        continue;
                    }
                    if (record.size() < 4) {
                        continue;
                    }
                    const auto state = record.substr(0, 2);
                    Change change{state, record.substr(3), {}};
                    if (state.find_first_of("RC") != state.npos) {
                        std::getline(input, change.previousPath, '\0');
                    }
                    status_.changes.push_back(std::move(change));
                    if (status_.changes.size() >= 1000) {
                        status_.truncated = input.peek() != EOF;
                        break;
                    }
                }
            }
        }
        RemoveLog(log_);
    }
    if (refresh || now >= nextRefresh_) {
        // Processはshellを介さず、起動後は次回描画で終了だけを確認する。
        nextRefresh_ = now + std::chrono::seconds(3);
        requestDirectory_ = directory_;
        requestGeneration_ = statusGeneration_;
        process_ = StartGit(RepositoryRoot(directory_),
            {L"--no-optional-locks", L"status", L"--porcelain=v1", L"--branch", L"--untracked-files=all", L"-z"}, log_);
        status_.failed = !process_;
        status_.loading = process_.has_value();
    }
    return status_;
}

bool GitService::Run(Action action, std::string_view value, std::string_view previousPath) {
    if (operation_) {
        return false;
    }
    std::vector<std::wstring> args;
    followup_.clear();
    try {
        const auto item = Wide(value);
        switch (action) {
        case Action::Stage: args = {L"--literal-pathspecs", L"add", L"-A", L"--", item}; break;
        case Action::Unstage: args = {L"--literal-pathspecs", L"reset", L"--", item}; break;
        case Action::StageAll: args = {L"add", L"-A"}; break;
        case Action::UnstageAll: args = {L"reset", L"--", L"."}; break;
        case Action::Commit: args = {L"commit", L"-m", item}; break;
        case Action::CommitAll:
            args = {L"add", L"-A"};
            followup_ = {L"commit", L"-m", item};
            break;
        case Action::Fetch: args = {L"fetch"}; break;
        case Action::Pull: args = {L"pull", L"--ff-only"}; break;
        case Action::Push: args = {L"push"}; break;
        case Action::Sync:
            args = {L"pull", L"--ff-only"};
            followup_ = {L"push"};
            break;
        case Action::Diff: args = {L"--literal-pathspecs", L"diff", L"--no-ext-diff", L"--no-textconv", L"--", item}; break;
        case Action::StagedDiff: args = {L"--literal-pathspecs", L"diff", L"--cached", L"--no-ext-diff", L"--no-textconv", L"--", item}; break;
        case Action::UntrackedDiff: args = {L"diff", L"--no-index", L"--no-ext-diff", L"--", L"/dev/null", item}; break;
        case Action::ListBranches: args = {L"for-each-ref", L"--format=%(refname:short)", L"refs/heads"}; break;
        case Action::SwitchBranch: args = {L"switch", L"--no-guess", L"--", item}; break;
        case Action::CreateBranch: args = {L"switch", L"-c", item}; break;
        case Action::ListStashes: args = {L"stash", L"list", L"--format=%gd%x09%gs"}; break;
        case Action::Stash:
        case Action::StashWithUntracked:
            args = {L"stash", L"push"};
            if (action == Action::StashWithUntracked) {
                args.push_back(L"--include-untracked");
            }
            if (!item.empty()) {
                args.insert(args.end(), {L"-m", item});
            }
            break;
        case Action::ApplyStash:
        case Action::PopStash: {
            constexpr std::wstring_view prefix = L"stash@{";
            if (!item.starts_with(prefix) || !item.ends_with(L'}') || item.size() <= prefix.size() + 1 ||
                item.find_first_not_of(L"0123456789", prefix.size()) != item.size() - 1) {
                result_ = {false, true, {}, RepositoryRoot(directory_)};
                return false;
            }
            args = {L"stash", action == Action::ApplyStash ? L"apply" : L"pop", L"--index", L"--", item};
            break;
        }
        case Action::Discard: args = {L"--literal-pathspecs", L"restore", L"--worktree", L"--", item}; break;
        }
        if (!previousPath.empty() && (action == Action::Unstage || action == Action::StagedDiff)) {
            args.push_back(Wide(previousPath));
        }
    } catch (const fs::filesystem_error&) {
        result_ = {false, true, {}, RepositoryRoot(directory_)};
        return false;
    }
    operationRoot_ = RepositoryRoot(directory_);
    operation_ = StartGit(operationRoot_, args, operationLog_);
    result_ = {operation_.has_value(), !operation_, {}, operationRoot_};
    action_ = action;
    return operation_.has_value();
}

void GitService::ReadOperation() {
    // 差分やエラーは表示用に上限付きで取り込む。Git本体は別プロセスで最後まで実行する。
    std::ifstream input(operationLog_, std::ios::binary);
    std::string output(256 * 1024, '\0');
    input.read(output.data(), static_cast<std::streamsize>(output.size()));
    output.resize(static_cast<size_t>(input.gcount()));
    // 上限と同じ長さの出力は省略扱いにしない。
    result_.truncated |= input.peek() != std::char_traits<char>::eof();
    result_.output += output;
}

const GitService::ResultView& GitService::Operation() {
    if (!operation_) {
        return result_;
    }
    const auto code = operation_->Poll();
    if (code && !*code) {
        return result_;
    }
    ReadOperation();
    operation_.reset();
    RemoveLog(operationLog_);
    result_.failed = !code || (**code != 0 && !(action_ == Action::UntrackedDiff && **code == 1));
    if (!result_.failed && !followup_.empty()) {
        operation_ = StartGit(operationRoot_, followup_, operationLog_);
        result_.failed = !operation_;
    }
    followup_.clear();
    result_.busy = operation_.has_value();
    if (!result_.busy) {
        nextRefresh_ = {};
        // 実行前のstatusが後から到着しても、次のコミットの選択には使わない。
        if (action_ != Action::Diff && action_ != Action::StagedDiff && action_ != Action::UntrackedDiff &&
            action_ != Action::ListBranches && action_ != Action::ListStashes) {
            ++statusGeneration_;
            status_.ready = false;
        }
        if (action_ == Action::SwitchBranch || action_ == Action::CreateBranch || action_ == Action::Pull || action_ == Action::Sync) {
            entries_.clear();
        }
    }
    return result_;
}

const std::string& GitService::Branch(const fs::path& directory) {
    return Lookup(directory).branch;
}

const fs::path& GitService::RepositoryRoot(const fs::path& directory) {
    return Lookup(directory).root;
}

const GitService::Entry& GitService::Lookup(const fs::path& directory) {
    if (entries_.size() >= 64 && !entries_.contains(directory)) {
        entries_.clear();
    }
    auto& entry = entries_[directory];
    const auto now = std::chrono::steady_clock::now();
    if (entry.checked.time_since_epoch().count() == 0 ||
        now - entry.checked >= std::chrono::seconds(2)) {
        auto [branch, root] = FindRepository(directory);
        entry.branch = std::move(branch);
        entry.root = std::move(root);
        entry.checked = now;
    }
    return entry;
}
}
