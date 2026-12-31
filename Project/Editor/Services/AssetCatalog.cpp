#include "AssetCatalog.h"
#include <algorithm>
#include <cctype>
#include <string_view>
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
namespace {
const char* SourceActionName(DirectoryChangeAction action) {
    switch (action) {
    case DirectoryChangeAction::Added:
        return "Added";
    case DirectoryChangeAction::Removed:
        return "Removed";
    case DirectoryChangeAction::Modified:
        return "Modified";
    case DirectoryChangeAction::RenamedOld:
        return "RenamedOld";
    case DirectoryChangeAction::RenamedNew:
        return "RenamedNew";
    default:
        return "Unknown";
    }
}
}

AssetCatalog::AssetCatalog(std::filesystem::path root, bool readOnly) : readOnly_(readOnly) {
    std::error_code error;
    root_ = std::filesystem::weakly_canonical(root, error);
    if (error)
        root_ = std::move(root);
    current_ = root_;
}
bool AssetCatalog::ReadOnly() const noexcept {
    return readOnly_;
}
std::string AssetCatalog::Utf8(const std::filesystem::path &path) {
    auto value = path.u8string();
    return {reinterpret_cast<const char *>(value.data()), value.size()};
}
Result<std::string> AssetCatalog::StableReference(const std::filesystem::path &file) const {
    if (readOnly_) {
        auto id = ReadAssetIdentity(root_, file);
        if (id.empty()) {
            return std::unexpected(Error(ErrorCategory::Resource, 297, "Read-only asset has no published identity."));
        }
        return id;
    }
    return EnsureAssetIdentity(root_, file);
}
Result<void> AssetCatalog::Rename(const std::filesystem::path &source, const std::filesystem::path &destination) {
    if (readOnly_) {
        return std::unexpected(Error(ErrorCategory::Resource, 297, "Cannot rename an asset in a read-only Content root."));
    }
    auto renamed = RenameAssetWithIdentity(root_, source, destination);
    if (renamed) {
        cache_.clear();
        ++revision_;
        MarkSourceChanged("Rename " + Utf8(source.lexically_relative(root_)) + " -> " +
            Utf8(destination.lexically_relative(root_)));
    }
    return renamed;
}
bool AssetCatalog::Contains(const std::filesystem::path &path) const {
    auto relative = path.lexically_relative(root_);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}
bool AssetCatalog::Navigate(const std::filesystem::path &path) {
    std::error_code error;
    auto resolved = std::filesystem::weakly_canonical(path, error);
    if (error || !Contains(resolved) || !std::filesystem::is_directory(resolved, error) || error)
        return false;
    current_ = std::move(resolved);
    return true;
}
std::vector<AssetEntry> AssetCatalog::List(const std::filesystem::path &path) const {
    std::vector<AssetEntry> result;
    std::error_code error;
    auto resolved = std::filesystem::weakly_canonical(path, error);
    if (error || !Contains(resolved))
        return result;
    std::filesystem::directory_iterator iterator(resolved, std::filesystem::directory_options::skip_permission_denied,
                                                 error),
        end;
    for (; !error && iterator != end; iterator.increment(error)) {
        if (iterator->path().filename() == ".gitkeep" || iterator->path().filename() == ".gitignore" ||
            iterator->path().filename() == ".nexus-trash")
            continue;
        auto canonical = std::filesystem::weakly_canonical(iterator->path(), error);
        if (error || !Contains(canonical)) {
            error.clear();
            continue;
        }
        bool directory = iterator->is_directory(error);
        if (error) {
            error.clear();
            continue;
        }
        std::string extension = Utf8(canonical.extension());
        auto filename = Utf8(canonical.filename());
        const auto lower = [](unsigned char value) {
            return static_cast<char>(std::tolower(value));
        };
        std::ranges::transform(extension, extension.begin(), lower);
        std::ranges::transform(filename, filename.begin(), lower);
        if (extension == ".nxmeta" || extension == ".nximport" || filename == ".nexusassets.json") {
            continue;
        }
        const auto &type = types_.Classify(canonical, directory);
        AssetEntry entry{canonical, Utf8(iterator->path().filename()), type.labelKey, directory};
        if (!directory) {
            entry.bytes = iterator->file_size(error);
            if (error) {
                entry.bytes = 0;
                error.clear();
            }
        }
        entry.modified = iterator->last_write_time(error);
        if (error) {
            error.clear();
        }
        result.push_back(std::move(entry));
        // フォルダー単位のスナップショットで保持する件数を制限する。
        if (result.size() >= 65536) {
            break;
        }
    }
    std::ranges::sort(result, [](const auto &a, const auto &b) {
        return a.directory != b.directory ? a.directory : a.name < b.name;
    });
    return result;
}
std::shared_ptr<const std::vector<AssetEntry>> AssetCatalog::Snapshot(const std::filesystem::path &path) const {
    PollChanges();
    // 型の登録変更は明示的な変更通知として扱う。時間やidle frameでは列挙しない。
    if (typeGeneration_ != types_.Generation()) {
        typeGeneration_ = types_.Generation();
        cache_.clear();
        ++revision_;
    }
    // カタログに固定した絶対ルートの一覧は、変更通知で無効になるまで同じスナップショットを返す。
    // 子フォルダと別名は、各パスの辿るシンボリックリンクを解決してから照合する。
    if (path == root_ && path.is_absolute()) {
        if (const auto found = cache_.find(path); found != cache_.end()) {
            return found->second;
        }
    }
    std::error_code error;
    const auto key = std::filesystem::weakly_canonical(path, error);
    if (error) {
        return std::make_shared<const std::vector<AssetEntry>>();
    }
    if (const auto found = cache_.find(key); found != cache_.end()) {
        return found->second;
    }
    // 閲覧だけでcacheを期限切れにしない。変更はRefresh / 作成 / 移動から通知する。
    ++scanCount_;
    const auto started = std::chrono::steady_clock::now();
    auto entries = std::make_shared<const std::vector<AssetEntry>>(List(path));
    if (autoInvalidated_.erase(key) > 0 && automatic_) {
        const auto elapsed = std::chrono::steady_clock::now() - started;
        slowAutomaticScans_ = elapsed > std::chrono::milliseconds(16) ? slowAutomaticScans_ + 1 : 0;
        if (slowAutomaticScans_ >= 3) {
            watcher_.Stop();
            automatic_ = false;
            // The paused watcher could have left unobserved notifications. Preserve
            // the same conservative source-invalidated policy as overflow/failure.
            ++revision_;
            MarkSourceChanged("Watcher paused: slow folder scans");
            watchStatus_ =
                "Automatic refresh paused: three folder refreshes exceeded the 16 ms UI budget. Use Refresh.";
        }
    }
    cache_[key] = entries;
    return entries;
}
void AssetCatalog::Refresh() {
    autoInvalidated_.clear();
    cache_.clear();
    ++revision_;
    // Explicit Refresh can be used when monitoring is disabled or missed a change.
    MarkSourceChanged("Explicit catalog refresh");
}
size_t AssetCatalog::ScanCount() const noexcept {
    return scanCount_;
}
ContentItemRegistry &AssetCatalog::Types() {
    return types_;
}
const ContentItemRegistry &AssetCatalog::Types() const {
    return types_;
}
void AssetCatalog::SetAutomaticRefresh(bool enabled) {
    const bool wasAutomatic = automatic_;
    watcher_.Stop();
    automatic_ = false;
    watchStatus_.clear();
    changedFolders_.clear();
    pendingSourceCause_.clear();
    autoInvalidated_.clear();
    slowAutomaticScans_ = 0;
    overflow_ = false;
    changesAt_ = {};
    lastWatchPoll_ = {};
    watchEvents_ = watchOverflows_ = 0;
    if (enabled) {
        const auto started = watcher_.Start(root_);
        if (started) {
            automatic_ = true;
            watchWindow_ = std::chrono::steady_clock::now();
            // 停止中の変更も、有効化という明示操作で一度取り込む。
            Refresh();
            sourceRevisionCause_ = "Watcher enabled or restarted";
        } else {
            watchStatus_ = started.error().GetMessageText();
            if (wasAutomatic) {
                ++revision_;
                MarkSourceChanged("Watcher restart failed");
            }
        }
    } else if (wasAutomatic) {
        // Stopping the watcher may discard pending notifications. A one-time
        // unknown-source revision makes existing previews require manual Refresh.
        ++revision_;
        MarkSourceChanged("Watcher stopped");
    }
}
bool AssetCatalog::AutomaticRefresh() const noexcept {
    return automatic_;
}
size_t AssetCatalog::Revision() const noexcept {
    return revision_;
}

size_t AssetCatalog::SourceRevision() const noexcept {
    return sourceRevision_;
}

const std::string& AssetCatalog::SourceRevisionCause() const noexcept {
    return sourceRevisionCause_;
}

void AssetCatalog::MarkSourceChanged(std::string cause) const {
    ++sourceRevision_;
    sourceRevisionCause_ = std::move(cause);
}

bool AssetCatalog::IsInternalAtomicTemporary(const std::filesystem::path& path) {
    // WriteFileAtomically reserves exactly .nexus-<UUID>.tmp. Ignore the staging
    // event, but never ignore the final rename target (actual material/texture).
    const auto name = path.filename().wstring();
    constexpr std::wstring_view prefix = L".nexus-", suffix = L".tmp";
    if (name.size() != prefix.size() + 36 + suffix.size() ||
        !name.starts_with(prefix) || !name.ends_with(suffix)) {
        return false;
    }
    const auto id = std::wstring_view(name).substr(prefix.size(), 36);
    for (size_t index = 0; index < id.size(); ++index) {
        const auto ch = id[index];
        const bool hyphen = index == 8 || index == 13 || index == 18 || index == 23;
        const bool hex = (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') ||
            (ch >= L'A' && ch <= L'F');
        if (hyphen ? ch != L'-' : !hex) {
            return false;
        }
    }
    return true;
}
const std::string &AssetCatalog::WatchStatus() const noexcept {
    return watchStatus_;
}
void AssetCatalog::PollChanges() const {
    if (!automatic_) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - lastWatchPoll_ < std::chrono::milliseconds(8)) {
        return;
    }
    lastWatchPoll_ = now;
    const auto changed = watcher_.Poll();
    if (!changed) {
        watchStatus_ = changed.error().GetMessageText();
        automatic_ = false;
        // A stopped watcher may have missed source changes. Require a refresh
        // before reusing a captured material; don't report the old source as current.
        ++revision_;
        MarkSourceChanged("Watcher error: " + watchStatus_);
        return;
    }
    if (now - watchWindow_ > std::chrono::seconds(1)) {
        watchWindow_ = now;
        watchEvents_ = 0;
        watchOverflows_ = 0;
    }
    for (size_t index = 0; index < changed->paths.size(); ++index) {
        const auto& path = changed->paths[index];
        const auto action = index < changed->actions.size() ? changed->actions[index] : DirectoryChangeAction::Unknown;
        const auto relative = path.lexically_relative(root_);
        bool ignored = false;
        for (const auto &part : relative) {
            if (part == ".git" || part == ".vs" || part == "Build" || part == "Generated" || part == "obj" ||
                part == "bin" || part == ".nexus-trash") {
                ignored = true;
                break;
            }
        }
        if (ignored || (path.extension() == ".nxmeta" || path.extension() == ".nximport") ||
            path.filename() == ".nexusassets.json" || IsInternalAtomicTemporary(path)) {
            continue;
        }
        // NTFS emits a Modified event for the containing directory when an
        // ignored metadata sidecar is created. A directory timestamp alone
        // is not proof of source changes. All actual file/name/remove/unknown
        // events and overflow remain conservative.
        if (action == DirectoryChangeAction::Modified) {
            std::error_code error;
            if (std::filesystem::is_directory(path, error) && !error) {
                continue;
            }
        }
        if (pendingSourceCause_.empty()) {
            pendingSourceCause_ = std::string(SourceActionName(action)) + " " + Utf8(relative);
        }
        changedFolders_.insert(path.parent_path());
        if (changesAt_ == std::chrono::steady_clock::time_point{}) {
            changesAt_ = now;
        }
        ++watchEvents_;
    }
    overflow_ |= changed->overflow;
    if (changed->overflow) {
        ++watchOverflows_;
    }
    if (changed->overflow && changesAt_ == std::chrono::steady_clock::time_point{}) {
        changesAt_ = now;
    }
    // 大量のビルド出力などで通知が飽和したら、全走査へfallbackせず監視を止める。
    if (watchOverflows_ > 8 || watchEvents_ > 5000 || changedFolders_.size() > 1024) {
        watcher_.Stop();
        automatic_ = false;
        watchStatus_ =
            "Automatic refresh paused: event budget exceeded. Use Refresh or re-enable after the external operation.";
        changedFolders_.clear();
        pendingSourceCause_.clear();
        ++revision_;
        MarkSourceChanged("Watcher event budget exceeded");
        return;
    }
    if (changesAt_ == std::chrono::steady_clock::time_point{} || now - changesAt_ < std::chrono::milliseconds(250)) {
        return;
    }
    if (overflow_) {
        for (const auto &[key, snapshot] : cache_) {
            static_cast<void>(snapshot);
            autoInvalidated_.insert(key);
        }
        cache_.clear();
    } else {
        for (auto entry = cache_.begin(); entry != cache_.end();) {
            const bool affected = std::ranges::any_of(changedFolders_, [&](const auto &folder) {
                const auto relative = entry->first.lexically_relative(folder);
                return entry->first == folder ||
                       (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..");
            });
            if (affected) {
                autoInvalidated_.insert(entry->first);
                entry = cache_.erase(entry);
            } else {
                ++entry;
            }
        }
    }
    ++revision_;
    std::string cause = overflow_ ? "Watcher overflow" :
        pendingSourceCause_.empty() ? "Unknown source event" : std::move(pendingSourceCause_);
    MarkSourceChanged(std::move(cause));
    pendingSourceCause_.clear();
    changedFolders_.clear();
    overflow_ = false;
    changesAt_ = {};
}

} // namespace NexusEngine
