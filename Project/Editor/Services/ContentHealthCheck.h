#pragma once
#include "ContentDependencyGraph.h"
#include <array>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace NexusEngine {
class ContentBrowserServices;

enum class ContentHealthKind : size_t {
    MissingReferenceCandidate, AssetValidation, RecentImportError, CoverageWarning, UnusedCandidate, Count
};

struct ContentHealthIssue {
    ContentHealthKind kind = ContentHealthKind::CoverageWarning;
    std::filesystem::path file, root; //< missingの場合も参照元の実ファイル
    std::string detail, identity;
    std::filesystem::file_time_type modified{};
    uintmax_t bytes = 0;
    bool revealable = false;
};

struct ContentHealthReport {
    std::vector<ContentHealthIssue> issues;
    std::array<size_t, static_cast<size_t>(ContentHealthKind::Count)> counts{};
    size_t indexedFiles = 0, unparsedFiles = 0, unsupportedValidation = 0;
    size_t readOnlyRoots = 0, omittedRows = 0;
};

/*-----------------------------------------------------------------------------------------
 * ContentHealthCheck
 * - 明示要求時だけ、既存DependencyGraphの読取snapshotを取得しworkerで検査する。
 * - 共有GraphをUI側から借用するが保持しない。取消時は他Panelの依存要求を止めない。
 * - 書込み、削除、Asset ID発行、GPU importは担当しない。結果は候補としてのみ提示する。
 *---------------------------------------------------------------------------------------*/
class ContentHealthCheck final {
public:
    enum class State { Idle, Indexing, Checking, Ready, Cancelled, Failed };
    ContentHealthCheck() = default;
    ~ContentHealthCheck();
    bool Start(ContentBrowserServices& services, std::string recentImportError);
    void Poll(ContentBrowserServices& services);
    void Cancel();
    State Status() const;
    bool Busy() const;
    bool Stale(const ContentBrowserServices& services) const;
    const ContentHealthReport& Report() const;
    const std::string& ErrorText() const;
    /** \brief 現在のスナップショットとfile identity/mtimeを再検証した時だけ既存Reveal要求を発行。 */
    bool Reveal(ContentBrowserServices& services, size_t issueIndex) const;
private:
    struct RootStamp {
        std::string id;
        std::filesystem::path path;
        bool readOnly = false;
        size_t revision = 0;
        bool operator==(const RootStamp&) const = default;
    };
    static std::vector<RootStamp> CaptureRoots(const ContentBrowserServices& services);
    bool RootsChanged(const ContentBrowserServices& services) const;
    void Fail(std::string error);
    std::vector<RootStamp> roots_;
    size_t fileRevision_ = 0, graphRevision_ = 0;
    bool retryGraph_ = false;
    State state_ = State::Idle;
    std::string importError_, error_;
    ContentHealthReport report_;
    std::future<Result<ContentHealthReport>> task_;
    std::stop_source cancellation_;
};
}
