#pragma once
#include "ConsoleService.h"
#include <array>

namespace NexusEngine {
struct EditorDebugSwitch {
    std::function<bool()> get;
    std::function<void(bool)> set;
    explicit operator bool() const noexcept { return get && set; }
};
inline void RegisterEditorDebugCommands(ConsoleService& console, int& colliders,
    bool& disabledColliders, bool& grid, bool& guides, bool& gizmo, bool& diagnostics,
    std::function<bool()> saveGrid, bool* performanceStats = nullptr, bool* debugMessages = nullptr,
    EditorDebugSwitch vsync = {}) {
    constexpr std::string_view usage =
        "debug status (or list) | colliders [off|selected|all|toggle] | "
        "collider-disabled|grid|guides|gizmo|diagnostics|stats|messages|vsync [on|off|toggle]";
    constexpr std::array<std::string_view, 3> modes{"off", "selected", "all"};
    const auto bind = [](bool* value) -> EditorDebugSwitch {
        if (!value) return {};
        return {[value] { return *value; }, [value](bool enabled) { *value = enabled; }};
    };
    const std::array options{
        std::pair{"collider-disabled", bind(&disabledColliders)}, std::pair{"grid", bind(&grid)},
        std::pair{"guides", bind(&guides)}, std::pair{"gizmo", bind(&gizmo)},
        std::pair{"diagnostics", bind(&diagnostics)}, std::pair{"stats", bind(performanceStats)},
        std::pair{"messages", bind(debugMessages)}, std::pair{"vsync", std::move(vsync)}
    };
    console.Register("debug", [&colliders, options, modes,
        saveGrid = std::move(saveGrid), usage](std::string_view input) -> ConsoleService::Output {
        const auto trim = [](std::string_view v) {
            const auto first = v.find_first_not_of(" \t");
            if (first == v.npos) return std::string_view{};
            return v.substr(first, v.find_last_not_of(" \t") - first + 1);
        };
        input = trim(input);
        const auto sep = input.find_first_of(" \t");
        const auto name = input.substr(0, sep);
        const auto arg = sep == input.npos ? std::string_view{} : trim(input.substr(sep + 1));
        const auto describe = [](std::string_view key, std::string_view value) {
            return std::string(key) + " = " + std::string(value);
        };
        if ((name.empty() || name == "help") && arg.empty()) return std::string(usage);
        auto describeColliders = [&] {
            return describe("colliders", colliders >= 0 && colliders < 3 ? modes[colliders] : "unknown");
        };
        if ((name == "list" || name == "status") && arg.empty()) {
            auto result = describeColliders();
            for (const auto& [key, value] : options)
                if (value) result += "\n" + describe(key, value.get() ? "on" : "off");
            return result;
        }
        if (name == "colliders") {
            if (arg == "toggle") colliders = colliders == 0 ? 2 : 0;
            else if (!arg.empty()) {
                unsigned i = 0;
                while (i < modes.size() && modes[i] != arg) ++i;
                if (i == modes.size()) return "Usage: debug colliders [off|selected|all|toggle]";
                colliders = static_cast<int>(i);
            }
            return describeColliders();
        }
        for (const auto& [key, value] : options) {
            if (name != key || !value) continue;
            const bool before = value.get();
            bool enabled = before;
            if (arg == "toggle") enabled = !before;
            else if (arg == "on") enabled = true;
            else if (arg == "off") enabled = false;
            else if (!arg.empty()) return "Usage: debug " + std::string(name) + " [on|off|toggle]";
            if (enabled != before) {
                value.set(enabled);
                if (name == "grid" && !saveGrid()) {
                    value.set(before);
                    return {"settings.saveFailed", true};
                }
            }
            return describe(name, value.get() ? "on" : "off");
        }
        return std::string(usage);
    }, [options, modes](std::string_view input) {
        std::vector<std::string> result;
        const auto split = input.find_first_of(" \t");
        const auto name = input.substr(0, split);
        const auto add = [&](std::string_view option) {
            if (option.starts_with(name)) result.emplace_back(option);
        };
        if (split == input.npos) {
            for (const auto candidate : {"status", "list", "help", "colliders"}) add(candidate);
            for (const auto& [candidate, value] : options) if (value) add(candidate);
            return result;
        }
        auto suffix = input.substr(split + 1);
        const auto first = suffix.find_first_not_of(" \t");
        suffix = first == suffix.npos ? std::string_view{} : suffix.substr(first);
        const auto append = [&](std::string_view candidate) {
            if (candidate.starts_with(suffix)) result.emplace_back(std::string(name) + ' ' + std::string(candidate));
        };
        if (name == "colliders") {
            for (const auto mode : modes) append(mode);
            append("toggle");
        } else {
            for (const auto& [candidate, value] : options) {
                if (candidate != name || !value) continue;
                for (const auto mode : {"on", "off", "toggle"}) append(mode);
                break;
            }
        }
        return result;
    });
}
}

