#include "PropertyWidgets.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <climits>
#include <cstring>
#include <vector>
#include "Foundation/Math/Quaternion.h"

namespace NexusEngine::UI {
PropertyTable::PropertyTable(const char* id) {
    open_ = ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV);
    if(open_) {
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, .38f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, .62f);
    }
}
PropertyTable::~PropertyTable() {
    if(open_) {
        ImGui::EndTable();
    }
}
bool PropertyTable::Row(std::string_view label, const char* tooltip) const {
    if(!open_) {
        return false;
    }
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label.data(), label.data() + label.size());
    ImGui::SetItemTooltip("%s", tooltip ? tooltip : std::string(label).c_str());
    const bool visible = ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return visible;
}
namespace {
// 色・余白を各入力で再定義せず、Editor全体へ適用済みのStyleを継承する。
class PropertyScope final {
public:
    explicit PropertyScope(const ItemOptions& options) : label_(options.label) {
        ImGui::PushID(static_cast<int>(options.id.value >> 32));
        ImGui::PushID(static_cast<int>(options.id.value & 0xffffffffu));
        ImGui::BeginDisabled(!options.enabled);
        // 角丸・paddingは適用中Themeを継承。入力の輪郭だけをDPIに合わせる。
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.f, ImGui::GetStyle().FontScaleMain));
        label_ += "###PropertyField";
        if(options.size.x > 0) ImGui::SetNextItemWidth(options.size.x);
    }
    ~PropertyScope() {
        ImGui::PopStyleVar();
        ImGui::EndDisabled();
        ImGui::PopID();
        ImGui::PopID();
    }
    const char* Label() const { return label_.c_str(); }
    PropertyScope(const PropertyScope&) = delete;
    PropertyScope& operator=(const PropertyScope&) = delete;
private:
    std::string label_; //< 言語切替が入力IDに影響しないローカル表示名
};
ItemResult Capture(bool changed) {
    ItemResult result;
    if(ImGui::IsItemHovered()) result.status = result.status | ItemStatus::Hovered;
    if(ImGui::IsItemActive()) result.status = result.status | ItemStatus::Active;
    if(ImGui::IsItemFocused()) result.status = result.status | ItemStatus::Focused;
    if(ImGui::IsItemActivated()) result.status = result.status | ItemStatus::Activated;
    if(ImGui::IsItemDeactivated()) result.status = result.status | ItemStatus::Deactivated;
    if(changed) result.status = result.status | ItemStatus::Edited;
    if(ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive()))
        result.status = result.status | ItemStatus::EditCompleted;
    return result;
}
void Tooltip(const ItemOptions& options) {
    if(!options.tooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(options.tooltip.data(), options.tooltip.data() + options.tooltip.size());
        ImGui::EndTooltip();
    }
}
template<class Draw> ItemResult DrawProperty(const ItemOptions& options, Draw draw) {
    if(!options.visible || !options.id.IsValid()) return {};
    PropertyScope scope(options);
    const bool changed = draw(scope.Label());
    auto result = Capture(changed); // Tooltipやpopup描画前に編集状態を取得する。
    Tooltip(options);
    return result;
}
}
ItemResult PropertyBool(const ItemOptions& options, bool& value) {
    if (!options.visible || !options.id.IsValid()) {
        return {};
    }
    PropertyScope scope(options);
    const float height = ImGui::GetFrameHeight();
    const float trackWidth = height * 1.65f;
    const float width = options.size.x > 0 ? options.size.x :
        trackWidth + ImGui::CalcTextSize(std::string(options.label).c_str()).x + ImGui::GetStyle().ItemInnerSpacing.x;
    // 標準Buttonのfocus・keyboard・disabled判定を利用し、画像だけの独自hit testを作らない。
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
    const bool changed = ImGui::Button("###PropertyField", {std::max(height, width), height});
    ImGui::PopStyleColor(3);
    if (changed) {
        value = !value;
    }
    const auto result = Capture(changed);
    auto* draw = ImGui::GetWindowDrawList();
    const float inset = height * .18f;
    const float trackHeight = height - inset * 2;
    const float actualTrack = std::min(trackWidth, std::max(height, width));
    const ImVec2 minimum{origin.x + inset, origin.y + inset};
    const ImVec2 maximum{origin.x + actualTrack - inset, origin.y + height - inset};
    draw->AddRectFilled(minimum, maximum, ImGui::GetColorU32(value ? ImGuiCol_CheckMark : ImGuiCol_Button), trackHeight * .5f);
    draw->AddRect(minimum, maximum, ImGui::GetColorU32(ImGuiCol_Border), trackHeight * .5f);
    const float radius = trackHeight * .36f;
    const float centerX = value ? maximum.x - trackHeight * .5f : minimum.x + trackHeight * .5f;
    draw->AddCircleFilled({centerX, origin.y + height * .5f}, radius, ImGui::GetColorU32(ImGuiCol_Text));
    if (!options.label.empty()) {
        draw->AddText({origin.x + actualTrack + ImGui::GetStyle().ItemInnerSpacing.x,
                       origin.y + (height - ImGui::GetFontSize()) * .5f}, ImGui::GetColorU32(ImGuiCol_Text),
                      options.label.data(), options.label.data() + options.label.size());
    }
    Tooltip(options);
    return result;
}
ItemResult PropertyInt(const ItemOptions& options, int& value, float speed) {
    return DrawProperty(options, [&](const char* label) { return ImGui::DragInt(label, &value, speed); });
}
ItemResult PropertyFloat(const ItemOptions& options, float& value, float speed) {
    return DrawProperty(options, [&](const char* label) { return ImGui::DragFloat(label, &value, speed); });
}
ItemResult PropertyRange(const ItemOptions& options, int& value, int min, int max) {
    return DrawProperty(options, [&](const char* label) {
        return ImGui::SliderInt(label, &value, min, max, "%d", ImGuiSliderFlags_AlwaysClamp);
    });
}
ItemResult PropertyRange(const ItemOptions& options, float& value, float min, float max) {
    return DrawProperty(options, [&](const char* label) {
        return ImGui::SliderFloat(label, &value, min, max, "%.3f", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat);
    });
}
ItemResult PropertyText(const ItemOptions& options, std::string& value, size_t maxBytes) {
    if(value.size() >= static_cast<size_t>(INT_MAX - 1) || maxBytes >= static_cast<size_t>(INT_MAX - 1)) return {};
    return DrawProperty(options, [&](const char* label) {
        // string::capacityの未構築領域に書き込まず、終端を含むvector要素を使用する。
        std::vector<char> buffer(std::max(value.size(), maxBytes) + 1, '\0');
        std::memcpy(buffer.data(), value.data(), value.size());
        const auto flags = value.size() > maxBytes ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;
        if(ImGui::InputText(label, buffer.data(), buffer.size(), flags)) { value = buffer.data(); return true; }
        return false;
    });
}
ItemResult PropertyVector(const ItemOptions& options, std::span<float> values, float speed) {
    if(values.size() < 2 || values.size() > 4 || !options.visible || !options.id.IsValid()) return {};
    PropertyScope scope(options);
    const auto theme = CurrentEditorTheme();
    const Color axes[] = {theme.axisX, theme.axisY, theme.axisZ, theme.axisW};
    const char* labels[] = {"X", "Y", "Z", "W"};
    const auto& style = ImGui::GetStyle();
    const float width = std::max(1.f, ImGui::CalcItemWidth());
    const float count = static_cast<float>(values.size());
    // Keep values readable in narrow docked panels by stacking the components.
    // 小さいdockでも横並びを優先し、数値欄を確保できない幅だけ縦へ切り替える。
    const bool stacked = width < count * ImGui::GetFontSize() * 3.6f;
    const float fieldWidth = stacked ? width : (width - style.ItemInnerSpacing.x * (count - 1)) / count;
    ItemResult result;
    ImGui::BeginGroup();
    for(size_t index = 0; index < values.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        if(index && !stacked) ImGui::SameLine(0, style.ItemInnerSpacing.x);
        const bool compact = !stacked && fieldWidth < ImGui::GetFontSize() * 5.f;
        const float badge = std::min(ImGui::GetFrameHeight() * (compact ? .6f : .8f), fieldWidth * .25f);
        const auto position = ImGui::GetCursorScreenPos();
        const auto& axis = axes[index];
        auto* draw = ImGui::GetWindowDrawList();
        ImGui::BeginGroup();
        // 軸名は数値formatから分離し、桁が増えてもX/Y/Zと数値が重ならないようにする。
        ImGui::Dummy({badge, ImGui::GetFrameHeight()});
        draw->AddRectFilled(position, {position.x + badge, position.y + ImGui::GetFrameHeight()},
                            ImGui::GetColorU32(ImVec4{axis.red, axis.green, axis.blue, axis.alpha * .22f}),
                            ImGui::GetStyle().FrameRounding);
        draw->AddRectFilled(position, {position.x + std::min(badge, std::max(1.f, ImGui::GetFontSize() * .12f)), position.y + ImGui::GetFrameHeight()},
                            ImGui::GetColorU32(ImVec4{axis.red, axis.green, axis.blue, axis.alpha}));
        const auto textSize = ImGui::CalcTextSize(labels[index]);
        // 軸は色帯+文字の二重表現。文字は通常Textのコントラストを利用し、極狭幅でも隣の値欄へはみ出さない。
        draw->PushClipRect(position, {position.x + badge, position.y + ImGui::GetFrameHeight()}, true);
        draw->AddText({position.x + (badge - textSize.x) * .5f,
                       position.y + (ImGui::GetFrameHeight() - textSize.y) * .5f},
                      ImGui::GetColorU32(ImGuiCol_Text), labels[index]);
        draw->PopClipRect();
        ImGui::SameLine(0, 0);
        if (compact) {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {std::min(style.FramePadding.x, 2.f), style.FramePadding.y});
        }
        ImGui::SetNextItemWidth(std::max(1.f, fieldWidth - badge));
        // 表示形式と入力精度は幅で変えず、狭いときはbadgeと左右paddingだけを詰める。
        const bool changed = ImGui::DragFloat("##axis", &values[index], speed, 0, 0, "%.3f");
        if (compact) {
            ImGui::PopStyleVar();
        }
        // Capture each real input before decoration/grouping changes LastItemData.
        result.status = result.status | Capture(changed).status;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::BeginTooltip();
            ImGui::Text("%s: %.9g", labels[index], static_cast<double>(values[index]));
            if (!options.tooltip.empty()) {
                ImGui::TextUnformatted(options.tooltip.data(), options.tooltip.data() + options.tooltip.size());
            }
            ImGui::EndTooltip();
        }
        ImGui::EndGroup();
        ImGui::PopID();
    }
    ImGui::EndGroup();
    if(!options.label.empty()) {
        ImGui::SameLine(0, style.ItemInnerSpacing.x);
        ImGui::TextUnformatted(options.label.data(), options.label.data() + options.label.size());
    }
    return result;
}
ItemResult PropertyEnum(const ItemOptions& options, int& value, std::span<const EnumOption> choices) {
    if(!options.visible || !options.id.IsValid()) return {};
    PropertyScope scope(options);
    std::string preview = std::to_string(value);
    for(const auto& choice : choices) if(choice.value == value) preview = choice.label;
    const bool open = ImGui::BeginCombo(scope.Label(), preview.c_str());
    // popup項目で上書きされる前にCombo自身の状態を退避する。
    auto result = Capture(false);
    if(open) {
        for(const auto& choice : choices) {
            ImGui::PushID(choice.value);
            const auto label = std::string(choice.label) + "###EnumOption";
            if(ImGui::Selectable(label.c_str(), choice.value == value) && choice.value != value) {
                value = choice.value;
                result.status = result.status | ItemStatus::Activated | ItemStatus::Edited | ItemStatus::EditCompleted;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    } else Tooltip(options);
    return result;
}
ItemResult PropertyRotation(const ItemOptions& options, std::array<float, 4>& value) {
    const Quaternion q{value[0], value[1], value[2], value[3]};
    constexpr float degrees = 57.29577951308232f;
    std::array<float, 3> angles{
        std::atan2(2*(q.w*q.x + q.y*q.z), 1 - 2*(q.x*q.x + q.y*q.y)) * degrees,
        std::asin(std::clamp(2*(q.w*q.y - q.z*q.x), -1.0f, 1.0f)) * degrees,
        std::atan2(2*(q.w*q.z + q.x*q.y), 1 - 2*(q.y*q.y + q.z*q.z)) * degrees};
    const auto result = PropertyVector(options, angles, 0.25f);
    if(result.Changed()) {
        const auto rotation = Quaternion::FromEulerRadians({angles[0]/degrees, angles[1]/degrees, angles[2]/degrees});
        value = {rotation.x, rotation.y, rotation.z, rotation.w};
    }
    return result;
}
ItemResult PropertyColor(const ItemOptions& options, std::array<float, 4>& value) {
    return DrawProperty(options, [&](const char* label) {
        return ImGui::ColorEdit4(label, value.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaPreviewHalf |
                                 ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_PickerHueWheel);
    });
}
}
