#pragma once
#include "ThirdParty/nlohmann/json.hpp"
#include <algorithm>
#include <cstdint>
#include "Graphics/Material/MaterialCustomHlslInputs.h"
#include <array>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace NexusEngine::UI {
// Custom HLSL's serialized input IDs are independent of its ordered port list.
// Existing graphs are migrated only when the user explicitly edits the port list.
inline constexpr int kCustomHlslFirstCanvasPin = 32'000'000;
inline constexpr size_t kCustomHlslEditorMaximumInputs = MaxCustomHlslInputs;
inline constexpr int kCustomHlslEditorMaximumInputId = MaxCustomHlslInputId;

inline bool CustomHlslNumericType(std::string_view type) {
    return type == "float" || type == "float2" || type == "float3" || type == "float4";
}
inline std::string CustomHlslString(const nlohmann::json& object, const char* key, std::string fallback) {
    const auto value = object.find(key);
    return value != object.end() && value->is_string() ? value->get<std::string>() : std::move(fallback);
}
inline int CustomHlslInputId(const nlohmann::json& entry) {
    if (!entry.is_object()) return 0;
    const auto id = entry.find("id");
    if (id == entry.end() || !id->is_number_integer()) return 0;
    const auto wide = id->get<int64_t>();
    return wide > 0 && wide <= kCustomHlslEditorMaximumInputId ? static_cast<int>(wide) : 0;
}
inline nlohmann::json CustomHlslInputDraft(const nlohmann::json& node) {
    if (node.contains("customInputs")) return node.at("customInputs");
    const bool body = node.contains("body") || node.contains("source");
    nlohmann::json inputs = nlohmann::json::array();
    for (auto key : {"a", "b"}) {
        const auto prefix = std::string(key);
        nlohmann::json entry{{"id", static_cast<int>(inputs.size() + 1)},
            {"name", body ? CustomHlslString(node, (prefix + "Name").c_str(), key) : key},
            {"type", body ? CustomHlslString(node, (prefix + "Type").c_str(), "float4") : "float4"}};
        const auto link = node.find(key);
        if (link != node.end() && link->is_number_integer() && link->get<int64_t>() > 0 &&
            link->get<int64_t>() <= 1'000'000) entry["node"] = *link;
        inputs.push_back(std::move(entry));
    }
    return inputs;
}
inline bool CustomHlslInputIdsValid(const nlohmann::json& inputs) {
    if (!inputs.is_array() || inputs.size() > kCustomHlslEditorMaximumInputs) return false;
    std::set<int> ids;
    for (const auto& input : inputs) {
        const int id = CustomHlslInputId(input);
        if (!id || !ids.insert(id).second) return false;
    }
    return true;
}
// Reconcile the most recent live edge values by ID so a port edit cannot
// overwrite a connection changed in the same frame.
inline bool CommitCustomHlslInputDraft(nlohmann::json& node, nlohmann::json draft) {
    if (!CustomHlslInputIdsValid(draft)) return false;
    const auto current = CustomHlslInputDraft(node);
    if (!CustomHlslInputIdsValid(current)) return false;
    for (auto& input : draft) {
        input.erase("node");
        const int id = CustomHlslInputId(input);
        const auto previous = std::ranges::find_if(current, [id](const auto& p) {
            return CustomHlslInputId(p) == id;
        });
        if (previous != current.end() && previous->contains("node")) input["node"] = previous->at("node");
    }
    if (!node.contains("customInputs") && !node.contains("body") && !node.contains("source"))
        node["outputType"] = "float4"; // Legacy expressions returned float4.
    node["customInputs"] = std::move(draft);
    for (auto key : {"a", "b", "aName", "bName", "aType", "bType"}) node.erase(key);
    return true;
}
inline int NextCustomHlslInputId(const nlohmann::json& inputs) {
    std::set<int> ids;
    for (const auto& entry : inputs) ids.insert(CustomHlslInputId(entry));
    int id = 1;
    for (int value : ids) if (value >= id && value < kCustomHlslEditorMaximumInputId) id = value + 1;
    if (ids.contains(id)) {
        id = 1;
        while (ids.contains(id) && id < kCustomHlslEditorMaximumInputId) ++id;
    }
    return ids.contains(id) ? 0 : id;
}
template<class Visitor>
void VisitCustomHlslLinks(nlohmann::json& node, Visitor&& visit) {
    const auto inputs = node.find("customInputs");
    if (inputs == node.end() || !inputs->is_array()) return;
    for (auto& entry : *inputs) {
        if (!entry.is_object()) continue;
        if (auto link = entry.find("node"); link != entry.end() && link->is_number_integer()) visit(*link);
    }
}
template<class Remap>
void RewriteCustomHlslLinks(nlohmann::json& node, Remap&& remap) {
    const auto inputs = node.find("customInputs");
    if (inputs == node.end() || !inputs->is_array()) return;
    for (auto& entry : *inputs) {
        if (!entry.is_object()) continue;
        if (auto link = entry.find("node"); link != entry.end() && link->is_number_integer()) {
            if (const int target = remap(link->get<int>())) *link = target;
            else entry.erase(link);
        }
    }
}
// Allocate UI-only ImNodes attribute IDs above every legacy node*16 pin.
// Keys identify persisted node and port IDs, never a position in the array.
struct CustomHlslCanvasPins {
    std::map<std::pair<int, int>, int> values;
    int next = kCustomHlslFirstCanvasPin;
    void Prune(const std::set<std::pair<int, int>>& active) {
        std::erase_if(values, [&](const auto& entry) { return !active.contains(entry.first); });
    }
    int Pin(int node, int port) {
        const auto key = std::pair{node, port};
        if (const auto found = values.find(key); found != values.end()) return found->second;
        if (next == (std::numeric_limits<int>::max)()) return 0;
        return values.emplace(key, next++).first->second;
    }
};
}
