#pragma once
#include "Foundation/Error/Result.h"
#include <filesystem>
#include <cstdint>
#include <memory>
#include <vector>

namespace NexusEngine {
enum class DirectoryChangeAction : uint8_t { Unknown, Added, Removed, Modified, RenamedOld, RenamedNew };
struct DirectoryChanges {
    std::vector<std::filesystem::path> paths;
    bool overflow = false;
    // Parallel to paths. Preserve the existing paths/overflow API for icon watchers.
    std::vector<DirectoryChangeAction> actions;
};
/*-----------------------------------------------------------------------------------------
 * DirectoryChangeWatcher
 * - OSの非同期変更通知を保持し、所有Threadから非blockingで完了分だけを取り出す
 * - 再帰走査や監視Threadを作らず、Win32 handleとOVERLAPPEDをUIへ公開しない
 *---------------------------------------------------------------------------------------*/
class DirectoryChangeWatcher final {
  public:
    DirectoryChangeWatcher();
    ~DirectoryChangeWatcher();
    DirectoryChangeWatcher(const DirectoryChangeWatcher &) = delete;
    DirectoryChangeWatcher &operator=(const DirectoryChangeWatcher &) = delete;
    Result<void> Start(const std::filesystem::path &root, bool recursive = true);
    void Stop() noexcept;
    Result<DirectoryChanges> Poll();
    bool Active() const noexcept;
    size_t CompletionCount() const noexcept;

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace NexusEngine
