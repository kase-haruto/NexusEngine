#pragma once
#include "Platform/Process/Process.h"
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace NexusEngine {
/// 作業ディレクトリごとに共有できるGit参照情報。呼出し頻度とディスク読取り頻度を分離する。
class GitService final {
public:
    struct Change {
        std::string state, path, previousPath;
    };
    struct Status {
        std::vector<Change> changes;
        bool loading = false;
        bool failed = false;
        bool truncated = false;
        bool ready = false;
        int outgoing = 0, incoming = 0;
    };
    explicit GitService(std::filesystem::path projectRoot);
    ~GitService();
    const std::string& Branch(const std::filesystem::path& directory);
    const std::filesystem::path& RepositoryRoot(const std::filesystem::path& directory);
    void SetTerminalDirectory(const std::filesystem::path& directory);
    const std::filesystem::path& TerminalDirectory() const;
    const Status& Changes(bool refresh);
    enum class Action {
        Stage, Unstage, StageAll, UnstageAll, Commit, CommitAll, Fetch, Pull, Push, Sync,
        Diff, StagedDiff, UntrackedDiff, ListBranches, SwitchBranch, CreateBranch, Discard,
        ListStashes, Stash, StashWithUntracked, ApplyStash, PopStash
    };
    struct ResultView {
        bool busy = false;
        bool failed = false;
        std::string output;
        std::filesystem::path repository;
        bool truncated = false;
    };
    bool Run(Action action, std::string_view value = {}, std::string_view previousPath = {});
    const ResultView& Operation();
private:
    struct Entry {
        std::chrono::steady_clock::time_point checked;
        std::string branch;
        std::filesystem::path root;
    };
    const Entry& Lookup(const std::filesystem::path& directory);
    std::map<std::filesystem::path, Entry> entries_;
    std::filesystem::path directory_, requestDirectory_, log_;
    std::optional<Process> process_;
    std::chrono::steady_clock::time_point nextRefresh_;
    Status status_;
    unsigned statusGeneration_ = 0, requestGeneration_ = 0;
    void ReadOperation();
    std::filesystem::path operationRoot_, operationLog_;
    std::optional<Process> operation_;
    std::vector<std::wstring> followup_;
    ResultView result_;
    Action action_ = Action::Fetch;
};
}
