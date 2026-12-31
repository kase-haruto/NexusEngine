#pragma once
#include "Editor/Services/ContentHealthCheck.h"
#include <optional>

namespace NexusEngine {
class ContentBrowserServices;
class LocalizationService;

/** Content Browserが所有するAsset Health結果画面。毎フレームは状態を読むだけで、Startは明示操作のみ。 */
class ContentHealthCheckPanel final {
public:
    void Draw(bool openRequested, ContentBrowserServices& services, const LocalizationService& text,
        const std::string& recentImportError);
private:
    ContentHealthCheck check_;
    std::optional<size_t> selected_;
    int filter_ = 0;
    bool revealRejected_ = false;
    std::vector<size_t> rows_;
    const ContentHealthReport* displayedReport_ = nullptr;
    size_t displayedSize_ = 0;
    int displayedFilter_ = -1;
    void UpdateRows(const ContentHealthReport& report);
};
}
