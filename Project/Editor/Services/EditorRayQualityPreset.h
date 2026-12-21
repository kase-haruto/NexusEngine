#pragma once
#include <charconv>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace NexusEngine {
struct EditorRayBudgets {
    uint32_t reflection = 0, shadow = 0, ddgi = 0, rtgi = 0;
    constexpr bool operator==(const EditorRayBudgets&) const noexcept = default;
    [[nodiscard]] constexpr bool Valid() const noexcept {
        return reflection >= 1 && reflection <= 64 && shadow >= 1 && shadow <= 64 &&
               ddgi >= 32 && ddgi <= 256 && ddgi % 32 == 0 && rtgi >= 1 && rtgi <= 64;
    }
};
enum class EditorRayPreset : uint8_t { Unset, Highest, High, Custom };
struct EditorRayQuality {
    EditorRayPreset selected = EditorRayPreset::Unset;
    EditorRayBudgets highest{}, custom{};
    [[nodiscard]] constexpr EditorRayBudgets High() const noexcept {
        // DDGI allocates in groups of 32. Choose the largest supported whole group at or below half,
        // except for a 32-ray baseline (the existing minimum). Other ray dimensions have a floor of 1.
        const auto half = [](uint32_t v) { return v > 1 ? v / 2 : 1; };
        const auto roundedDDGI = (highest.ddgi / 64) * 32;
        return {half(highest.reflection), half(highest.shadow), roundedDDGI ? roundedDDGI : 32,
                half(highest.rtgi)};
    }
    [[nodiscard]] constexpr std::optional<EditorRayBudgets> Selected() const noexcept {
        if(!highest.Valid()) return std::nullopt;
        switch(selected) {
            case EditorRayPreset::Highest: return highest;
            case EditorRayPreset::High: return High();
            case EditorRayPreset::Custom: return custom.Valid() ? std::optional{custom} : std::nullopt;
            default: return std::nullopt;
        }
    }
    [[nodiscard]] constexpr bool operator==(const EditorRayQuality&) const noexcept = default;
    [[nodiscard]] constexpr EditorRayQuality WithManual(EditorRayBudgets now) const noexcept {
        const auto active = Selected();
        if(!active || !now.Valid() || now == *active) return *this;
        auto value = *this;
        // Manual edits can be restored after comparing the two presets; the captured reference is immutable here.
        value.custom = now;
        value.selected = EditorRayPreset::Custom;
        return value;
    }
    [[nodiscard]] std::string Encode() const {
        if(!Selected()) return {};
        std::ostringstream out;
        out << "v1 " << unsigned(selected);
        for(const auto b : {highest, custom})
            out << ' ' << b.reflection << ' ' << b.shadow << ' ' << b.ddgi << ' ' << b.rtgi;
        return out.str();
    }
    [[nodiscard]] static EditorRayQuality Decode(std::string_view text) {
        if(text.size() > 72) return {};
        std::istringstream in{std::string(text)};
        std::string version;
        int selection = 0;
        EditorRayQuality q;
        const auto unsignedToken = [&](uint32_t& value) {
            std::string token;
            if(!(in >> token)) return false;
            const auto finish = token.data() + token.size();
            const auto [end, error] = std::from_chars(token.data(), finish, value);
            return error == std::errc{} && end == finish;
        };
        const auto read = [&](EditorRayBudgets& b) {
            return unsignedToken(b.reflection) && unsignedToken(b.shadow) &&
                   unsignedToken(b.ddgi) && unsignedToken(b.rtgi);
        };
        if(!(in >> version >> selection) || version != "v1" || selection < 1 || selection > 3 ||
           !read(q.highest) || !read(q.custom) || (in >> std::ws && !in.eof()) ||
           (q.custom != EditorRayBudgets{} && !q.custom.Valid())) return {};
        q.selected = static_cast<EditorRayPreset>(selection);
        return q.Selected() ? q : EditorRayQuality{};
    }
};
}
