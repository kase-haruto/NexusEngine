#include "PropertyCategoryView.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/InspectorPinState.h"
#include <algorithm>

namespace NexusEngine {
namespace {
std::string CategoryIconKey(const std::string& id) {
    if(id == "CurveBinding") return "asset_curve";
    if(id == "KeyframeAnimation") return "details.Animation";
    if(id == "SkeletalAnimation") return "asset_animation";
    return "details." + id;
}
}
////////////////////////////////////////////////////////////////////////////////////////////
// Entityの生ポインタを保存せず、毎frameカテゴリの可用性と主選択IDを解決する。
////////////////////////////////////////////////////////////////////////////////////////////
void PropertyCategoryView::Draw(const EditorContext& context) {
    const auto available = registry_.Available(context);
    if(available.empty()) {
        activeCategoryId_.clear();
        ImGui::TextWrapped("%s", context.text.Text("properties.empty").c_str()); return;
    }
    if(std::ranges::none_of(available, [&](auto* category) { return category->id == activeCategoryId_; }))
        activeCategoryId_ = available.front()->id;
    const auto id = context.selection.Primary();
    const auto scope = std::to_string(context.session.Generation()) + ":" + std::to_string(id.high) + ":" + std::to_string(id.low);
    ImGui::PushID(scope.c_str());
    const float side = ImGui::GetFrameHeight() * 1.15f;
    if(ImGui::BeginTable("PropertiesLayout", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("Navigation", ImGuiTableColumnFlags_WidthFixed, side + ImGui::GetStyle().CellPadding.x);
        ImGui::TableSetupColumn("Page", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow(); ImGui::TableSetColumnIndex(0);
        if(ImGui::BeginChild("CategoryNavigation", {0, 0})) {
            for(const auto* category : available) {
                ImGui::PushID(category->id.c_str());
                const bool selected = category->id == activeCategoryId_;
                const auto origin = ImGui::GetCursorScreenPos();
                ImGui::PushStyleColor(ImGuiCol_Button, selected ?
                    ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive) : ImVec4(0, 0, 0, 0));
                if(ImGui::Button("##category", {side, side})) {
                    context.DetailsProperties().Commit();
                    activeCategoryId_ = category->id;
                }
                ImGui::PopStyleColor();
                if (selected) {
                    UI::DrawSelectionIndicator();
                }
                if(const auto* texture = UI::FindEditorIcon(CategoryIconKey(category->id))) {
                    const float inset = side * .2f;
                    const auto region = UI::ResolveEditorIconRegion(*texture, side - 2 * inset);
                    ImGui::GetWindowDrawList()->AddImage(*texture,
                        {origin.x + inset, origin.y + inset}, {origin.x + side - inset, origin.y + side - inset},
                        region.uv0, region.uv1, ImGui::GetColorU32(region.tint));
                }
                else if(category->drawIcon) category->drawIcon(*ImGui::GetWindowDrawList(), origin, side, ImGui::GetColorU32(ImGuiCol_Text));
                else ImGui::GetWindowDrawList()->AddCircle({origin.x + side / 2, origin.y + side / 2}, side * .22f, ImGui::GetColorU32(ImGuiCol_Text));
                if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", context.text.Text(category->labelKey).c_str());
                ImGui::PopID();
            }
        }
        ImGui::EndChild(); ImGui::TableSetColumnIndex(1);
        const auto pageId = "PropertyPage/" + activeCategoryId_;
        if(ImGui::BeginChild(pageId.c_str(), {0, 0})) {
            for(const auto* category : available) if(category->id == activeCategoryId_) {
                ImGui::PushID(category->id.c_str());
                const auto icon = CategoryIconKey(category->id);
                UI::IconSectionHeading(UI::FindEditorIcon(icon) ? std::string_view(icon) : std::string_view{},
                    context.text.Text(category->labelKey));
                // 外部登録ページの独自命令がWorkspace選択を使う場合も、誤対象へ送らない。
                // 組み込みページは固定Selectionへ対応済み。未監査の拡張は選択一致時だけ描画する。
                constexpr std::string_view known[] = {"Object", "Rendering", "Material", "Camera", "Light", "Sky", "Fog",
                    "SkyAtmosphere", "SkyLight", "ExponentialHeightFog", "Other", "CurveBinding", "KeyframeAnimation", "SkeletalAnimation"};
                if (InspectorMatchesWorkspaceSelection(context) ||
                    std::ranges::find(known, category->id) != std::ranges::end(known)) {
                    category->drawPage(context);
                } else {
                    ImGui::TextWrapped("%s", context.text.Text("details.pinnedCommand").c_str());
                }
                ImGui::PopID(); break;
            }
        }
        ImGui::EndChild(); ImGui::EndTable();
    }
    ImGui::PopID();
}
}
