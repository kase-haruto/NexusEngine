#pragma once
#include <string_view>

namespace NexusEngine::UI {
/** 非対話Inspector見出し。所有者情報・種別と補足を1枚にまとめ、狭幅ではclipしてTooltipへ退避する。 */
void InspectorSummary(std::string_view icon, std::string_view title, std::string_view subtitle);
}
