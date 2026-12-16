#include "NodeEditor.h"
#include "ThirdParty/imgui/imgui.h"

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
