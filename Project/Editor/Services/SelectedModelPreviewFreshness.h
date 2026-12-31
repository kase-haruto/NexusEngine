#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace NexusEngine {
// Content notifications can be unrelated to the currently resident model (the
// initial directory watcher activation, for example). Distinguish a fresh load
// from a possibly stale CPU source without republishing the main scene on hover.
class SelectedModelPreviewFreshness final {
public:
    void Reset();
    void ManualRefresh(std::optional<size_t> contentRevision);
    // Metadata/list revisions may notify multiple times without changing sources.
    bool ExternalChange(std::optional<size_t> sourceRevision);
    bool RequiresRefresh(std::string_view model, bool cached) const;
    void MarkQueuedFresh(std::string model);
private:
    std::optional<size_t> observedSourceRevision_;
    bool externalChange_ = false;
    std::vector<std::string> freshModels_;
};
}
