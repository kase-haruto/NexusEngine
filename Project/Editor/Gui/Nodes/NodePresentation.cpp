#include "NodeEditor.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <cctype>

namespace NexusEngine::UI {
NodeTheme::NodeTheme()
    : grid(IM_COL32(31,32,35,255)), minor(IM_COL32(43,44,47,255)), major(IM_COL32(18,19,21,255)),
      surface(IM_COL32(21,23,26,248)), outline(IM_COL32(7,8,10,255)), shadow(IM_COL32(0,0,0,110)),
      selection(IM_COL32(255,153,32,255)), error(IM_COL32(246,74,78,255)), comment(IM_COL32(109,178,238,255)),
      text(IM_COL32(242,244,248,255)), green(IM_COL32(126,216,115,255)), gold(IM_COL32(250,202,83,255)),
      purple(IM_COL32(193,127,251,255)), red(IM_COL32(245,85,87,255)), blue(IM_COL32(69,153,229,255)),
      slate(IM_COL32(104,151,186,255)), cyan(IM_COL32(95,217,241,255)), white(IM_COL32_WHITE),
      neutral(IM_COL32(179,187,200,255)) {
}

namespace {
uint32_t MixColor(uint32_t first, uint32_t second, float amount) {
    const auto a = ImGui::ColorConvertU32ToFloat4(first);
    const auto b = ImGui::ColorConvertU32ToFloat4(second);
    return ImGui::ColorConvertFloat4ToU32({a.x + (b.x-a.x)*amount, a.y + (b.y-a.y)*amount,
        a.z + (b.z-a.z)*amount, 1.f});
}
float Luminance(uint32_t color) {
    const auto rgb = ImGui::ColorConvertU32ToFloat4(color);
    const auto linear = [](float component) {
        return component <= .04045f ? component / 12.92f : std::pow((component + .055f)/1.055f, 2.4f);
    };
    return .2126f*linear(rgb.x) + .7152f*linear(rgb.y) + .0722f*linear(rgb.z);
}
std::string FoldAscii(std::string_view value) {
    std::string result(value);
    for (auto& character : result) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character + ('a'-'A'));
        }
    }
    return result;
}
std::vector<std::string> PaletteTerms(std::string_view query) {
    // ASCII/日本語全角空白で分割し、UTF-8 bytesはそのまま比較する。
    const auto folded = FoldAscii(query);
    std::vector<std::string> terms;
    std::string term;
    for (size_t index = 0; index < folded.size(); ++index) {
        const bool fullWidthSpace = std::string_view(folded).substr(index).starts_with("\xE3\x80\x80");
        const bool asciiSpace = folded[index] == ' ' || folded[index] == '\t' || folded[index] == '\n' ||
            folded[index] == '\r' || folded[index] == '\f' || folded[index] == '\v';
        if (fullWidthSpace || asciiSpace) {
            if (!term.empty()) {
                terms.push_back(std::move(term));
                term.clear();
            }
            if (fullWidthSpace) {
                index += 2;
            }
        } else {
            term += folded[index];
        }
    }
    if (!term.empty()) {
        terms.push_back(std::move(term));
    }
    return terms;
}
}

void NodeTheme::ApplyEditorTheme() {
    const auto color = [](ImGuiCol index) {
        return ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(index));
    };
    grid = color(ImGuiCol_ChildBg);
    surface = color(ImGuiCol_FrameBg);
    outline = color(ImGuiCol_Border);
    text = color(ImGuiCol_Text);
    selection = color(ImGuiCol_CheckMark);
    comment = selection;
    minor = MixColor(grid, outline, .40f);
    major = MixColor(grid, outline, .85f);
    shadow = IM_COL32(0, 0, 0, Luminance(surface) > .5f ? 35 : 110);
}

uint32_t NodeTheme::TitleBackground(uint32_t categoryColor) const {
    // Categoryの色相を保ち、現在の面色と混合してDark/Light双方に馴染ませる。
    return MixColor(surface, categoryColor, .52f);
}

uint32_t NodeTheme::TitleText(uint32_t background) const {
    // 面の相対輝度から黒/白の高コントラストを選ぶ。
    return Luminance(background) >= .179f ? IM_COL32(0,0,0,255) : IM_COL32_WHITE;
}

std::vector<size_t> RankPaletteEntries(const std::vector<PaletteEntry>& entries, std::string_view query) {
    const auto terms = PaletteTerms(query);
    struct Candidate {
        size_t index;
        size_t rank;
    };
    std::vector<Candidate> candidates;
    for (size_t index = 0; index < entries.size(); ++index) {
        const auto& item = entries[index];
        const auto name = FoldAscii(item.name);
        const auto category = FoldAscii(item.category);
        const auto alias = FoldAscii(item.aliases);
        size_t rank = 0;
        bool matches = true;
        for (const auto& term : terms) {
            if (name.starts_with(term)) {
                continue;
            } else if (name.find(term) != std::string::npos) {
                rank += 1;
            } else if (alias.find(term) != std::string::npos) {
                rank += 3;
            } else if (category.find(term) != std::string::npos) {
                rank += 4;
            } else {
                matches = false;
                break;
            }
        }
        if (matches) {
            candidates.push_back({index, rank});
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto& first, const auto& second) {
        return first.rank < second.rank;
    });
    std::vector<size_t> ordered;
    ordered.reserve(candidates.size());
    for (const auto& item : candidates) {
        ordered.push_back(item.index);
    }
    return ordered;
}

PinStyle NodeTheme::Pin(std::string_view type) const {
    const auto it = types.find(type);
    return it == types.end() ? PinStyle{neutral} : it->second;
}

uint32_t NodeTheme::Header(std::string_view category) const {
    const auto it = categories.find(category);
    return it == categories.end() ? slate : it->second;
}

bool PinDef::ShowsDefault() const {
    return direction == PinDirection::Input && !connected && drawDefault;
}

void NodeActions::Shortcuts(bool focused, bool selected, bool hasClipboard) {
    if (!focused || ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
        return;
    }
    copy = selected && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C);
    paste = hasClipboard && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V);
    duplicate = selected && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D);
    remove = ImGui::IsKeyPressed(ImGuiKey_Delete, false);
}

void NodeActions::Menu(bool selected, bool hasClipboard, bool canDuplicate, bool showDelete) {
    copy |= ImGui::MenuItem("Copy", "Ctrl+C", false, selected);
    paste |= ImGui::MenuItem("Paste", "Ctrl+V", false, hasClipboard);
    duplicate |= ImGui::MenuItem("Duplicate", "Ctrl+D", false, selected && canDuplicate);
    if (showDelete) {
        remove |= ImGui::MenuItem("Delete", "Del", false, selected);
    }
}
}
