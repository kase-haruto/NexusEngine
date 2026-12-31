#include "OutlinerPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/SourceAttachment.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/SceneEditService.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"
#include "Runtime/Scene/Components/RigidBodyComponent.h"
#include "Editor/Services/AssetCatalog.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace NexusEngine {
    namespace {
        constexpr std::pair<uint32_t, const char*> FilterTypes[] = {{OutlinerModel,"outliner.filterModel"},{OutlinerLight,"outliner.filterLight"},
            {OutlinerCamera,"outliner.filterCamera"},{OutlinerPhysics,"outliner.filterPhysics"},{OutlinerPrefab,"asset.prefab"},{OutlinerOther,"outliner.filterOther"}};
    }
    uint32_t ClassifyOutlinerEntity(Entity entity) {
        uint32_t mask = 0;
        if (entity.HasComponent<PrimitiveRenderComponent>()) {
            mask |= OutlinerModel;
        }
        if (entity.HasComponent<DirectionalLightComponent>() || entity.HasComponent<SkyLightComponent>()) {
            mask |= OutlinerLight;
        }
        if (entity.HasComponent<CameraComponent>()) {
            mask |= OutlinerCamera;
        }
        if (entity.HasComponent<ColliderComponent>() || entity.HasComponent<RigidBodyComponent>()) {
            mask |= OutlinerPhysics;
        }
        if (entity.HasComponent<PrefabInstanceComponent>()) {
            mask |= OutlinerPrefab;
        }
        return mask ? mask : static_cast<uint32_t>(OutlinerOther);
    }
    bool MatchesOutlinerFilter(uint32_t types, uint32_t filter, std::string_view name, std::string_view search) {
        return (!filter || (types & filter)) && name.find(search) != std::string_view::npos;
    }
	void OutlinerPanel::Rebuild(Level& level, const TypeRegistry& types) {
		++builds_;
		std::set<std::string> expanded;
		for(const auto& row : rows_)
			if(row.open) expanded.insert(row.key);
		rows_.clear();
		roots_.clear();
		level.GetScene()->ForEach<NameComponent, PersistentIdComponent>([&](Entity entity, const auto& name, const auto& persistent) {
			auto*	   hierarchy = entity.GetComponent<HierarchyComponent>();
			auto	   key		 = std::to_string(persistent.value.high) + ':' + std::to_string(persistent.value.low);
			const bool open		 = expanded.contains(key);
			rows_.push_back({persistent.value, entity.GetId(), hierarchy ? hierarchy->parent : EntityId{}, name.name, std::move(key), {}, open, {},
                entity.HasComponent<PrefabInstanceComponent>()});
            rows_.back().typeMask = ClassifyOutlinerEntity(entity);
			// 必須のName/Transformより、そのObjectの役割を示す追加可能な型を並べる。
			// FactoryやDescriptorをcacheせず、Reload後も値だけで表示できるようにする。
			for (const auto& [id, type] : types.Types()) {
				if (!type.contains || (!type.add && !type.addInstance && !type.remove) || !type.contains(entity)) {
					continue;
				}
				rows_.back().components.push_back({type.editor.icon.empty() ? "component.Default" : type.editor.icon,
					type.editor.displayName.empty() ? type.labelKey : type.editor.displayName, id});
			}
		});
		using Key				  = std::pair<uint32_t, uint32_t>;
		const auto			  key = [](EntityId id) { return Key{id.index, id.generation}; };
		std::map<Key, size_t> indices;
		for(size_t i = 0; i < rows_.size(); ++i) indices[key(rows_[i].local)] = i;
		for(size_t i = 0; i < rows_.size(); ++i) {
			auto parent = indices.find(key(rows_[i].parent));
			if(parent != indices.end())
				rows_[parent->second].children.push_back(i);
			else
				roots_.push_back(i);
		}
		visibleDirty_ = true;
	}
	void OutlinerPanel::RebuildVisible() {
		visible_.clear();
        treeLineRows_.clear();
		visibleDirty_ = false;
        if (!searchText_.empty() || typeFilter_) {
            for (size_t i = 0; i < rows_.size(); ++i) {
                if (MatchesOutlinerFilter(rows_[i].typeMask, typeFilter_, rows_[i].name, searchText_)) {
                    visible_.push_back({i, 0});
                }
            }
            return;
        }
		std::vector<Visible> stack;
		std::vector<bool> visited(rows_.size());
        const auto append = [&](size_t root, size_t depth) {
            stack.push_back({root, depth});
            while (!stack.empty()) {
                auto item = stack.back();
                stack.pop_back();
                if (visited[item.row]) continue;
                visited[item.row] = true;
                visible_.push_back(item);
                if (rows_[item.row].open)
                    for (auto it = rows_[item.row].children.rbegin(); it != rows_[item.row].children.rend(); ++it)
                        stack.push_back({*it, item.depth + 1});
            }
        };
        std::map<std::string_view, std::vector<size_t>> groups;
        std::vector<size_t> ungrouped;
        for (auto root : roots_) {
            const auto member = folders_.membership.find(rows_[root].key);
            if (member == folders_.membership.end()) ungrouped.push_back(root);
            else groups[member->second].push_back(root);
        }
        // Keep folders within reach even in scenes with hundreds of ungrouped objects.
        for (size_t i = 0; i < folders_.names.size(); ++i) {
            const auto& name = folders_.names[i];
            visible_.push_back({i, 0, true});
            if (!closedFolders_.contains(name))
                if (const auto it = groups.find(name); it != groups.end())
                    for (auto root : it->second) append(root, 1);
        }
        for (auto root : ungrouped) append(root, 0);
        // 検索はflat表示として早期returnするため、偽の親子線を生成しない。
        treeLineRows_.reserve(visible_.size());
        for (const auto& item : visible_) {
            treeLineRows_.push_back({item.depth});
        }
        UI::PrepareFlatTreeLines(treeLineRows_);
    }
	void OutlinerPanel::Draw(const EditorContext& context) {
		auto* level = context.DetailsLevel();
		if(!level || !level->GetScene()) return;
        std::filesystem::path folderFile;
        if (const auto* doc = context.session.GetLevelDocument(); doc && !context.session.IsEditingPrefab())
            if (auto path = doc->GetFilePath(); path && !path->empty()) {
                folderFile = std::move(*path);
                folderFile += ".outliner.json";
            }
        if (folderFile != folderFile_) {
            folderFile_ = std::move(folderFile);
            folders_ = {};
            closedFolders_.clear();
            folderRename_.clear();
            folderReadable_ = folderFile_.empty() || OutlinerFolders::Read(folderFile_, folders_);
            visibleDirty_ = true;
        }
        const bool editFolders = !folderFile_.empty() && folderReadable_ && !context.session.IsPlaying();
        bool openFolderDialog = false;
        std::optional<std::pair<std::string, std::string>> moveToFolder;
        std::optional<std::string> deleteFolder;
        const auto startFolderDialog = [&](const std::string& name) {
            folderRename_ = name;
            folderDialogFile_ = folderFile_;
            folderName_.fill(0);
            std::copy(name.begin(), name.end(), folderName_.begin());
            openFolderDialog = true;
        };
        const auto applyFolders = [&](OutlinerFolders next) {
            if (next == folders_) return true;
            if (!next.Save(folderFile_, folders_)) {
                NEXUS_LOG_WARNING("Outliner", context.text.Text("outliner.folderSaveFailed"));
                return false;
            }
            folders_ = std::move(next);
            visibleDirty_ = true;
            return true;
        };
        ImGui::BeginDisabled(!editFolders || folders_.names.size() >= OutlinerFolders::MaxFolders);
        if (ImGui::SmallButton(context.text.Label("outliner.newFolder", "AddOutlinerFolder").c_str()))
            startFolderDialog({});
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !editFolders)
            ImGui::SetTooltip("%s", context.text.Text(folderReadable_ ? "outliner.folderSaveLevel" : "outliner.folderSaveFailed").c_str());
        const bool editView = !context.session.IsPlaying() && !context.session.HasAnimationPreview();
        auto& restrictions = context.session.ViewportRestrictions();
        ImGui::SameLine();
        if (UI::IconButton("filter", context.text.Label("outliner.filters", "OutlinerFilters").c_str(), true, typeFilter_ != 0)) {
            ImGui::OpenPopup("TypeFilters");
        }
        if (ImGui::BeginPopup("TypeFilters")) {
            for (const auto& [bit, label] : FilterTypes) {
                bool checked = (typeFilter_ & bit) != 0;
                if (ImGui::Checkbox(context.text.Text(label).c_str(), &checked)) {
                    typeFilter_ = checked ? typeFilter_ | bit : typeFilter_ & ~bit;
                    visibleDirty_ = true;
                }
            }
            ImGui::Separator();
            if (ImGui::Button(context.text.Text("outliner.resetFilters").c_str())) {
                typeFilter_ = 0;
                visibleDirty_ = true;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (UI::IconButton("folder_up", context.text.Label("outliner.jumpSelection", "JumpSelection").c_str(),
                context.selection.Primary().IsValid())) {
            jumpTarget_ = context.selection.Primary();
            searchText_.clear();
            typeFilter_ = 0;
            visibleDirty_ = true;
        }
        ImGui::SameLine();
        if (UI::IconButton("refresh", context.text.Label("outliner.clearRestrictions", "ClearViewRestrictions").c_str(),
                editView && !restrictions.Empty())) {
            ImGui::OpenPopup("ClearViewRestrictions");
        }
        if (ImGui::BeginPopup("ClearViewRestrictions")) {
            if (ImGui::MenuItem(context.text.Text("outliner.showAll").c_str(), nullptr, false, editView)) {
                restrictions.Clear(SceneViewRestriction::Hidden);
            }
            if (ImGui::MenuItem(context.text.Text("outliner.unlockAll").c_str(), nullptr, false, editView)) {
                restrictions.Clear(SceneViewRestriction::Locked);
            }
            ImGui::EndPopup();
        }
        if(UI::SearchBar("OutlinerSearch", searchText_, context.text.Text("search").c_str())) visibleDirty_ = true;
		const auto count = level->GetScene()->GetEntityCount();
		if(scene_ != level->GetScene() || revision_ != context.properties.Revision() || generation_ != context.session.Generation() || count_ != count || typeGeneration_ != context.types.Generation()) {
			if(generation_ != context.session.Generation()) {
				rows_.clear();
				anchor_ = {};
			}
			Rebuild(*level, context.types);
			typeGeneration_ = context.types.Generation();
			scene_		= level->GetScene();
			revision_	= context.properties.Revision();
			generation_ = context.session.Generation();
			count_		= count;
		}
		// Nameの入力中にも検索結果を更新する。確定後はRevisionで通常の無効化へ戻る。
		if(context.properties.HasPendingChanges()) Rebuild(*level, context.types);
        if (jumpTarget_.IsValid()) {
            auto found = std::ranges::find(rows_, jumpTarget_, &Row::id);
            size_t remaining = rows_.size();
            while (found != rows_.end() && remaining--) {
                found->open = true;
                if (const auto member = folders_.membership.find(found->key); member != folders_.membership.end()) {
                    closedFolders_.erase(member->second);
                }
                found = std::ranges::find(rows_, found->parent, &Row::local);
            }
            visibleDirty_ = true;
        }
        if(visibleDirty_) RebuildVisible();
        std::optional<int> jumpIndex;
        if (jumpTarget_.IsValid()) {
            for (size_t index = 0; index < visible_.size(); ++index) {
                if (!visible_[index].folder && rows_[visible_[index].row].id == jumpTarget_) {
                    jumpIndex = static_cast<int>(index);
                    break;
                }
            }
            jumpTarget_ = {};
        }
        if (!searchText_.empty() || typeFilter_) {
            ImGui::TextDisabled("%s: %zu / %zu", context.text.Text("outliner.matches").c_str(), visible_.size(), rows_.size());
        }
		std::optional<std::pair<PersistentId, PersistentId>> reparent;
		std::string											 createCommand;
        std::string pendingCommand;
        bool openBrowser = false, openRename = false;
        // 構造変更は行の走査後へ送る。Popup中のRow/Entity参照をWorld交換で無効化しない。
        const auto commandItem = [&](const char* icon, const char* label, const char* command) {
            if (UI::IconMenuItem(icon, context.text.Text(label).c_str(), false,
                                 context.commands.CanExecute(command), context.commands.Shortcut(command))) {
                pendingCommand = command;
            }
        };
        const auto viewMenu = [&] {
            if (UI::IconMenuItem("view_list", context.text.Text("outliner.selectVisible").c_str(), false,
                                 std::ranges::any_of(visible_, [](const auto& row) { return !row.folder; }))) {
                context.properties.Commit();
                std::vector<PersistentId> ids;
                for (const auto& item : visible_) {
                    if (!item.folder) ids.push_back(rows_[item.row].id);
                }
                context.selection.Replace(ids);
            }
            if (UI::IconMenuItem("viewport.select", context.text.Text("outliner.clearSelection").c_str(), false,
                                 !context.selection.All().empty())) {
                context.properties.Commit();
                context.selection.Clear();
            }
            ImGui::Separator();
            for (const bool expand : {true, false}) {
                if (UI::IconMenuItem(expand ? "folder_open" : "folder",
                                     context.text.Text(expand ? "outliner.expandAll" : "outliner.collapseAll").c_str())) {
                    for (auto& item : rows_) {
                        item.open = expand;
                    }
                    closedFolders_.clear();
                    if (!expand) closedFolders_.insert(folders_.names.begin(), folders_.names.end());
                    visibleDirty_ = true;
                }
            }
        };

		// Sceneの変更は行の走査後に実行する。既存Commandの実行可否とUndoを共用する。
		const auto createMenu = [&] {
			if(ImGui::BeginMenu(context.text.Text("edit.create").c_str())) {
				for(const auto& [label, command] : {
						std::pair{"edit.create", "scene.entity"}, {"scene.model", "scene.model"}, {"scene.camera", "scene.camera"}, {"scene.light", "scene.light"}, {"scene.sky", "scene.sky"}}) {
					if (UI::IconMenuItem(command, context.text.Label(label, command).c_str(), false, context.commands.CanExecute(command))) {
						createCommand = command;
					}
				}
				ImGui::EndMenu();
			}
		};
		std::optional<std::pair<PersistentId, std::string>> attach;
                std::optional<std::pair<PersistentId, std::vector<std::string>>> multipleAttachments;
                std::optional<std::pair<PersistentId, std::filesystem::path>> placePrefab;
                std::optional<PersistentId> createPrefab, unpackPrefab, duplicatePrefab;
                struct MaterialDrop {
                    PersistentId object;
                    std::string folder;
                    std::filesystem::path file;
                };
                std::optional<MaterialDrop> materialDrop;
                // Called inside the active row target, and only accepts a single Material or Instance.
                const auto acceptMaterial = [&](PersistentId object, std::string_view folder) -> bool {
                    if (!context.content || context.session.IsPlaying() || context.session.HasAnimationPreview()) return false;
                    const auto* active = ImGui::GetDragDropPayload();
                    if (!active) return false;
                    const bool multi = active->IsDataType("NEXUS_CONTENT_ITEMS");
                    if (!multi && !active->IsDataType("NEXUS_ASSET_PATH")) return false;
                    const auto files = multi ? ContentDragPayload::Decode(active->Data, static_cast<size_t>(active->DataSize))
                                             : ContentDragPayload::Legacy(active->Data, static_cast<size_t>(active->DataSize));
                    if (!files || files->size() != 1 ||
                        (files->front().extension() != ".nxmat" && files->front().extension() != ".nxmatinstance")) return false;
                    if (const auto* payload = ImGui::AcceptDragDropPayload(multi ? "NEXUS_CONTENT_ITEMS" : "NEXUS_ASSET_PATH",
                            ImGuiDragDropFlags_AcceptBeforeDelivery)) {
                        if (payload->IsDelivery()) {
                            materialDrop = MaterialDrop{object, std::string(folder), files->front()};
                        } else {
                            ImGui::SetTooltip("Apply material to all meshes under this row");
                        }
                    }
                    return true;
                };
                const auto target = [&](PersistentId parent) {
                    if (ImGui::BeginDragDropTarget()) {
                        if (const auto *payload = ImGui::AcceptDragDropPayload("NEXUS_ENTITY")) {
                            if (payload->DataSize == static_cast<int>(sizeof(PersistentId))) {
                                PersistentId child;
                                std::memcpy(&child, payload->Data, sizeof(child));
                                reparent = std::make_pair(child, parent);
                            }
                        }
                        if(context.content && !context.session.IsPlaying()) {
                            const bool material = parent.IsValid() && acceptMaterial(parent, {});
                            if(const auto* asset = material ? nullptr : ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
                                const auto files = ContentDragPayload::Legacy(asset->Data, static_cast<size_t>(asset->DataSize));
                                if(files && files->size() == 1 && files->front().extension() == ".nxprefab" &&
                                   ResolveFileWithinRoot(context.content->Root(), AssetCatalog::Utf8(
                                       files->front().lexically_relative(context.content->Root())))) {
                                    placePrefab = std::make_pair(parent, files->front());
                                }
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }
                };
                const auto rowMenu = [&](Row& row) {
                    // 選択済みの行は複数選択を維持し、未選択行だけを右クリック対象へ切り替える。
                    if (!context.selection.Contains(row.id)) {
                        context.properties.Commit();
                        context.selection.Select(row.id);
                    }
                    const bool editing = context.commands.CanExecute("edit.delete");
                    if (editFolders && std::ranges::find(roots_, static_cast<size_t>(&row - rows_.data())) != roots_.end() &&
                        ImGui::BeginMenu(context.text.Text("outliner.moveToFolder").c_str())) {
                        const auto current = folders_.membership.find(row.key);
                        if (ImGui::MenuItem(context.text.Text("outliner.noFolder").c_str(), nullptr, current == folders_.membership.end()))
                            moveToFolder = std::make_pair(row.key, std::string{});
                        for (const auto& name : folders_.names) {
                            ImGui::PushID(name.c_str());
                            if (ImGui::MenuItem(name.c_str(), nullptr, current != folders_.membership.end() && current->second == name))
                                moveToFolder = std::make_pair(row.key, name);
                            ImGui::PopID();
                        }
                        ImGui::EndMenu();
                    }
                    if(UI::IconMenuItem("asset_prefab", context.text.Text("prefab.create").c_str(), false,
                        editing && context.content && context.selection.All().size() == 1)) {
                        createPrefab = row.id;
                    }
                    const auto* prefab = level->FindEntity(row.id).GetComponent<PrefabInstanceComponent>();
                    if(prefab && prefab->instance == row.id &&
                       UI::IconMenuItem("asset_prefab", context.text.Text("prefab.duplicate").c_str(), false, editing)) {
                        duplicatePrefab = row.id;
                    }
                    if(row.prefab && UI::IconMenuItem("asset_prefab", context.text.Text("prefab.unpack").c_str(), false, editing)) {
                        unpackPrefab = row.id;
                    }
                    commandItem("viewport.cameraTools", "viewport.focus", "viewport.focus");
                    commandItem("details.Object", "outliner.details", "focus.details");
                    if (UI::IconMenuItem("rename", context.text.Text("outliner.rename").c_str(), false,
                                         editing && row.name.size() < renameBuffer_.size())) {
                        renameTarget_ = row.id;
                        renameGeneration_ = context.session.Generation();
                        renameBuffer_.fill(0);
                        std::copy(row.name.begin(), row.name.end(), renameBuffer_.begin());
                        openRename = true;
                    }
                    ImGui::Separator();
                    createMenu();
                    if (UI::IconMenuItem("add", context.text.Text("edit.addComponent").c_str(), false, editing)) {
                        openBrowser = true;
                    }
                    if (ImGui::BeginMenu(context.text.Text("outliner.hierarchy").c_str())) {
                        const auto parent = std::ranges::find(rows_, row.parent, &Row::local);
                        if (UI::IconMenuItem("folder_up", context.text.Text("outliner.selectParent").c_str(), false,
                                             parent != rows_.end())) {
                            context.properties.Commit();
                            context.selection.Select(parent->id);
                        }
                        if (UI::IconMenuItem("view_list", context.text.Text("outliner.selectChildren").c_str(), false,
                                             !row.children.empty())) {
                            context.properties.Commit();
                            std::vector<PersistentId> ids;
                            for (const auto child : row.children) {
                                ids.push_back(rows_[child].id);
                            }
                            context.selection.Replace(ids);
                        }
                        if (UI::IconMenuItem("move", context.text.Text("outliner.detach").c_str(), false,
                                             editing && parent != rows_.end())) {
                            reparent = std::make_pair(row.id, PersistentId{});
                        }
                        ImGui::Separator();
                        for (const bool expand : {true, false}) {
                            if (UI::IconMenuItem(expand ? "folder_open" : "folder",
                                                 context.text.Text(expand ? "outliner.expandBranch" : "outliner.collapseBranch").c_str(),
                                                 false, !row.children.empty())) {
                                std::vector<size_t> stack{static_cast<size_t>(&row - rows_.data())};
                                std::vector<bool> visited(rows_.size());
                                while (!stack.empty()) {
                                    const auto index = stack.back();
                                    stack.pop_back();
                                    if (visited[index]) {
                                        continue;
                                    }
                                    visited[index] = true;
                                    rows_[index].open = expand;
                                    stack.insert(stack.end(), rows_[index].children.begin(), rows_[index].children.end());
                                }
                                visibleDirty_ = true;
                            }
                        }
                        ImGui::EndMenu();
                    }
                    if (ImGui::BeginMenu(context.text.Text("outliner.copyInfo").c_str())) {
                        if (UI::IconMenuItem("copy", context.text.Text("outliner.copyName").c_str())) {
                            ImGui::SetClipboardText(row.name.c_str());
                        }
                        if (UI::IconMenuItem("copy_path", context.text.Text("outliner.copyId").c_str())) {
                            ImGui::SetClipboardText(row.key.c_str());
                        }
                        if (UI::IconMenuItem("component.Default", context.text.Text("outliner.copyTypes").c_str())) {
                            std::string ids;
                            for (const auto& component : row.components) {
                                if (!ids.empty()) {
                                    ids += "\n";
                                }
                                ids += component.type;
                            }
                            ImGui::SetClipboardText(ids.c_str());
                        }
                        ImGui::EndMenu();
                    }
                    PropertyHandle handle{row.id, "PrimitiveRender", "enabled"};
                    const auto value = context.properties.Read(handle);
                    const bool supported = editing && value && std::holds_alternative<bool>(*value);
                    if (UI::IconMenuItem("viewport.show", context.text.Text("property.visible").c_str(),
                                         supported && std::get<bool>(*value), supported)) {
                        context.properties.Preview(handle, !std::get<bool>(*value));
                        context.properties.Commit();
                    }
                    ImGui::Separator();
                    commandItem("delete", "edit.delete", "edit.delete");
                };
                // フォルダは現在の所属rootを一括操作し、Entityの子は共通の継承判定を使う。
                // 明示制限はフォルダ名ではなく世代付きEntityに属する。
                const auto controlRow = [&](std::span<const EntityId> targets, bool folder) {
                    for (const auto kind : {SceneViewRestriction::Hidden, SceneViewRestriction::Locked}) {
                        const bool visibility = kind == SceneViewRestriction::Hidden;
                        size_t restricted = 0;
                        bool inherited = false;
                        for (auto id : targets) {
                            const auto own = restrictions.Direct(id);
                            const auto state = context.session.ViewportRestriction(id);
                            restricted += visibility ? state.hidden : state.locked;
                            inherited |= !folder && (visibility ? state.hidden && !own.hidden : state.locked && !own.locked);
                        }
                        const int state = restricted == 0 ? 0 : restricted == targets.size() ? 1 : 2;
                        const auto tooltip = context.text.Text(inherited ? "outliner.inheritedRestriction" :
                            visibility ? "outliner.temporaryVisibility" : "outliner.selectionLock");
                        ImGui::TableSetColumnIndex(visibility ? 2 : 3);
                        if (UI::RestrictionButton(visibility ? "Eye" : "Lock", tooltip.c_str(),
                                visibility, state, editView && !targets.empty() && !inherited)) {
                            context.properties.Commit();
                            for (auto id : targets) {
                                restrictions.Set(id, kind, state != 1);
                            }
                        }
                    }
                };
                ImGui::BeginChild("rows", {0, -ImGui::GetFrameHeightWithSpacing()});
                const auto openRowMenu = [&](const Row& row) {
                    if (!context.session.IsPlaying() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                        ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup)) {
                        contextMenuTarget_ = row.id;
                        // 行がスクロールや検索で非表示になっても、Popupはrows WindowのIDで描画する。
                        return true;
                    }
                    return false;
                };
                bool openEntityMenu = false;
                ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {ImGui::GetStyle().CellPadding.x, 0});

                if (ImGui::BeginTable("Entities", 4,
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings |
                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn(context.text.Text("outliner.itemLabel").c_str(), ImGuiTableColumnFlags_WidthStretch, 2.f);
                    ImGui::TableSetupColumn(context.text.Text("outliner.type").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.f);
                    const float controlWidth = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 2;
                    ImGui::TableSetupColumn(context.text.Text("outliner.eye").c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, controlWidth);
                    ImGui::TableSetupColumn(context.text.Text("outliner.lock").c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, controlWidth);
                    ImGui::TableHeadersRow();
                    // 列の余白・種類列までhover表示を揃えるための視覚判定。
                    // マウス入力やDrag/Dropの対象は従来のTreeNode/Textのまま。
                    const auto rowHovered = [](float top, float bottom) {
                        const auto column = ImGui::TableGetHoveredColumn();
                        const auto mouseY = ImGui::GetMousePos().y;
                        return column >= 0 && column < 4 && ImGui::IsWindowHovered() &&
                               mouseY >= top && mouseY < bottom;
                    };
                    ImGuiListClipper clipper;
                    clipper.Begin(static_cast<int>(visible_.size()));
                    if (jumpIndex) {
                        clipper.IncludeItemByIndex(*jumpIndex);
                    }

                    while (clipper.Step()) {
                        for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            if (visible_[index].folder) {
                                const auto& name = folders_.names[visible_[index].row];
                                ImGui::PushID("OutlinerFolder");
                                ImGui::PushID(static_cast<int>(visible_[index].row));
                                const bool open = !closedFolders_.contains(name);
                                const float columnStartX = ImGui::GetCursorScreenPos().x;
                                ImGui::SetNextItemOpen(open, ImGuiCond_Always);
                                bool expanded = false;
                                {
                                    const UI::TableTreeRowStyleScope styleScope;
                                    expanded = ImGui::TreeNodeEx("Folder", ImGuiTreeNodeFlags_SpanAvailWidth |
                                        ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_DrawLinesNone, " ");
                                }
                                UI::DrawFlatTreeNodeLines(treeLineRows_, static_cast<size_t>(index), columnStartX);
                                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                                UI::HighlightTableTreeRow(false, rowHovered(min.y, max.y) || ImGui::IsItemHovered(),
                                                          ImGui::IsItemFocused());
                                const auto side = ImGui::GetFontSize();
                                ImVec2 label{min.x + ImGui::GetTreeNodeToLabelSpacing(), min.y + (max.y - min.y - side) * .5f};
                                auto* draw = ImGui::GetWindowDrawList();
                                draw->PushClipRect(min, max, true);
                                UI::DrawEditorIcon(expanded ? "folder_open" : "folder", label, side);
                                label.x += side + ImGui::GetStyle().ItemInnerSpacing.x;
                                draw->AddText(label, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
                                draw->PopClipRect();
                                if (open != expanded) {
                                    if (expanded) closedFolders_.erase(name);
                                    else closedFolders_.insert(name);
                                    visibleDirty_ = true;
                                }
                                const auto* dragging = ImGui::GetDragDropPayload();
                                if (editFolders && dragging && dragging->IsDataType("NEXUS_ENTITY") &&
                                    dragging->DataSize == static_cast<int>(sizeof(PersistentId))) {
                                    PersistentId id;
                                    std::memcpy(&id, dragging->Data, sizeof(id));
                                    const auto root = std::ranges::find_if(roots_, [&](size_t i) { return rows_[i].id == id; });
                                    if (root != roots_.end() && ImGui::BeginDragDropTarget()) {
                                        if (ImGui::AcceptDragDropPayload("NEXUS_ENTITY"))
                                            moveToFolder = std::make_pair(rows_[*root].key, name);
                                        ImGui::EndDragDropTarget();
                                    }
                                }
                                if (editFolders && dragging && (dragging->IsDataType("NEXUS_ASSET_PATH") ||
                                        dragging->IsDataType("NEXUS_CONTENT_ITEMS")) && ImGui::BeginDragDropTarget()) {
                                    acceptMaterial({}, name);
                                    ImGui::EndDragDropTarget();
                                }
                                if (editFolders && ImGui::BeginPopupContextItem("FolderActions")) {
                                    if (ImGui::MenuItem(context.text.Text("outliner.rename").c_str())) startFolderDialog(name);
                                    if (ImGui::MenuItem(context.text.Text("outliner.deleteFolderOnly").c_str())) deleteFolder = name;
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(1);
                                ImGui::AlignTextToFramePadding();
                                ImGui::TextUnformatted(context.text.Text("outliner.folder").c_str());
                                std::vector<EntityId> members;
                                for (auto root : roots_) {
                                    const auto member = folders_.membership.find(rows_[root].key);
                                    if (member != folders_.membership.end() && member->second == name) {
                                        members.push_back(rows_[root].local);
                                    }
                                }
                                controlRow(members, true);
                                ImGui::PopID();
                                ImGui::PopID();
                                continue;
                            }
                            auto &row = rows_[visible_[index].row];
                            const float columnStartX = ImGui::GetCursorScreenPos().x;
                            const float indent =
                                static_cast<float>(visible_[index].depth) * ImGui::GetStyle().IndentSpacing;
                            if (indent > 0) {
                                ImGui::Indent(indent);
                            }
                            ImGui::PushID(row.key.c_str());
                            auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                                         ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_DrawLinesNone;
                            if (!searchText_.empty() || typeFilter_ || row.children.empty()) {
                                flags |= ImGuiTreeNodeFlags_Leaf;
                            }
                            const bool selected = context.selection.Contains(row.id);
                            if (selected) {
                                flags |= ImGuiTreeNodeFlags_Selected;
                            }
                            ImGui::SetNextItemOpen(row.open, ImGuiCond_Always);
                            bool expanded = false;
                            {
                                const UI::TableTreeRowStyleScope selectionStyle;
                                expanded = ImGui::TreeNodeEx("entity", flags, " ");
                            }
                            if (jumpIndex && index == *jumpIndex) {
                                ImGui::SetScrollHereY(.5f);
                            }
                            UI::DrawFlatTreeNodeLines(treeLineRows_, static_cast<size_t>(index), columnStartX);
                            if (selected) {
                                UI::DrawTableTreeRowSelectionIndicator(columnStartX);
                            }
                            // 装飾はDrawListだけへ描く。LastItemをTreeNodeのまま保ち、
                            // 選択・右クリック・Drag/Dropの対象領域を分割しない。
                            const auto minimum = ImGui::GetItemRectMin();
                            const auto maximum = ImGui::GetItemRectMax();
                            const bool hovered = rowHovered(minimum.y, maximum.y) || ImGui::IsItemHovered();
                            const bool focused = ImGui::IsItemFocused();
                            UI::HighlightTableTreeRow(selected, hovered, focused);
                            const float side = ImGui::GetFontSize();
                            const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
                            ImVec2 position{minimum.x + ImGui::GetTreeNodeToLabelSpacing(),
                                            minimum.y + (maximum.y - minimum.y - side) * .5f};
                            auto* draw = ImGui::GetWindowDrawList();
                            draw->PushClipRect(minimum, maximum, true);
                            std::array<std::string_view, 3> shown{};
                            size_t shownCount = 0;
                            for (const auto& component : row.components) {
                                if (shownCount == shown.size() || std::ranges::find(shown, component.icon) != shown.end()) {
                                    continue;
                                }
                                UI::DrawEditorIcon(component.icon, position, side);
                                position.x += side + gap;
                                shown[shownCount++] = component.icon;
                            }
                            if (shownCount == 0) {
                                UI::DrawEditorIcon("details.Object", position, side);
                                position.x += side + gap;
                            }
                            draw->AddText(position, ImGui::GetColorU32(ImGuiCol_Text), row.name.c_str());
                            draw->PopClipRect();
                            openEntityMenu |= openRowMenu(row);
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
                                ImGui::BeginTooltip();
                                ImGui::TextUnformatted(row.name.c_str());
                                for (const auto& component : row.components) {
                                    UI::EditorIcon(component.icon);
                                    ImGui::SameLine();
                                    ImGui::Text("%s (%s)", context.text.Text(component.label).c_str(), component.type.c_str());
                                }
                                ImGui::EndTooltip();
                            }
                            if (expanded != row.open) {
                                row.open = expanded;
                                visibleDirty_ = true;
                            }
                            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                                context.properties.Commit();
                                if (ImGui::GetIO().KeyShift && anchor_.IsValid()) {
                                    auto anchor =
                                        std::find_if(visible_.begin(), visible_.end(), [&](const auto &visible) {
                                            return !visible.folder && rows_[visible.row].id == anchor_;
                                        });
                                    if (anchor != visible_.end()) {
                                        const auto first = std::min(static_cast<size_t>(index),
                                                                    static_cast<size_t>(anchor - visible_.begin()));
                                        const auto last = std::max(static_cast<size_t>(index),
                                                                   static_cast<size_t>(anchor - visible_.begin()));
                                        std::vector<PersistentId> ids;
                                        if (ImGui::GetIO().KeyCtrl) {
                                            ids.assign(context.selection.All().begin(), context.selection.All().end());
                                        }
                                        for (size_t i = first; i <= last; ++i) {
                                            if (!visible_[i].folder) ids.push_back(rows_[visible_[i].row].id);
                                        }
                                        context.selection.Replace(ids);
                                    } else {
                                        context.selection.Select(row.id);
                                    }
                                } else {
                                    context.selection.Select(row.id, ImGui::GetIO().KeyCtrl);
                                    anchor_ = row.id;
                                }
                            }
                            if (!context.session.IsPlaying() && ImGui::BeginDragDropSource()) {
                                // Both hierarchy and folders consume the same stable ID. Folder targets
                                // reject non-root sources before applying any change.
                                ImGui::SetDragDropPayload("NEXUS_ENTITY", &row.id, sizeof(row.id));
                                ImGui::TextUnformatted(row.name.c_str());
                                ImGui::EndDragDropSource();
                            }
                            target(row.id);
                            if (auto types = UI::AcceptMultipleSourceAttachments(context); !types.empty()) {
                                multipleAttachments = std::make_pair(row.id, std::move(types));
                            }
                            if (auto type = UI::AcceptSourceAttachment(context)) {
                                attach = std::make_pair(row.id, std::move(*type));
                            }
                            if (indent > 0) {
                                ImGui::Unindent(indent);
                            }
                            // UEのItem Label / Typeと同じく、名前と型を別列にして幅を調整できる。
                            // 両列のPopupは同じ行IDへ属する。PopIDは種類列の描画後に一度だけ行う。
                            ImGui::TableSetColumnIndex(1);
                            std::string typeLabel;
                            for (const auto& component : row.components) {
                                if (!typeLabel.empty()) {
                                    typeLabel += ", ";
                                }
                                typeLabel += context.text.Text(component.label);
                            }
                            if (row.prefab) {
                                typeLabel = typeLabel.empty() ? context.text.Text("asset.prefab") :
                                    context.text.Text("asset.prefab") + ", " + typeLabel;
                            }
                            // 青い選択/hover面では通常文字色でPrefab表記の可読性を守る。
                            // 識別名とComponentアイコンは変えない。
                            const bool tintPrefab = row.prefab && !selected && !hovered && !focused;
                            if (tintPrefab) {
                                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
                            }
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(typeLabel.empty() ? context.text.Text("outliner.entity").c_str() : typeLabel.c_str());
                            if (tintPrefab) {
                                ImGui::PopStyleColor();
                            }
                            openEntityMenu |= openRowMenu(row);
                            const std::array controlTargets{row.local};
                            controlRow(controlTargets, false);
                            ImGui::PopID();
                        }
                    }
                    ImGui::EndTable();
                }
                ImGui::PopStyleVar();
                if (openEntityMenu) {
                    ImGui::OpenPopup("EntityContext");
                }
                if (ImGui::BeginPopup("EntityContext")) {
                    const auto row = std::ranges::find(rows_, contextMenuTarget_, &Row::id);
                    if (row != rows_.end() && !context.session.IsPlaying()) {
                        rowMenu(*row);
                    } else {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::EndPopup();
                }
                if (!openEntityMenu && ImGui::BeginPopupContextWindow("CreateEntity", ImGuiPopupFlags_MouseButtonRight |
                                                                       ImGuiPopupFlags_NoOpenOverItems)) {
                    createMenu();
                    ImGui::Separator();
                    commandItem("edit.undo", "edit.undo", "edit.undo");
                    commandItem("edit.redo", "edit.redo", "edit.redo");
                    ImGui::Separator();
                    viewMenu();
                    ImGui::EndPopup();
                }
                ImGui::EndChild();
		ImGui::Selectable(context.text.Label("outliner.root", "root-drop").c_str(), false);
		target({});
		if(ImGui::BeginPopupContextItem("RootCreate")) {
			createMenu();
            ImGui::Separator();
            commandItem("edit.undo", "edit.undo", "edit.undo");
            commandItem("edit.redo", "edit.redo", "edit.redo");
            ImGui::Separator();
            viewMenu();
			ImGui::EndPopup();
		}

        if (editFolders && (deleteFolder || moveToFolder)) {
            auto next = folders_;
            if (deleteFolder) next.Remove(*deleteFolder);
            if (moveToFolder) {
                const auto& [key, name] = *moveToFolder;
                if (name.empty()) next.membership.erase(key);
                else if (std::ranges::find(next.names, name) != next.names.end()) next.membership[key] = name;
            }
            if (applyFolders(std::move(next)) && deleteFolder) closedFolders_.erase(*deleteFolder);
        }
        const auto folderTitle = context.text.Label("outliner.folderName", "OutlinerFolderEditor");
        if (openFolderDialog) ImGui::OpenPopup(folderTitle.c_str());
        if (ImGui::BeginPopupModal(folderTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (!editFolders || folderDialogFile_ != folderFile_) {
                ImGui::CloseCurrentPopup();
            } else {
                if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                const auto enter = ImGui::InputText("##FolderName", folderName_.data(), folderName_.size(),
                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                const std::string name = folderName_.data();
                const bool creating = folderRename_.empty();
                const bool sourceValid = creating || std::ranges::find(folders_.names, folderRename_) != folders_.names.end();
                const bool valid = sourceValid && (folders_.NameAvailable(name) || (!creating && name == folderRename_)) &&
                    (!creating || folders_.names.size() < OutlinerFolders::MaxFolders);
                ImGui::BeginDisabled(!valid);
                const bool apply = ImGui::Button(context.text.Label("apply", "FolderApply").c_str());
                ImGui::EndDisabled();
                if (valid && (apply || enter)) {
                    auto next = folders_;
                    if (creating) next.names.push_back(name);
                    else next.Rename(folderRename_, name);
                    if (applyFolders(std::move(next))) {
                        if (closedFolders_.erase(folderRename_)) closedFolders_.insert(name);
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button(context.text.Label("cancel", "FolderCancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape))
                    ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (openRename) {
            ImGui::OpenPopup(context.text.Label("outliner.rename", "RenameEntity").c_str());
        }
        if (ImGui::BeginPopupModal(context.text.Label("outliner.rename", "RenameEntity").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            // 入力中はSceneを変えず、確定時だけ通常のProperty履歴へ一度記録する。
            const bool valid = renameGeneration_ == context.session.Generation() &&
                               level->FindEntity(renameTarget_).IsAlive() && !context.session.IsPlaying();
            if (!valid) {
                ImGui::CloseCurrentPopup();
            } else {
                ImGui::TextUnformatted(context.text.Text("outliner.rename").c_str());
                if (ImGui::IsWindowAppearing()) {
                    ImGui::SetKeyboardFocusHere();
                }
                const bool enter = ImGui::InputText("##Name", renameBuffer_.data(), renameBuffer_.size(),
                                                    ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
                const bool apply = ImGui::Button(context.text.Label("apply", "RenameApply").c_str()) || enter;
                if (apply && renameBuffer_[0] != 0) {
                    context.properties.Commit();
                    if (context.properties.Preview({renameTarget_, "Name", "name"}, std::string(renameBuffer_.data()))) {
                        context.properties.Commit();
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button(context.text.Label("cancel", "RenameCancel").c_str()) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
        if (openBrowser) {
            componentBrowser_.Open(context);
        }
        if (componentBrowser_.Draw(context)) {
            return;
        }
        // 行描画後にWorldを交換して、現在の行と選択の参照を無効にしない。
        if(createPrefab && context.content) {
            auto saved = context.sceneEdits.CreatePrefab(context.content->Root(), context.content->Root(), *createPrefab);
            if(saved) {
                context.content->Refresh();
            } else {
                NEXUS_LOG_WARNING("Prefab", saved.error().GetMessageText());
            }
            return;
        }
        if(duplicatePrefab) {
            context.sceneEdits.DuplicatePrefab(*duplicatePrefab);
            return;
        }
        if(unpackPrefab) {
            context.sceneEdits.UnpackPrefab(*unpackPrefab);
            return;
        }
        if (materialDrop && context.content) {
            const auto& drop = *materialDrop;
            auto reference = context.content->StableReference(drop.file);
            std::filesystem::path engineContent;
            if (context.browser) {
                for (const auto& root : context.browser->roots) {
                    if (root.engine) { engineContent = root.catalog->Root(); break; }
                }
                if (!reference) {
                    const auto root = context.browser->RootFor(drop.file);
                    if (root && context.browser->roots[*root].engine) {
                        reference = context.browser->roots[*root].catalog->StableReference(drop.file);
                        if (reference) reference->insert(0, "engine://");
                    }
                }
            }
            if (!reference) {
                NEXUS_LOG_WARNING("Outliner", "The dropped material is not a project or Engine Content asset.");
                return;
            }
            std::vector<PersistentId> targets;
            if (drop.object.IsValid()) {
                targets.push_back(drop.object);
            } else {
                for (const auto root : roots_) {
                    const auto member = folders_.membership.find(rows_[root].key);
                    if (member != folders_.membership.end() && member->second == drop.folder)
                        targets.push_back(rows_[root].id);
                }
            }
            const auto changed = context.sceneEdits.AssignHierarchyMaterial(targets, context.content->Root(), engineContent, *reference);
            if (!changed) {
                NEXUS_LOG_WARNING("Outliner", changed.error().GetMessageText());
            } else {
                NEXUS_LOG_INFO("Outliner", *changed ? "Material applied to " + std::to_string(*changed) + " object(s)."
                                                    : "The target objects already use this material.");
                if (context.browser) context.browser->ClearSelection();
            }
            return;
        }
        if(placePrefab && context.content) {
            const auto reference = context.content->StableReference(placePrefab->second);
            if(reference) {
                const std::array references{*reference};
                if(context.sceneEdits.PlacePrefabs(references, placePrefab->first) && context.browser) {
                    context.browser->ClearSelection();
                }
            }
            return;
        }
        if (!pendingCommand.empty()) {
            context.commands.Execute(pendingCommand);
            return;
        }
		if(!createCommand.empty()) context.commands.Execute(createCommand);
		if(!context.session.IsPlaying() && reparent && !context.sceneEdits.Reparent(reparent->first, reparent->second)) NEXUS_LOG_WARNING("Outliner", context.text.Text("edit.rejected"));
                if (multipleAttachments) {
                    std::vector<const TypeDescriptor *> types;
                    for (const auto &id : multipleAttachments->second) {
                        types.push_back(context.types.Find(id));
                    }
                    const std::array targets{multipleAttachments->first};
                    if (!context.sceneEdits.AddComponents(types, targets)) {
                        NEXUS_LOG_WARNING("Outliner", context.text.Text("edit.rejected"));
                    }
                    return;
                }
                if (attach) {
                    const std::array targets{attach->first};
                    const auto *type = context.types.Find(attach->second);
                    if (type && type->contains(level->FindEntity(attach->first))) {
                        return;
                    }
                    if (!type || !context.sceneEdits.AddComponent(*type, targets)) {
                        NEXUS_LOG_WARNING("Outliner", context.text.Text("edit.rejected"));
                    }
                }
        }
} // namespace NexusEngine
