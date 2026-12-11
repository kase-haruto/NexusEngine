#include "Editor/Core/EditorWorkspace.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/ReflectedPropertyEditor.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Runtime/Scene/Components/NameComponent.h"
#include <algorithm>
#include <map>
#include <tuple>

namespace NexusEngine {
void EditorWorkspace::DrawRuntimeChanges(const EditorContext& context) {
    if(!confirmPlayStop_ && (!showRuntimeChanges_ || !session_.IsPlaying())) {
        return;
    }
    auto& changes = runtimeProperties_.RuntimeChanges();
    const auto title = text_.Label(confirmPlayStop_ ? "runtimeEdit.applyTitle" : "runtimeEdit.title",
        confirmPlayStop_ ? "ApplyRuntimeChanges" : "RuntimeChanges");
    const bool modal = confirmPlayStop_;
    if(modal && !ImGui::IsPopupOpen(title.c_str())) {
        ImGui::OpenPopup(title.c_str());
    }
    ImGui::SetNextWindowSize({620, 420}, ImGuiCond_FirstUseEver);
    const bool visible = modal ? ImGui::BeginPopupModal(title.c_str()) : ImGui::Begin(title.c_str(), &showRuntimeChanges_);
    if(!visible) {
        if(!modal) {
            ImGui::End();
        }
        return;
    }

    // 描画中だけIDから表示名を解決する。Resetの適用は一覧の走査後に行う。
    using ComponentKey = std::tuple<std::string, uint64_t, uint64_t>;
    std::map<std::pair<uint64_t, uint64_t>, std::map<ComponentKey, std::vector<size_t>>> groups;
    std::vector<const char*> blocked;
    blocked.reserve(changes.size());
    size_t selected = 0;
    for(size_t i = 0; i < changes.size(); ++i) {
        const auto& item = changes[i];
        const auto& handle = item.handle;
        groups[{handle.entity.high, handle.entity.low}][{handle.type, handle.instance.high, handle.instance.low}].push_back(i);
        blocked.push_back(runtimeProperties_.RuntimeApplyBlock(item));
        selected += item.selected && !blocked.back();
    }
    ImGui::Text(text_.Text("runtimeEdit.summary").c_str(), groups.size(), changes.size(), selected);
    UI::SearchBar("RuntimeChangesSearch", runtimeChangeSearch_, text_.Text("details.search").c_str(),
        ImGui::GetContentRegionAvail().x);
    const auto button = [&](const char* key) { return ImGui::Button(text_.Text(key).c_str()); };
    const bool selectAll = button("runtimeEdit.selectAll");
    ImGui::SameLine();
    const bool deselectAll = button("runtimeEdit.deselectAll");
    if(selectAll || deselectAll) {
        for(size_t i = 0; i < changes.size(); ++i) {
            changes[i].selected = selectAll && !blocked[i];
        }
    }
    std::optional<PropertyHandle> reset;
    const float reserve = modal ? ImGui::GetFrameHeightWithSpacing() : 0.f;
    if(ImGui::BeginChild("RuntimeChangesList", {0, -reserve})) {
        for(const auto& [id, components] : groups) {
            const auto& first = changes[components.begin()->second.front()].handle;
            auto* level = context.DetailsLevel();
            auto entity = level ? level->FindEntity(first.entity) : Entity{};
            if(!entity.IsAlive() && session_.GetLevel()) {
                entity = session_.GetLevel()->FindEntity(first.entity);
            }
            const auto* name = entity.GetComponent<NameComponent>();
            const auto entityKey = std::to_string(id.first) + ":" + std::to_string(id.second);
            const auto& recordedName = changes[components.begin()->second.front()].entityName;
            const auto entityName = name ? name->name : recordedName.empty() ? entityKey : recordedName;
            ImGui::PushID(entityKey.c_str());
            const auto groupCheckbox = [&](const auto& indices) {
                const auto eligible = [&](size_t i) { return !blocked[i]; };
                const bool any = std::ranges::any_of(indices, eligible);
                bool checked = any && std::ranges::all_of(indices, [&](size_t i) {
                    return !eligible(i) || changes[i].selected;
                });
                ImGui::BeginDisabled(!any);
                if(ImGui::Checkbox("##GroupInclude", &checked)) {
                    for(size_t i : indices) {
                        if(eligible(i)) {
                            changes[i].selected = checked;
                        }
                    }
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
            };
            std::vector<size_t> entityItems;
            for(const auto& [type, indices] : components) {
                entityItems.insert(entityItems.end(), indices.begin(), indices.end());
            }
            groupCheckbox(entityItems);
            if(ImGui::TreeNodeEx("Entity", ImGuiTreeNodeFlags_DefaultOpen, "%s", entityName.c_str())) {
                for(const auto& [key, indices] : components) {
                    const auto& [typeId, instanceHigh, instanceLow] = key;
                    const auto* type = types_.Find(typeId);
                    auto componentName = type ? text_.Text(type->labelKey) : typeId;
                    const auto componentId = typeId + ":" + std::to_string(instanceHigh) + ":" + std::to_string(instanceLow);
                    if(instanceHigh || instanceLow) {
                        componentName += " [" + std::to_string(instanceLow) + "]";
                    }
                    ImGui::PushID(componentId.c_str());
                    groupCheckbox(indices);
                    if(ImGui::TreeNodeEx("Component", ImGuiTreeNodeFlags_DefaultOpen, "%s", componentName.c_str())) {
                        for(size_t i : indices) {
                            auto& item = changes[i];
                            auto propertyName = item.handle.property;
                            if(type) {
                                const auto property = std::ranges::find(type->properties, propertyName, &PropertyDescriptor::id);
                                if(property != type->properties.end()) {
                                    propertyName = text_.Text(property->labelKey);
                                }
                            }
                            const auto searchable = entityName + " " + componentName + " " + propertyName;
                            if(!runtimeChangeSearch_.empty() && searchable.find(runtimeChangeSearch_) == searchable.npos) {
                                continue;
                            }
                            ImGui::PushID(static_cast<int>(i));
                            const auto* reason = blocked[i];
                            ImGui::BeginDisabled(reason != nullptr);
                            ImGui::Checkbox("##Include", &item.selected);
                            if(reason && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                ImGui::SetTooltip("%s", text_.Text(reason).c_str());
                            }
                            ImGui::SameLine();
                            ImGui::TextWrapped("%s   %s  →  %s", propertyName.c_str(),
                                FormatRuntimeValue(item.original.value_or(item.initial)).c_str(), FormatRuntimeValue(item.accepted).c_str());
                            ImGui::EndDisabled();
                            if(!modal) {
                                ImGui::SameLine();
                            }
                            if(!modal && UI::IconButton("runtime.reset", text_.Text("runtimeEdit.reset").c_str(),
                                !runtimeProperties_.RuntimeEditBlock(item.handle))) {
                                reset = item.handle;
                            }
                            ImGui::PopID();
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    if(reset && !runtimeProperties_.ResetRuntimeChange(*reset)) {
        notifications_.Push(text_.Text("edit.rejected"), true);
    }
    if(!modal) {
        ImGui::End();
        return;
    }

    selected = 0;
    for(size_t i = 0; i < changes.size(); ++i) {
        selected += changes[i].selected && !blocked[i];
    }
    if(button("runtimeEdit.cancel")) {
        std::erase_if(changes, [](const auto& change) {
            return change.capturedDynamicMaterial;
        });
        confirmPlayStop_ = false;
        exitAfterPlay_ = false;
        if(resumePlayOnCancel_) {
            session_.TogglePause();
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if(button("runtimeEdit.discard")) {
        ImGui::CloseCurrentPopup();
        FinishPlayStop();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!confirmPlayStop_ || selected == 0);
    if(button(selected == changes.size() ? "runtimeEdit.applyAll" : "runtimeEdit.applySelected")) {
        if(runtimeProperties_.ApplyRuntimeChanges()) {
            ImGui::CloseCurrentPopup();
            FinishPlayStop();
        } else {
            notifications_.Push(text_.Text("edit.rejected"), true);
        }
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

}
