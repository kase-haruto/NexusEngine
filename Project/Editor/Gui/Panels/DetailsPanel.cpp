#include "DetailsPanel.h"
#include "Editor/Gui/ContentBrowser/ContentAssetInspector.h"
#include "Editor/Gui/ComponentBrowser/RemoveComponentMenu.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/SceneEditService.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Gui/ReflectedPropertyEditor.h"
#include "Editor/Gui/Widgets/SourceAttachment.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Tools/Project/SourceCodeEditor.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Runtime/Scene/Components/ScriptComponent.h"

namespace NexusEngine {
namespace {
// 表示だけ短くし、型の識別や保存には従来の完全名を使う。
std::string ShortScriptName(std::string_view name) {
    const auto separator = name.find_last_of(".+");
    return std::string(name.substr(separator == name.npos ? 0 : separator + 1));
}
}

DetailsPanel::DetailsPanel(const PropertyCategoryRegistry& registry, EditorSettingsStore* settings)
    : componentBrowser_(settings), categories_(registry) {
}
////////////////////////////////////////////////////////////////////////////////////////////
// 名前とComponent追加を常時表示し、設定項目は登録済みカテゴリへ委譲する。
////////////////////////////////////////////////////////////////////////////////////////////
void DetailsPanel::Draw(const EditorContext& context) {
    if (UI::DrawContentAssetInspector(context)) {
        return;
    }
    auto* level = context.session.GetLevel();
    auto id = context.selection.Primary();
    auto entity = level ? level->FindEntity(id) : Entity{};
    if(!entity.IsAlive()) {
        componentBrowser_.Draw(context);
        categories_.Draw(context);
        return;
    }
    if(context.selection.All().size() > 1) ImGui::TextUnformatted(context.text.Text("selection.multiple").c_str());
    // 別Entityの同じPropertyへ入力中のImGui状態を引き継がない。
    const auto entityId = std::to_string(id.high) + ":" + std::to_string(id.low);
    ImGui::PushID(entityId.c_str());
    DrawReflectedProperty(context, "Name", "name");
    // 常設drop領域にして、Componentの内部Propertyへ誤ってソースを渡さない。
    ImGui::Selectable(context.text.Label("source.drop", "SourceAttachment").c_str(), false);
    auto multipleAttachments = UI::AcceptMultipleSourceAttachments(context);
    auto attach = UI::AcceptSourceAttachment(context);
    bool detach = false;
    std::string detachType;
    PersistentId detachInstance;
    bool independentAttach=false;
    const auto* scriptComponent = context.types.Find("Script");
    const bool hasScript = scriptComponent && scriptComponent->contains(entity);
    // Script参照を安定型IDから表示名へ解決する。内部IDを手入力せず、登録済み型から選択する。
    const auto selectedScript = context.text.Text("script.add");
    ImGui::BeginDisabled(context.session.IsPlaying());
    if(ImGui::BeginCombo(context.text.Label("script.reference", "ScriptReference").c_str(), selectedScript.c_str())) {
        if(context.sourceCreation && context.sourceCreation->Available()) {
            ImGui::BeginDisabled(!context.sourceCreation->CanCreate());
            if(ImGui::Selectable(context.text.Text("script.createNew").c_str(), showScriptCreation_, ImGuiSelectableFlags_NoAutoClosePopups)) {
                showScriptCreation_ = !showScriptCreation_;
                scriptError_.clear();
            }
            if(showScriptCreation_) {
                ImGui::InputText(context.text.Text("source.create.name").c_str(), newScriptName_.data(), newScriptName_.size());
                if(ImGui::Button(context.text.Text("script.createAttach").c_str())) {
                    auto modules = context.sourceCreation->Modules(false);
                    if(!modules) {
                        scriptError_ = modules.error().GetMessageText();
                    } else if(!modules->empty()) {
                        const auto selection = context.selection.All();
                        SourceCreationTarget target{{selection.begin(), selection.end()}, context.session.Generation()};
                        auto result = context.sourceCreation->Create(modules->front(), newScriptName_.data(), {}, std::move(target));
                        if(result) {
                            showScriptCreation_ = false;
                            newScriptName_.fill(0);
                            ImGui::CloseCurrentPopup();
                        } else {
                            scriptError_ = result.error().GetMessageText();
                        }
                    }
                }
                if(!scriptError_.empty()) {
                    ImGui::TextWrapped("%s", scriptError_.c_str());
                }
            }
            ImGui::EndDisabled();
            ImGui::Separator();
        }
        UI::SearchBar("ScriptTypeSearch", scriptSearch_, context.text.Text("search").c_str());
        for(const auto& [typeId, type] : context.types.Types()) {
            if(!typeId.starts_with("ManagedScript:") || !type.add) continue;
            const auto label = context.text.Text(type.labelKey);
            const auto display = type.editor.displayName.empty() ? ShortScriptName(label) : context.text.Text(type.editor.displayName);
            if(!scriptSearch_.empty() && label.find(scriptSearch_) == std::string::npos &&
               display.find(scriptSearch_) == std::string::npos) {
                continue;
            }
            if(ImGui::Selectable((display + "###" + typeId).c_str(), type.contains(entity))) {
                attach = typeId;
                independentAttach = true;
            }
            ImGui::SetItemTooltip("%s", label.c_str());
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if(context.sourceCreation && !context.sourceCreation->ErrorText().empty()) {
        ImGui::TextWrapped("%s", context.sourceCreation->ErrorText().c_str());
    }
    bool pendingScript = false;
    if(const auto* scripts = entity.GetComponent<ScriptComponent>()) {
        scripts->ForEachScript([&](const auto& slot) {
            if(!slot.scriptType.empty() && !context.types.Find("ManagedScript:" + slot.scriptType)) {
                pendingScript = true;
                ImGui::TextWrapped("%s: %s", context.text.Text("script.pendingBuild").c_str(), slot.scriptType.c_str());
            }
        });
    }
    if(pendingScript && context.sourceCreation && context.sourceCreation->Available()) {
        ImGui::BeginDisabled(!context.sourceCreation->CanCreate());
        if(ImGui::Button(context.text.Text("script.build").c_str())) {
            context.commands.Execute("project.buildGeneratedScript");
        }
        ImGui::EndDisabled();
    }
    // 各Typeは同じ共通Descriptorで描画・解除する。別のC# Inspectorは作らない。
    for(const auto& [typeId, type] : context.types.Types()) {
        if(!typeId.starts_with("ManagedScript:") || !type.contains(entity)) continue;
        ImGui::PushID(typeId.c_str());
        const auto slots=type.instances ? type.instances(entity) : std::vector<PersistentId>{{}};
        const auto fullName = context.text.Text(type.labelKey);
        const auto display = type.editor.displayName.empty() ? ShortScriptName(fullName) : context.text.Text(type.editor.displayName);
        for(size_t slotIndex = 0; slotIndex < slots.size(); ++slotIndex) {
            const auto slot = slots[slotIndex];
            const auto slotKey = std::to_string(slot.high) + ":" + std::to_string(slot.low);
            ImGui::PushID(slotKey.c_str());
            const auto label = display + (slots.size() > 1 ? " #" + std::to_string(slotIndex + 1) : "");
            ImGui::TextWrapped("%s", label.c_str());
            ImGui::SetItemTooltip("%s", fullName.c_str());

            // 名前を別行に置き、狭いDetailsでも操作ボタンの幅を確保する。
            const auto rowWidth = ImGui::GetContentRegionAvail().x;
            const auto detachLabel = context.text.Text("script.detach");
            ImGui::BeginDisabled(context.session.IsPlaying());
            if(ImGui::SmallButton(detachLabel.c_str())) {
                detachType = typeId;
                detachInstance = slot;
            }
            ImGui::EndDisabled();
            if(context.sources) {
                for(const auto& file : type.sourceFiles) {
                    const auto candidate = std::filesystem::path(ConvertString(file));
                    const auto resolved = candidate.is_absolute() ? candidate : context.sources->Root() / candidate;
                    if(!SourceFileActions::Contains(context.sources->Root(), resolved)) {
                        continue;
                    }
                    const auto openLabel = context.text.Text("script.open");
                    const auto& style = ImGui::GetStyle();
                    const auto buttonsWidth = ImGui::CalcTextSize(detachLabel.c_str()).x +
                        ImGui::CalcTextSize(openLabel.c_str()).x + style.FramePadding.x * 4 + style.ItemSpacing.x;
                    if(buttonsWidth <= rowWidth) {
                        ImGui::SameLine();
                    }
                    if(ImGui::SmallButton(openLabel.c_str())) {
                        if(const auto opened = SourceCodeEditor::OpenFile(resolved); !opened) {
                            NEXUS_LOG_ERROR("Details", opened.error().GetMessageText());
                        }
                    }
                    break;
                }
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::BeginDisabled(!hasScript || context.session.IsPlaying());
    if(ImGui::Button(context.text.Label("script.detachAll", "DetachScript").c_str())) detach = true;
    ImGui::EndDisabled();
    ImGui::BeginDisabled(context.session.IsPlaying());
    if(ImGui::Button(context.text.Label("edit.addComponent", "AddComponentButton").c_str())) {
        componentBrowser_.Open(context);
    }
    ImGui::EndDisabled();
    if(componentBrowser_.Draw(context)) {
        // 既存追加サービスはSceneを交換するため、このframeのEntity参照を使い終える。
        ImGui::PopID();
        return;
    }
    ImGui::Separator();
    if(DrawRemoveComponentMenu(context)) {
        // 解除もWorldを交換するため、このframeでは古いEntityを参照しない。
        ImGui::PopID();
        return;
    }
    categories_.Draw(context);
    ImGui::PopID();
    if(detach) { if(!context.sceneEdits.DetachScripts()) NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected")); return; }
    if(!detachType.empty()) {
        const auto* type = context.types.Find(detachType);
        if(!type || !context.sceneEdits.DetachScript(*type,detachInstance)) NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
        return;
    }
    if (!multipleAttachments.empty()) {
        std::vector<const TypeDescriptor *> types;
        for (const auto &typeId : multipleAttachments) {
            types.push_back(context.types.Find(typeId));
        }
        if (!context.sceneEdits.AddComponents(types, context.selection.All())) {
            NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
        }
        return;
    }
    if(attach) {
        const auto* type = context.types.Find(*attach);
        if(independentAttach && type && type->addInstance) {
            if(!context.sceneEdits.AddScriptInstance(*type)) NEXUS_LOG_WARNING("Details",context.text.Text("edit.rejected"));
            return;
        }
        // 同じ型を再dropした場合は履歴も警告も増やさない。
        if(type && std::ranges::all_of(context.selection.All(),
            [&](PersistentId selected) { return type->contains(level->FindEntity(selected)); })) return;
        if(!type || !context.sceneEdits.AddComponent(*type))
            NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
    }
}
}
