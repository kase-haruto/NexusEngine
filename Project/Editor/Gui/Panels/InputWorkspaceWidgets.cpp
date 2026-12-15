#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <algorithm>
#include <cstring>

namespace NexusEngine {
using namespace InputWorkspace;
namespace InputWorkspace {
// 言語を変えてもImGuiの操作対象IDは英語の既存IDを使う。
std::string InputLabel(const LocalizationService& text, const char* key, const char* id) {
    if(text.Language() == "en") {
        return id;
    }
    return text.Label(key, id);
}

// ImGuiのComboには二重NULで終わる選択肢のリストを渡す。
std::string InputOptions(const LocalizationService& text, std::initializer_list<const char*> keys) {
    std::string options;
    for(const auto* key : keys) {
        options += text.Text(key);
        options.push_back('\0');
    }
    return options;
}

void EditModifiers(std::vector<InputModifier>& values, const LocalizationService& text) {
    struct ModifierDrag {
        const std::vector<InputModifier>* owner;
        size_t index;
    };
    std::optional<std::pair<size_t, size_t>> move;
    for(size_t index = 0; index < values.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& value = values[index];
        int kind = static_cast<int>(value.kind);
        if(ImGui::Combo(InputLabel(text, "input.label.Modifier", "Modifier").c_str(), &kind, InputOptions(text, {"input.option.Scale", "input.option.Negate", "input.option.Swizzle_X_Y", "input.option.Dead_Zone", "input.option.Clamp_Magnitude_1_", "input.option.Response_Curve", "input.option.Clamp_Magnitude", "input.option.Normalize"}).c_str())) {
            value.kind = static_cast<InputModifierKind>(kind);
            value.value = kind == 3 ? std::array<float, 2>{.2f, 1.f} : std::array<float, 2>{1, 1};
        }
        if(kind == 0) {
            ImGui::DragFloat2(InputLabel(text, "input.label.Scale_X_Y", "Scale X/Y").c_str(), value.value.data(), .01f, -100, 100);
        } else if(kind == 3 || kind == 5) {
            ImGui::DragFloat(InputLabel(text, "input.label.Threshold_Exponent", "Threshold / Exponent").c_str(), &value.value[0], .01f, kind == 3 ? 0.f : .01f, kind == 3 ? .99f : 10.f);
        }
        if(value.kind == InputModifierKind::ClampMagnitude) {
            ImGui::DragFloat(InputLabel(text, "input.label.Maximum_Magnitude", "Maximum Magnitude").c_str(), &value.value[0], .01f, 0.f, 100.f);
        }
        // 各Modifierのハンドルをドラッグし、登録順を更新する。
        ImGui::SmallButton("::");
        if(ImGui::BeginDragDropSource()) {
            const ModifierDrag source{&values, index};
            ImGui::SetDragDropPayload("NEXUS_INPUT_MODIFIER", &source, sizeof(source));
            ImGui::Text("Modifier %zu", index + 1);
            ImGui::EndDragDropSource();
        }
        if(ImGui::BeginDragDropTarget()) {
            const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_INPUT_MODIFIER");
            if(payload && payload->DataSize == sizeof(ModifierDrag)) {
                ModifierDrag source{};
                std::memcpy(&source, payload->Data, sizeof(source));
                if(source.owner == &values && source.index != index && source.index < values.size()) {
                    move = {source.index, index};
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton(InputLabel(text, "input.label.Remove_Modifier", "Remove Modifier").c_str());
        ImGui::PopID();
        if(remove) {
            values.erase(values.begin() + static_cast<ptrdiff_t>(index));
            move.reset();
            break;
        }
    }
    if(move) {
        const auto [from, to] = *move;
        const auto modifier = values[from];
        values.erase(values.begin() + static_cast<ptrdiff_t>(from));
        values.insert(values.begin() + static_cast<ptrdiff_t>(to), modifier);
    }
    if(values.size() < 16 && ImGui::SmallButton(InputLabel(text, "input.label.Add_Modifier", "Add Modifier").c_str())) {
        values.emplace_back();
    }
}
void EditText(const char* label, std::string& value, size_t capacity, const char* hint) {
    // 長い既存値も妥当な編集バッファに読み込む。描画だけで値を切り詰めない。
    std::vector<char> buffer(std::max(capacity, value.size() + 1), '\0');
    std::memcpy(buffer.data(), value.data(), value.size());
    if (ImGui::InputTextWithHint(label, hint, buffer.data(), buffer.size())) {
        value = buffer.data();
    }
}

const char* TypeName(InputActionType type) {
    constexpr std::array names{"Button", "Axis1D", "Axis2D", "Axis3D"};
    return names.at(static_cast<size_t>(type));
}

const char* TriggerName(InputTriggerKind kind) {
    constexpr std::array names{"Down", "Pressed", "Released", "Hold", "Tap", "Chord", "Double Tap"};
    return names.at(static_cast<size_t>(kind));
}

std::string KeyName(const InputBinding& binding) {
    switch (binding.source) {
    case InputBindingSource::Key: {
        const auto key = binding.code;
        if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
            return std::string(1, static_cast<char>(key));
        }
        if (key >= 112 && key <= 135) {
            return "F" + std::to_string(key - 111);
        }
        constexpr std::pair<uint32_t, const char*> keys[]{
            {1, "Mouse L"}, {2, "Mouse R"}, {4, "Mouse M"}, {5, "Mouse X1"}, {6, "Mouse X2"},
            {8, "Backspace"}, {9, "Tab"}, {13, "Enter"}, {16, "Shift"}, {17, "Ctrl"},
            {18, "Alt"}, {19, "Pause"}, {20, "Caps Lock"}, {27, "Esc"}, {32, "Space"},
            {33, "Page Up"}, {34, "Page Down"}, {35, "End"}, {36, "Home"},
            {37, "Left"}, {38, "Up"}, {39, "Right"}, {40, "Down"}, {45, "Insert"}, {46, "Delete"},
            {160, "L Shift"}, {161, "R Shift"}, {162, "L Ctrl"}, {163, "R Ctrl"}, {164, "L Alt"}, {165, "R Alt"},
            {186, ";"}, {187, "+"}, {188, ","}, {189, "-"}, {190, "."}, {191, "/"}, {192, "~"},
            {219, "["}, {220, "Backslash"}, {221, "]"}, {222, "Quote"}};
        for (const auto& [code, name] : keys) {
            if (code == key) {
                return name;
            }
        }
        if (key >= 96 && key <= 105) {
            return "Num " + std::to_string(key - 96);
        }
        return "Keyboard";
    }
    case InputBindingSource::GamepadButton: {
        constexpr std::pair<uint32_t, const char*> buttons[]{
            {0x1000, "Pad A"}, {0x2000, "Pad B"}, {0x4000, "Pad X"}, {0x8000, "Pad Y"},
            {0x10, "Start"}, {0x20, "Back"}, {0x100, "LB"}, {0x200, "RB"}, {0x40, "LS"}, {0x80, "RS"},
            {1, "D-pad Up"}, {2, "D-pad Down"}, {4, "D-pad Left"}, {8, "D-pad Right"}};
        for (const auto& [code, name] : buttons) {
            if (code == binding.code) {
                return name;
            }
        }
        return "Pad buttons";
    }
    default: {
        constexpr std::array axes{"LS X", "LS Y", "RS X", "RS Y", "LT", "RT", "Mouse X", "Mouse Y", "Wheel"};
        return axes.at(static_cast<size_t>(binding.source) - 2);
    }
    }
}

bool SameControl(const InputBinding& lhs, const InputBinding& rhs) {
    if (lhs.source != rhs.source) {
        return false;
    }
    switch (lhs.source) {
    case InputBindingSource::Key:
        return lhs.code == rhs.code;
    case InputBindingSource::GamepadButton:
        return lhs.slot == rhs.slot && (lhs.code & rhs.code) != 0;
    case InputBindingSource::MouseX:
    case InputBindingSource::MouseY:
    case InputBindingSource::Wheel:
        return true;
    default:
        return lhs.slot == rhs.slot;
    }
}

bool Matches(std::string_view query, std::string_view value) {
    // UTF-8を壊さず、ASCIIのIDとキー名は大文字・小文字を区別しない。
    const auto fold = [](unsigned char ch) {
        return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
    };
    return query.empty() || std::search(value.begin(), value.end(), query.begin(), query.end(),
        [&](char lhs, char rhs) {
            return fold(lhs) == fold(rhs);
        }) != value.end();
}

void FieldLabel(const std::string& label) {
    const float start = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.c_str());
    const float labelWidth = ImGui::GetFontSize() * 11.f;
    if (ImGui::GetContentRegionAvail().x >= labelWidth * 2.f) {
        ImGui::SameLine(std::max(labelWidth + ImGui::GetStyle().WindowPadding.x,
            start + ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().ItemSpacing.x));
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void Keycap(const std::string& label, bool held) {
    const auto at = ImGui::GetCursorScreenPos();
    const auto size = ImGui::CalcTextSize(label.c_str());
    const float padding = ImGui::GetStyle().FramePadding.x;
    const float width = std::max(size.x + 2 * padding, ImGui::GetFrameHeight());
    const float height = ImGui::GetFrameHeight();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, {at.x + width, at.y + height}, ImGui::GetColorU32(held ? ImGuiCol_HeaderActive : ImGuiCol_FrameBg), 4.f);
    draw->AddRect(at, {at.x + width, at.y + height}, ImGui::GetColorU32(ImGuiCol_Border), 4.f);
    draw->AddText({at.x + (width - size.x) * .5f, at.y + (height - size.y) * .5f}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
    ImGui::Dummy({width, height});
}

void Toggle(const std::string& label, bool& value) {
    const auto at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight() * .76f;
    const float width = height * 1.8f;
    const auto text = ImGui::CalcTextSize(label.c_str());
    const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
    if (ImGui::InvisibleButton(label.c_str(), {width + gap + text.x, ImGui::GetFrameHeight()}, ImGuiButtonFlags_EnableNav)) {
        value = !value;
    }
    const float top = at.y + (ImGui::GetFrameHeight() - height) * .5f;
    const float radius = height * .5f;
    const auto track = value ? ImGuiCol_HeaderActive : ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({at.x, top}, {at.x + width, top + height}, ImGui::GetColorU32(track), radius);
    draw->AddCircleFilled({at.x + (value ? width - radius : radius), top + radius},
        radius * .68f, ImGui::GetColorU32(value ? ImGuiCol_CheckMark : ImGuiCol_TextDisabled));
    draw->AddText({at.x + width + gap, at.y + (ImGui::GetFrameHeight() - text.y) * .5f},
        ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
}

void BeginCard(const char* id, const std::string& title) {
    // パネル面には共通テーマの色を使い、Light/Dark の切り替えにも追従する。
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.f);
    // 自動高さにより説明、Modifier、翻訳の行数に合わせて内容を展開する。
    ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysAutoResize,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::SeparatorText(title.c_str());
}

void EndCard() {
    ImGui::EndChild();
}

void CopyDetails(const LocalizationService& text, const std::string& path, const std::string& identity) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * .88f);
    ImGui::TextWrapped("%s", path.c_str());
    ImGui::PopFont();
    ImGui::PopStyleColor();
    if (ImGui::GetItemRectMax().x - ImGui::GetItemRectMin().x + ImGui::GetFontSize() * 17.f < ImGui::GetContentRegionAvail().x) {
        ImGui::SameLine();
    }
    if (ImGui::SmallButton(text.Label("input.workspace.copyPath", "CopyPath").c_str())) {
        ImGui::SetClipboardText(path.c_str());
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(identity.empty());
    if (ImGui::SmallButton(text.Label("input.workspace.copyId", "CopyAssetId").c_str())) {
        ImGui::SetClipboardText(identity.c_str());
    }
    ImGui::EndDisabled();
}
}
}
