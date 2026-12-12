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
#include "Editor/Services/AssetCatalog.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>live
#include <cstring>
#include <map>
#include <set>

namespace NexusEngine {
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
		visibleDirty_ = false;
		if(!searchText_.empty()) {
			for(size_t i = 0; i < rows_.size(); ++i)
				if(rows_[i].name.find(searchText_) != std::string::npos) visible_.push_back({i, 0});
			return;
		}
		std::vector<Visible> stack;
		for(auto it = roots_.rbegin(); it != roots_.rend(); ++it) stack.push_back({*it, 0});
		std::vector<bool> visited(rows_.size());
		while(!stack.empty()) {
			auto item = stack.back();
			stack.pop_back();
			if(visited[item.row]) continue;
			visited[item.row] = true;
			visible_.push_back(item);
			if(rows_[item.row].open)
				for(auto it = rows_[item.row].children.rbegin(); it != rows_[item.row].children.rend(); ++it) stack.push_back({*it, item.depth + 1});
		}
	}
	void OutlinerPanel::Draw(const EditorContext& context) {
		auto* level = context.DetailsLevel();
		if(!level || !level->GetScene()) return;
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
		if(visibleDirty_) RebuildVisible();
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
            if (UI::IconMenuItem("view_list", context.text.Text("outliner.selectVisible").c_str(), false, !visible_.empty())) {
                context.properties.Commit();
                std::vector<PersistentId> ids;
                for (const auto& item : visible_) {
                    ids.push_back(rows_[item.row].id);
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
                            if(const auto* asset = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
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
                ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, IM_COL32(45, 45, 45, 255));
                if (ImGui::BeginTable("Entities", 2,
                                      ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings |
                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
                    ImGui::TableSetupColumn(context.text.Text("outliner.itemLabel").c_str(), ImGuiTableColumnFlags_WidthStretch, 2.f);
                    ImGui::TableSetupColumn(context.text.Text("outliner.type").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.f);
                    ImGui::TableHeadersRow();
                    ImGuiListClipper clipper;
                    clipper.Begin(static_cast<int>(visible_.size()));

                    while (clipper.Step()) {
                        for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            auto &row = rows_[visible_[index].row];
                            const float indent =
                                static_cast<float>(visible_[index].depth) * ImGui::GetStyle().IndentSpacing;
                            if (indent > 0) {
                                ImGui::Indent(indent);
                            }
                            ImGui::PushID(row.key.c_str());
                            auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                                         ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_FramePadding;
                            if (!searchText_.empty() || row.children.empty()) {
                                flags |= ImGuiTreeNodeFlags_Leaf;
                            }
                            if (context.selection.Contains(row.id)) {
                                flags |= ImGuiTreeNodeFlags_Selected;
                            }
                            ImGui::SetNextItemOpen(row.open, ImGuiCond_Always);
                            const bool expanded = ImGui::TreeNodeEx("entity", flags, " ");
                            // 装飾はDrawListだけへ描く。LastItemをTreeNodeのまま保ち、
                            // 選択・右クリック・Drag/Dropの対象領域を分割しない。
                            const auto minimum = ImGui::GetItemRectMin();
                            const auto maximum = ImGui::GetItemRectMax();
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
                                            return rows_[visible.row].id == anchor_;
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
                                            ids.push_back(rows_[visible_[i].row].id);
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
                            if(row.prefab) {
                                typeLabel = typeLabel.empty() ? context.text.Text("asset.prefab") :
                                    context.text.Text("asset.prefab") + ", " + typeLabel;
                                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.40f, 0.72f, 1.0f, 1.0f});
                            }
                            ImGui::AlignTextToFramePadding();
                            ImGui::TextUnformatted(typeLabel.empty() ? context.text.Text("outliner.entity").c_str() : typeLabel.c_str());
                            if(row.prefab) {
                                ImGui::PopStyleColor();
                            }
                            openEntityMenu |= openRowMenu(row);
                            ImGui::PopID();
                        }
                    }
                    ImGui::EndTable();
                }
                ImGui::PopStyleColor();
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
