#include "DetailsPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/ContentBrowser/ContentAssetInspector.h"
#include "Editor/Gui/ContentBrowser/PinnedAssetInspector.h"
#include "Editor/Gui/Widgets/InspectorPinState.h"
#include "Editor/Gui/ComponentBrowser/RemoveComponentMenu.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/SceneEditService.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Gui/ReflectedPropertyEditor.h"
#include "Editor/Gui/Widgets/SourceAttachment.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/InspectorSummary.h"
#include "Editor/Gui/Widgets/EntityAssetReveal.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Tools/Project/SourceCodeEditor.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Runtime/Scene/Components/ScriptComponent.h"
#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include "Runtime/Scene/Components/NameComponent.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/AssetCatalog.h"

namespace NexusEngine {
namespace {
// 表示だけ短くし、型の識別や保存には従来の完全名を使う。
std::string ShortScriptName(std::string_view name) {
    const auto separator = name.find_last_of(".+");
    return std::string(name.substr(separator == name.npos ? 0 : separator + 1));
}
}

DetailsPanel::DetailsPanel(const PropertyCategoryRegistry& registry, EditorSettingsStore* settings, const ProjectContext* project)
    : pin_(std::make_unique<InspectorPinState>()), componentBrowser_(settings), categories_(registry), project_(project) {
}
DetailsPanel::~DetailsPanel() = default;
////////////////////////////////////////////////////////////////////////////////////////////
// 名前とComponent追加を常時表示し、設定項目は登録済みカテゴリへ委譲する。
////////////////////////////////////////////////////////////////////////////////////////////
void DetailsPanel::Draw(const EditorContext& inputContext) {
    // 固定の失効は描画前に判定し、旧Entity/Asset向けの操作を次の対象へ誤適用しない。
    if (!pin_->Validate(inputContext)) {
        pinNotice_ = true;
    }
    const bool assetDisplayed = inputContext.browser && !ImGui::GetDragDropPayload() &&
        inputContext.browser->SelectionActive(inputContext.selection.Revision());
    const auto mode = inputContext.session.IsPaused() ? "runtimeEdit.pause" :
        inputContext.runtimeProperties ? "runtimeEdit.play" : "runtimeEdit.edit";
    if(inputContext.runtimeProperties) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
        UI::EditorInlineIcon(inputContext.session.IsPaused() ? "play.pause" : "play.start");
        ImGui::TextUnformatted(inputContext.text.Text(mode).c_str());
        ImGui::PopStyleColor();
    } else {
        ImGui::TextDisabled("%s", inputContext.text.Text(mode).c_str());
    }
    const bool wasPinned = pin_->Kind() != InspectorPinKind::None;
    ImGui::SameLine();
    if (UI::IconButton(wasPinned ? "details.unpin" : "details.pin", inputContext.text.Label(wasPinned ? "details.unpin" : "details.pin", "PinDetails").c_str(),
            wasPinned || pin_->CanCapture(inputContext, assetDisplayed), wasPinned)) {
        inputContext.DetailsProperties().Commit();
        if (wasPinned) {
            pin_->Clear();
            pinNotice_ = false;
        } else {
            pinNotice_ = !pin_->Capture(inputContext, assetDisplayed);
        }
    }
    if (pin_->Kind() != InspectorPinKind::None) {
        ImGui::SameLine();
        ImGui::TextUnformatted(inputContext.text.Text("details.pinned").c_str());
    } else if (pinNotice_) {
        ImGui::TextWrapped("%s", inputContext.text.Text("details.pinInvalid").c_str());
    }
    // 他のPanelやContent Browserの選択を変更しない。Inspectorの参照だけを差し替える。
    // 既存EditorContextの全サービスを保持し、Component・Asset・Undoは共通所有者へ送る。
    const bool entitiesPinned = pin_->Kind() == InspectorPinKind::Entities;
    EditorContext context{
        inputContext.session, entitiesPinned ? pin_->Selection() : inputContext.selection,
        inputContext.properties, inputContext.types, inputContext.drawers, inputContext.text, inputContext.commands,
        inputContext.sceneEdits, inputContext.assets, inputContext.sources, inputContext.collisionLayers,
        inputContext.content, inputContext.curves, inputContext.browser, inputContext.sourceCreation,
        propertySearch_, inputContext.editorInput, inputContext.viewport, inputContext.runtimeProperties
    };
    if(context.runtimeProperties && !context.runtimeProperties->RuntimeChanges().empty()) {
        ImGui::SameLine();
        ImGui::Text("%zu", context.runtimeProperties->RuntimeChanges().size());
        ImGui::SameLine();
        if(UI::IconButton("runtime.changes", context.text.Text("runtimeEdit.title").c_str())) {
            context.commands.Execute("runtimeEdit.open");
        }
    }
    ImGui::BeginDisabled(context.runtimeProperties != nullptr);
    bool assetSelected = false;
    if (pin_->Kind() == InspectorPinKind::Assets) {
        if (!UI::DrawPinnedContentAssetInspector(context, pin_->Files(), pin_->Mode(), pin_->Metadata())) {
            pin_->Clear();
            pinNotice_ = true;
        }
        ImGui::EndDisabled();
        return;
    } else if (!entitiesPinned) {
        assetSelected = UI::DrawContentAssetInspector(context);
    }
    ImGui::EndDisabled();
    if(assetSelected) {
        return;
    }
    if (context.browser) {
        // 実InspectorがEntityへ切り替わった時だけ撮影を停止。固定Assetは表示を維持する。
        context.browser->selectedModelPreviewTarget.clear();
    }
    auto* level = context.DetailsLevel();
    auto id = context.selection.Primary();
    auto entity = level ? level->FindEntity(id) : Entity{};
    if(!entity.IsAlive()) {
        componentBrowser_.Draw(context);
        categories_.Draw(context);
        return;
    }
    // 選択Entityの実名と、TypeRegistryで現在保持する追加Componentのみを要約する。
    // 値の編集は従来どおり下のName/Reflectionへ委譲して履歴経路を分けない。
    const auto* entityName = entity.GetComponent<NameComponent>();
    const bool prefab = entity.HasComponent<PrefabInstanceComponent>();
    std::string summaryIcon = prefab ? "asset_prefab" : "details.Object";
    std::string summaryType = prefab ? context.text.Text("asset.prefab") : context.text.Text("outliner.entity");
    size_t typeCount = 0;
    for (const auto& [typeId, type] : context.types.Types()) {
        if (!type.contains || (!type.add && !type.addInstance && !type.remove) ||
            !type.contains(entity) || typeId == "Name" || typeId == "Transform") {
            continue;
        }
        if (typeCount == 0 && !prefab) {
            summaryIcon = type.editor.icon.empty() ? "component.Default" : type.editor.icon;
            summaryType = context.text.Text(type.editor.displayName.empty() ? type.labelKey : type.editor.displayName);
        }
        ++typeCount;
    }
    if (typeCount > 0) {
        summaryType += "  /  " + std::to_string(typeCount) + " " + context.text.Text("details.componentTypes");
    }
    if (context.selection.All().size() > 1) {
        summaryType += "  /  " + std::to_string(context.selection.All().size()) + " " + context.text.Text("details.selected");
    }
    UI::InspectorSummary(summaryIcon, entityName && !entityName->name.empty() ? entityName->name : context.text.Text("outliner.entity"), summaryType);
    if (const auto* render = entity.GetComponent<PrimitiveRenderComponent>()) {
        UI::DrawEntityAssetReveal(context, *render);
    }
    if(const auto* link = entity.GetComponent<PrefabInstanceComponent>(); link && context.content) {
        const auto& assets = context.content->Root();
        const auto revision = context.content->Revision();
        if(prefabAsset_ != link->assetId || prefabRoot_ != assets || prefabRevision_ != revision) {
            prefabError_.clear();
            prefabAsset_ = link->assetId;
            prefabRoot_ = assets;
            prefabRevision_ = revision;
            const auto path = ResolveAssetIdentity(assets, link->assetId);
            prefabFile_ = path && path->extension() == ".nxprefab" ? *path : std::filesystem::path{};
        }
        UI::EditorInlineIcon("asset_prefab");
        const auto name = prefabFile_.empty() ? context.text.Text("prefab.missing") : AssetCatalog::Utf8(prefabFile_.stem());
        ImGui::TextWrapped("%s", name.c_str());
        if(ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", link->assetId.c_str());
        }
        const bool canLocate = !prefabFile_.empty() && context.browser;
        if(UI::IconButton("open", context.text.Label("prefab.open", "DetailsOpenPrefab").c_str(),
            canLocate && !context.session.IsPlaying() && context.browser->openPrefab)) {
            context.browser->openPrefab(prefabFile_);
        }
        ImGui::SameLine();
        if(UI::IconButton("asset_prefab", context.text.Label("prefab.selectAsset", "DetailsSelectPrefab").c_str(), canLocate)) {
            context.browser->revealAsset = prefabFile_;
            if(context.browser->showBrowser) {
                context.browser->showBrowser();
            }
        }
        ImGui::SameLine();
        if(UI::IconButton("edit.delete", context.text.Label("prefab.unpack", "DetailsUnpackPrefab").c_str(),
            !context.session.IsPlaying())) {
            context.sceneEdits.UnpackPrefab(id);
            return;
        }
        if (!prefabFile_.empty() && !context.session.IsPlaying()) {
            using Update = PrefabSerializer::Update;
            const std::pair<const char*, Update> operations[] = {{"prefab.refresh", Update::Refresh},
                {"prefab.apply", Update::Apply}, {"prefab.revert", Update::Revert}};
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            bool previous = false;
            for (const auto& [label, operation] : operations) {
                const auto title = context.text.Text(label);
                const float required = ImGui::CalcTextSize(title.c_str()).x + ImGui::GetStyle().FramePadding.x * 2;
                if (previous && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + required <= right) {
                    ImGui::SameLine();
                }
                const float width = std::min(required, std::max(1.f, ImGui::GetContentRegionAvail().x));
                previous = true;
                if (!ImGui::Button(title.c_str(), {width, 0.f})) {
                    ImGui::SetItemTooltip("%s", title.c_str());
                    continue;
                }
                const auto result = context.sceneEdits.UpdatePrefab(assets, id, operation);
                prefabError_ = result ? std::string{} : result.error().GetMessageText();
                if (result) {
                    if (operation == Update::Apply) {
                        context.content->Refresh();
                        if (context.assets) {
                            context.assets->RefreshPreviews(false);
                        }
                    }
                }
                // 編集transactionがSceneを交換するため、このframeでは旧Entityを参照しない。
                return;
            }
            if (!prefabError_.empty()) {
                ImGui::TextWrapped("%s", prefabError_.c_str());
            }
        }
        ImGui::Separator();
    }
    const auto componentActions = [&] {
        for (const auto& [typeId, type] : context.types.Types()) {
            if (!type.contains || !type.contains(entity) || type.properties.empty() || typeId == "Script") {
                continue;
            }
            const auto instances = type.instances ? type.instances(entity) : std::vector<PersistentId>{{}};
            for (size_t index = 0; index < instances.size(); ++index) {
                const auto key = typeId + ":" + std::to_string(index);
                ImGui::PushID(key.c_str());
                UI::EditorInlineIcon(type.editor.icon.empty() ? "component.Default" : type.editor.icon);
                auto name = context.text.Text(type.editor.displayName.empty() ? type.labelKey : type.editor.displayName);
                if (type.instances) {
                    name += " #" + std::to_string(index + 1);
                }
                if (ImGui::BeginMenu(name.c_str())) {
                    DrawComponentValueActions(context, typeId, instances[index]);
                    ImGui::EndMenu();
                }
                ImGui::PopID();
            }
        }
    };
    const float toolbarRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const bool workspaceMatches = InspectorMatchesWorkspaceSelection(context);
    const auto focusLabel = context.text.Label(workspaceMatches ? "viewport.focus" : "details.pinnedCommand", "DetailsFocus");
    if (UI::IconButton("viewport.cameraTools", focusLabel.c_str(),
                        workspaceMatches && context.commands.CanExecute("viewport.focus"))) {
        context.commands.Execute("viewport.focus");
    }
    ImGui::SameLine();
    if (UI::IconButton("component.Default", context.text.Label("details.componentActions", "ComponentActions").c_str())) {
        ImGui::OpenPopup("ComponentValueActions");
    }
    const float actionsRight = ImGui::GetItemRectMax().x;
    if (ImGui::BeginPopup("ComponentValueActions")) {
        componentActions();
        ImGui::EndPopup();
    }
    const auto entityId = std::to_string(id.high) + ":" + std::to_string(id.low);
    const auto& toolbarStyle = ImGui::GetStyle();
    const float compactWidth = ImGui::GetFontSize() + toolbarStyle.FramePadding.x * 2;
    if (toolbarRight - actionsRight - toolbarStyle.ItemSpacing.x >= compactWidth) {
        ImGui::SameLine();
    }
    ImGui::PushID(entityId.c_str());
    const bool removed = DrawRemoveComponentMenu(context, true);
    ImGui::PopID();
    if (removed) {
        return;
    }
    const float removeRight = ImGui::GetItemRectMax().x;
    const auto addLabel = context.text.Label("edit.addComponent", "AddComponentButton");
    const float iconButtonWidth = ImGui::GetFontSize() + toolbarStyle.FramePadding.x * 2;
    const float addWidth = ImGui::CalcTextSize(addLabel.c_str(), nullptr, true).x +
        iconButtonWidth + toolbarStyle.ItemInnerSpacing.x;
    const float remaining = toolbarRight - removeRight - toolbarStyle.ItemSpacing.x;
    bool add = false;
    const bool textButton = remaining >= addWidth || ImGui::GetContentRegionAvail().x >= addWidth;
    if (textButton) {
        if (remaining >= addWidth) {
            ImGui::SameLine();
        }
        // ###AddComponentButtonは従来のIconButtonと同じID。文字の見える幅では主操作を明示する。
        ImGui::BeginDisabled(context.session.IsPlaying());
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        add = UI::IconTextButton("add", addLabel.c_str());
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    } else {
        if (remaining >= iconButtonWidth) {
            ImGui::SameLine();
        }
        add = UI::IconButton("add", addLabel.c_str(), !context.session.IsPlaying());
    }
    if (add) {
        componentBrowser_.Open(context);
    }
    if (componentBrowser_.Draw(context)) {
        return;
    }
    const float searchWidth = ImGui::GetContentRegionAvail().x;
    const bool clearAlongside = searchWidth > iconButtonWidth + toolbarStyle.ItemSpacing.x + ImGui::GetFontSize() * 3;
    UI::SearchBar("DetailsPropertySearch", propertySearch_, context.text.Text("details.search").c_str(),
        std::max(1.f, searchWidth - (clearAlongside ? iconButtonWidth + toolbarStyle.ItemSpacing.x : 0.f)));
    if (clearAlongside) {
        ImGui::SameLine();
    }
    if (UI::IconButton("delete", context.text.Label("details.clearSearch", "ClearPropertySearch").c_str(), !propertySearch_.empty())) {
        propertySearch_.clear();
    }
    context.propertyFilter = propertySearch_;
    if (!propertySearch_.empty()) {
        ImGui::PushID(entityId.c_str()); // 固定の解除で別Entityへ検索中入力を持ち越さない。
        // 検索時はカテゴリを横断して公開Propertyだけを描き、専門ページの操作ボタンは混ぜない。
        size_t matches = 0;
        for (const auto& [typeId, type] : context.types.Types()) {
            if (!type.contains || !type.contains(entity)) {
                continue;
            }
            if (std::ranges::none_of(type.properties, [&](const auto& property) { return MatchesPropertyFilter(context, typeId, property); })) {
                continue;
            }
            UI::IconSectionHeading(type.editor.icon.empty() ? "component.Default" : type.editor.icon,
                                   context.text.Text(type.editor.displayName.empty() ? type.labelKey : type.editor.displayName));
            const auto instances = type.instances ? type.instances(entity) : std::vector<PersistentId>{{}};
            for (size_t index = 0; index < instances.size(); ++index) {
                ImGui::PushID(static_cast<int>(index));
                for (const auto& property : type.properties) {
                    if (MatchesPropertyFilter(context, typeId, property)) {
                        DrawReflectedProperty(context, typeId, property.id, false, instances[index]);
                        ++matches;
                    }
                }
                ImGui::PopID();
            }
            ImGui::Separator();
        }
        if (matches == 0) {
            ImGui::TextDisabled("%s", context.text.Text("details.noMatches").c_str());
        }
        ImGui::PopID();
        return;
    }
    if(context.selection.All().size() > 1) ImGui::TextWrapped("%s", context.text.Text("selection.multiple").c_str());
    // 別Entityの同じPropertyへ入力中のImGui状態を引き継がない。
    ImGui::PushID(entityId.c_str());
    DrawReflectedProperty(context, "Name", "name");
    const auto* scriptComponent = context.types.Find("Script");
    const bool hasScript = scriptComponent && scriptComponent->contains(entity);
    const bool scriptOpen = ImGui::CollapsingHeader(context.text.Label("details.scripts", "DetailsScripts").c_str(),
        hasScript ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
    // スクリプトの追加・個別操作は折り畳めるが、Dropは従来のIDと全幅で常設する。
    // CollapsingHeaderはID stackを追加しないため、入力・ポップアップの識別子を維持する。
    ImGui::Selectable(context.text.Label("source.drop", "SourceAttachment").c_str(), false, ImGuiSelectableFlags_None,
        {std::max(1.f, ImGui::GetContentRegionAvail().x), 0.f});
    auto multipleAttachments = UI::AcceptMultipleSourceAttachments(context);
    auto attach = UI::AcceptSourceAttachment(context);
    ImGui::SetItemTooltip("%s", context.text.Text("source.drop").c_str());
    bool detach = false;
    std::string detachType;
    PersistentId detachInstance;
    bool independentAttach=false;
    if (scriptOpen) {
        // Script参照を安定型IDから表示名へ解決する。内部IDを手入力せず、登録済み型から選択する。
        const auto selectedScript = context.text.Text("script.add");
        ImGui::BeginDisabled(context.session.IsPlaying());
        ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(context.text.Text("script.reference").c_str()).x -
            ImGui::GetStyle().ItemInnerSpacing.x));
        if(ImGui::BeginCombo(context.text.Label("script.reference", "ScriptReference").c_str(), selectedScript.c_str())) {
            if(context.sourceCreation && context.sourceCreation->Available()) {
                ImGui::BeginDisabled(!context.sourceCreation->CanCreate());
                if(ImGui::Selectable(context.text.Text("script.createNew").c_str(), showScriptCreation_, ImGuiSelectableFlags_NoAutoClosePopups)) {
                    showScriptCreation_ = !showScriptCreation_;
                    scriptError_.clear();
                }
                if(showScriptCreation_) {
                    ImGui::InputText(context.text.Text("source.create.name").c_str(), newScriptName_.data(), newScriptName_.size());
                    if(UI::IconTextButton("add", context.text.Text("script.createAttach").c_str())) {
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
                UI::EditorInlineIcon(type.editor.icon.empty() ? "component.Script" : type.editor.icon);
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
            if(UI::IconTextButton("refresh", context.text.Text("script.build").c_str())) {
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
                UI::EditorInlineIcon(type.editor.icon.empty() ? "component.Script" : type.editor.icon);
                ImGui::TextWrapped("%s", label.c_str());
                ImGui::SetItemTooltip("%s", fullName.c_str());
                DrawComponentContextMenu(context, typeId, slot);

                // 名前を別行に置き、狭いDetailsでも操作ボタンの幅を確保する。
                const auto rowWidth = ImGui::GetContentRegionAvail().x;
                const auto detachLabel = context.text.Text("script.detach");
                ImGui::BeginDisabled(context.session.IsPlaying());
                if(UI::IconTextButton("delete", detachLabel.c_str())) {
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
                            ImGui::CalcTextSize(openLabel.c_str()).x + style.FramePadding.x * 4 + style.ItemSpacing.x + (ImGui::GetFontSize() + style.ItemInnerSpacing.x) * 2;
                        if(buttonsWidth <= rowWidth) {
                            ImGui::SameLine();
                        }
                        if(UI::IconTextButton("code_editor", openLabel.c_str())) {
                            if(const auto opened = SourceCodeEditor::OpenFile(resolved, project_); !opened) {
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
        if(UI::IconTextButton("delete", context.text.Label("script.detachAll", "DetachScript").c_str())) detach = true;
        ImGui::EndDisabled();
    } else if (context.sourceCreation && !context.sourceCreation->ErrorText().empty()) {
        // 折り畳み中もSource生成・Buildの失敗は見失わない。
        ImGui::TextWrapped("%s", context.sourceCreation->ErrorText().c_str());
    }
    ImGui::Separator();
    categories_.Draw(context);
    ImGui::PopID();
    if(detach) { if(!context.sceneEdits.DetachScriptsFrom(context.selection.All())) NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected")); return; }
    if(!detachType.empty()) {
        const auto* type = context.types.Find(detachType);
        if(!type || !context.sceneEdits.DetachScriptFrom(*type,context.selection.All(),detachInstance)) NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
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
            if(!context.sceneEdits.AddScriptInstance(*type,context.selection.All())) NEXUS_LOG_WARNING("Details",context.text.Text("edit.rejected"));
            return;
        }
        // 同じ型を再dropした場合は履歴も警告も増やさない。
        if(type && std::ranges::all_of(context.selection.All(),
            [&](PersistentId selected) { return type->contains(level->FindEntity(selected)); })) return;
        if(!type || !context.sceneEdits.AddComponent(*type,context.selection.All()))
            NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
    }
}
}
