#include "ContentHealthCheck.h"
#include "ContentBrowserServices.h"
#include "ContentMetadata.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include <algorithm>
#include <cctype>
#include <cwchar>
#include <set>

namespace NexusEngine {
namespace {
using Kind = ContentHealthKind;
constexpr size_t MaxRows = 20000;

bool SamePathLexically(const std::filesystem::path& first, const std::filesystem::path& second) {
    // Windowsの同一ファイル名を、参照表記の大小文字だけで別Assetとしない。
    return _wcsicmp(first.c_str(), second.c_str()) == 0;
}

const ContentGraphRoot* OwningRoot(const std::filesystem::path& file, const std::vector<ContentGraphRoot>& roots) {
    const ContentGraphRoot* owner = nullptr;
    for (const auto& root : roots) {
        const auto relative = file.lexically_relative(root.path);
        if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
            continue;
        }
        if (!owner || root.path.native().size() > owner->path.native().size() ||
            (root.path == owner->path && owner->readOnly && !root.readOnly)) {
            owner = &root;
        }
    }
    return owner;
}

bool UnusedCandidateType(std::string_view type) {
    // Level・Source・設定・未知形式は入口になり得るため、依存表の逆参照だけで候補にしない。
    return type == "Model" || type == "Texture" || type == "Material" || type == "MaterialTemplate" ||
        type == "MaterialFunction" || type == "PbrTextureSet" || type == "Prefab" || type == "Animation" ||
        type == "Animator" || type == "Timeline" || type == "Curve" || type == "Audio" ||
        type == "InputAction" || type == "InputContext";
}

bool CanCheckTextureHeader(const std::filesystem::path& file) {
    auto extension = AssetCatalog::Utf8(file.extension());
    std::ranges::transform(extension, extension.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    // HDRなどWICで検査できない形式を、壊れたTextureと誤判定しない。
    // 既存DDS Readerは小文字の.ddsを認識するため、大文字拡張子も未検査とする。
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
        extension == ".bmp" || extension == ".tif" || extension == ".tiff" || file.extension() == L".dds";
}

void AddIssue(ContentHealthReport& report, Kind kind, const std::string& detail,
    const std::filesystem::path& file = {}, const std::filesystem::path& root = {}) {
    ++report.counts[static_cast<size_t>(kind)];
    if (report.issues.size() >= MaxRows) {
        ++report.omittedRows;
        return;
    }
    ContentHealthIssue issue;
    issue.kind = kind;
    issue.file = file;
    issue.root = root;
    issue.detail = detail;
    // 結果表示中にファイルが交換・移動された時に別ファイルへRevealしない。
    // stampは検査workerのみで取得し、描画中に全ファイルをstatしない。
    if (!file.empty() && !root.empty()) {
        std::error_code error;
        if (std::filesystem::is_regular_file(file, error) && !error) {
            issue.modified = std::filesystem::last_write_time(file, error);
            if (!error) {
                issue.bytes = std::filesystem::file_size(file, error);
                if (!error) {
                    try {
                        issue.identity = ReadAssetIdentity(root, file);
                        issue.revealable = true;
                    } catch (const std::exception&) {
                        // 読取権限等の問題はこの行のRevealだけを無効にする。
                        issue.revealable = false;
                    }
                }
            }
        }
    }
    report.issues.push_back(std::move(issue));
}

Result<ContentHealthReport> CollectHealth(std::shared_ptr<const ContentGraphSnapshot> graph,
    std::vector<ContentGraphRoot> roots, const std::string& importError, std::stop_token stop) {
    ContentHealthReport report;
    report.readOnlyRoots = static_cast<size_t>(std::ranges::count_if(roots, [](const auto& root) {
        return root.readOnly;
    }));
    if (!importError.empty()) {
        AddIssue(report, Kind::RecentImportError, importError);
    }
    for (const auto& warning : graph->warnings) {
        if (stop.stop_requested()) {
            return std::unexpected(Error(ErrorCategory::Resource, 299, "Asset health check cancelled."));
        }
        // 既存graphが提供する警告にはroot全体の未走査も含み、件数をfile数と断定しない。
        AddIssue(report, Kind::CoverageWarning, warning);
    }

    std::set<std::filesystem::path, decltype([](const auto& a, const auto& b) {
        return _wcsicmp(a.c_str(), b.c_str()) < 0;
    })> referenced;
    for (const auto& [resolved, sources] : graph->references) {
        if (stop.stop_requested()) {
            return std::unexpected(Error(ErrorCategory::Resource, 299, "Asset health check cancelled."));
        }
        if (std::ranges::any_of(sources, [&](const auto& source) {
            return !SamePathLexically(source, resolved);
        })) {
            referenced.insert(resolved);
        }
    }

    ContentItemRegistry registry;
    // 先に警告・検査エラーを収集し、上限がある時に未使用候補で埋めない。
    for (const auto& [file, metadata] : graph->files) {
        if (stop.stop_requested()) {
            return std::unexpected(Error(ErrorCategory::Resource, 299, "Asset health check cancelled."));
        }
        const auto* root = OwningRoot(file, roots);
        if (!root || root->readOnly) {
            continue;
        }
        ++report.indexedFiles;
        const auto type = registry.Classify(file, false).id;
        const auto extension = file.extension();
        if (!metadata.error.empty()) {
            ++report.unparsedFiles;
            AddIssue(report, Kind::AssetValidation, metadata.error, file, root->path);
        } else if (type == "Unknown" || extension == L".nxlevel") {
            // 依存Readerが扱わない未知形式・拡張子は未解析として表示する。
            ++report.unparsedFiles;
        }
        for (const auto& dependency : metadata.dependencies) {
            if (dependency.missing) {
                // JSON/引用文字列から抽出した依存はheuristicを含むので確定エラーとしない。
                AddIssue(report, Kind::MissingReferenceCandidate, dependency.reference, file, root->path);
            }
        }

        if (type == "Texture") {
            if (!CanCheckTextureHeader(file)) {
                ++report.unsupportedValidation;
                continue;
            }
            auto checked = ContentMetadataProvider::Read(file, root->path, true, stop);
            if (!checked) {
                ++report.unparsedFiles;
                AddIssue(report, Kind::AssetValidation, checked.error().GetMessageText(), file, root->path);
            } else if (!checked->error.empty()) {
                ++report.unparsedFiles;
                AddIssue(report, Kind::AssetValidation, checked->error, file, root->path);
            }
        } else if (type == "Audio" || type == "Unknown" || extension == L".nxlevel") {
            ++report.unsupportedValidation;
        }
    }
    for (const auto& [file, metadata] : graph->files) {
        if (stop.stop_requested()) {
            return std::unexpected(Error(ErrorCategory::Resource, 299, "Asset health check cancelled."));
        }
        const auto* root = OwningRoot(file, roots);
        if (!root || root->readOnly || root->id != "Content" || !metadata.error.empty() ||
            !UnusedCandidateType(registry.Classify(file, false).id) || referenced.contains(file)) {
            continue;
        }
        AddIssue(report, Kind::UnusedCandidate, {}, file, root->path);
    }
    return report;
}
}

ContentHealthCheck::~ContentHealthCheck() {
    cancellation_.request_stop();
    if (task_.valid()) {
        task_.wait();
    }
}

std::vector<ContentHealthCheck::RootStamp> ContentHealthCheck::CaptureRoots(const ContentBrowserServices& services) {
    std::vector<RootStamp> stamps;
    stamps.reserve(services.roots.size());
    for (const auto& root : services.roots) {
        stamps.push_back({root.id, root.catalog->Root(), root.readOnly, root.catalog->Revision()});
    }
    return stamps;
}

bool ContentHealthCheck::RootsChanged(const ContentBrowserServices& services) const {
    if (*services.fileRevision != fileRevision_ || services.roots.size() != roots_.size()) {
        return true;
    }
    // idle描画の古さ判定ではコピーやfilesystem I/Oを行わない。
    for (size_t index = 0; index < roots_.size(); ++index) {
        const auto& current = services.roots[index];
        const auto& stamp = roots_[index];
        if (current.id != stamp.id || current.catalog->Root() != stamp.path ||
            current.readOnly != stamp.readOnly || current.catalog->Revision() != stamp.revision) {
            return true;
        }
    }
    return false;
}

bool ContentHealthCheck::Start(ContentBrowserServices& services, std::string recentImportError) {
    Poll(services);
    if (Busy()) {
        return false;
    }
    roots_ = CaptureRoots(services);
    fileRevision_ = *services.fileRevision;
    graphRevision_ = services.dependencies.Revision();
    importError_ = std::move(recentImportError);
    report_ = {};
    error_.clear();
    state_ = State::Indexing;
    // 明示Startでfreshな依存indexを要求。別Panelが正常なindexを構築中なら同じ結果を使う。
    retryGraph_ = services.dependencies.Busy() && services.dependencies.Dirty();
    if (!services.dependencies.Busy()) {
        services.dependencies.Invalidate();
        services.dependencies.Request(services.GraphRoots());
    }
    return true;
}

void ContentHealthCheck::Fail(std::string error) {
    cancellation_.request_stop();
    error_ = std::move(error);
    report_ = {};
    state_ = State::Failed;
}

void ContentHealthCheck::Poll(ContentBrowserServices& services) {
    if (task_.valid() && task_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto result = task_.get();
            if (state_ == State::Checking) {
                if (!result) {
                    Fail(result.error().GetMessageText());
                } else if (RootsChanged(services) || services.dependencies.Dirty() ||
                    graphRevision_ != services.dependencies.Revision()) {
                    Fail("Asset roots or dependency index changed during the check. Run it again.");
                } else {
                    report_ = std::move(*result);
                    state_ = State::Ready;
                }
            }
        } catch (const std::exception& failure) {
            if (state_ == State::Checking) {
                Fail(failure.what());
            }
        }
    }
    if (state_ != State::Indexing && state_ != State::Checking) {
        return;
    }
    if (RootsChanged(services)) {
        Fail("Asset roots changed during the check. Run it again.");
        return;
    }
    if (state_ == State::Checking) {
        if (services.dependencies.Dirty() || graphRevision_ != services.dependencies.Revision()) {
            Fail("Dependency index changed during the check. Run it again.");
        }
        return;
    }
    services.dependencies.Poll();
    if (services.dependencies.Busy()) {
        return;
    }
    if (retryGraph_ && services.dependencies.Dirty()) {
        retryGraph_ = false;
        graphRevision_ = services.dependencies.Revision();
        services.dependencies.Request(services.GraphRoots());
        return;
    }
    if (services.dependencies.Dirty() || graphRevision_ == services.dependencies.Revision()) {
        Fail(services.dependencies.ErrorText().empty() ? "Dependency index unavailable; run the check again." :
            services.dependencies.ErrorText());
        return;
    }
    graphRevision_ = services.dependencies.Revision();
    cancellation_ = std::stop_source{};
    // workerに渡すのは不変snapshotと値だけ。Workspace/ImGuiの参照を保持しない。
    auto snapshot = services.dependencies.Snapshot();
    auto roots = services.GraphRoots();
    auto importError = importError_;
    auto stop = cancellation_.get_token();
    try {
        task_ = std::async(std::launch::async,
            [snapshot = std::move(snapshot), roots = std::move(roots), importError = std::move(importError), stop] {
                return CollectHealth(snapshot, roots, importError, stop);
            });
        state_ = State::Checking;
    } catch (const std::exception& failure) {
        Fail(failure.what());
    }
}

void ContentHealthCheck::Cancel() {
    cancellation_.request_stop();
    // 共有Graphは依存Inspector等でも使用するため、Health側だけ取消。
    state_ = State::Cancelled;
    report_ = {};
    error_.clear();
}

ContentHealthCheck::State ContentHealthCheck::Status() const {
    return state_;
}

bool ContentHealthCheck::Busy() const {
    return state_ == State::Indexing || state_ == State::Checking || task_.valid();
}

bool ContentHealthCheck::Stale(const ContentBrowserServices& services) const {
    return state_ == State::Ready &&
        (RootsChanged(services) || services.dependencies.Dirty() || graphRevision_ != services.dependencies.Revision());
}

const ContentHealthReport& ContentHealthCheck::Report() const {
    return report_;
}

const std::string& ContentHealthCheck::ErrorText() const {
    return error_;
}

bool ContentHealthCheck::Reveal(ContentBrowserServices& services, size_t issueIndex) const {
    if (state_ != State::Ready || Stale(services) || issueIndex >= report_.issues.size()) {
        return false;
    }
    const auto& issue = report_.issues[issueIndex];
    if (!issue.revealable) {
        return false;
    }
    const auto owner = services.RootFor(issue.file);
    if (!owner || services.roots[*owner].readOnly || services.roots[*owner].catalog->Root() != issue.root) {
        return false;
    }
    // 取消・移動・置換を検査する。既存IDを読むだけでGUIDは発行しない。
    try {
        const auto target = ResolveFileWithinRoot(issue.root, AssetCatalog::Utf8(issue.file.lexically_relative(issue.root)));
        std::error_code error;
        if (!target || !SamePathLexically(*target, issue.file) || !std::filesystem::is_regular_file(*target, error) || error ||
            std::filesystem::last_write_time(*target, error) != issue.modified || error ||
            std::filesystem::file_size(*target, error) != issue.bytes || error ||
            ReadAssetIdentity(issue.root, *target) != issue.identity) {
            return false;
        }
        services.revealAsset = *target;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}
}
