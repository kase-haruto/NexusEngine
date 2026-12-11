#include "ReflectedPropertyEditor.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include <cctype>
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/CollisionLayerEditor.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Gui/PropertyDrawerRegistry.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Foundation/Logging/Logger.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cstring>
#include "Runtime/Scene/EntityReference.h"
#include "Runtime/Scene/Components/NameComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"

namespace NexusEngine {
std::string FormatRuntimeValue(const PropertyValue& value) {
    return std::visit([](const auto& item) -> std::string {
        using T = std::decay_t<decltype(item)>;
        if constexpr(std::is_same_v<T, std::string>) {
            return item;
        } else if constexpr(std::is_same_v<T, EnumValue>) {
            return std::to_string(item.value);
        } else if constexpr(std::is_same_v<T, bool>) {
            return item ? "true" : "false";
        } else if constexpr(std::is_arithmetic_v<T>) {
            return std::to_string(item);
        } else {
            std::string text;
            for(float element : item) {
                if(!text.empty()) {
                    text += ", ";
                }
                text += std::to_string(element);
            }
            return text;
        }
    }, value);
}

PropertyEditService& EditorContext::DetailsProperties() const {
    return runtimeProperties ? *runtimeProperties : properties;
}
Level* EditorContext::DetailsLevel() const {
    return runtimeProperties ? session.GetPreviewLevel() : session.GetLevel();
}
Entity EditorContext::DetailsEntity() const {
    auto* level = DetailsLevel();
    return level ? level->FindEntity(selection.Primary()) : Entity{};
}

namespace {
class PropertyRowStyle final {
public:
    PropertyRowStyle() {
        const auto& style = ImGui::GetStyle();
        const float font = ImGui::GetFontSize();
        // Labelと入力欄へ同じpaddingを適用し、背の高い入力でもbaselineを揃える。
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {std::max(style.FramePadding.x, font * .4f), std::max(style.FramePadding.y, font * .28f)});
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {style.CellPadding.x, std::max(style.CellPadding.y, font * .16f)});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {style.ItemSpacing.x, std::max(style.ItemSpacing.y, font * .32f)});
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, font * .22f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.f);
    }
    ~PropertyRowStyle() {
        ImGui::PopStyleVar(5);
    }
};
/** 所属だけを編集する。衝突相手の編集はProject共通Panelへ集約する。 */
UI::ItemResult DrawCollisionLayers(const EditorContext& context, const UI::ItemOptions& options, PropertyValue& value) {
    auto* layer = std::get_if<int>(&value);
    if(!layer) {
        return {};
    }
    const CollisionLayerSettings fallback;
    const auto& settings = context.collisionLayers ? context.collisionLayers->Settings() : fallback;
    const auto resolved = settings.Resolve(static_cast<uint32_t>(*layer));
    bool changed = false;
    ImGui::SetNextItemWidth(options.size.x);
    if(ImGui::BeginCombo("##Membership", settings.Label(resolved).c_str())) {
        for(uint32_t index = 0; index < 32; ++index) {
            if(settings.Resolve(index) != index || (settings.names[index].empty() && index != resolved)) {
                continue;
            }
            if(ImGui::Selectable(settings.Label(index).c_str(), resolved == index)) {
                *layer = static_cast<int>(index);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return {changed ? UI::ItemStatus::Edited | UI::ItemStatus::EditCompleted : UI::ItemStatus::None};
}
}
////////////////////////////////////////////////////////////////////////////////////////////
bool MatchesPropertyFilter(const EditorContext& context, std::string_view typeId, const PropertyDescriptor& property) {
    if (property.hiddenInInspector) {
        return false;
    }
    if (context.propertyFilter.empty()) {
        return true;
    }
    const auto* type = context.types.Find(typeId);
    std::string haystack = std::string(typeId) + " " + property.id + " " + context.text.Text(property.labelKey);
    if (type) {
        haystack += " " + context.text.Text(type->editor.displayName.empty() ? type->labelKey : type->editor.displayName);
    }
    std::string query(context.propertyFilter);
    // 日本語のUTF-8 byteは維持し、英字の大小だけを揃える。
    const auto fold = [](std::string& text) {
        for (auto& character : text) {
            const auto byte = static_cast<unsigned char>(character);
            if (byte < 128) {
                character = static_cast<char>(std::tolower(byte));
            }
        }
    };
    fold(haystack);
    fold(query);
    return haystack.find(query) != std::string::npos;
}
////////////////////////////////////////////////////////////////////////////////////////////
// 値の解決から確定まで共通化し、複数Panelで同じUndo・検証・Asset Drop経路を使う。
////////////////////////////////////////////////////////////////////////////////////////////
void DrawReflectedProperty(const EditorContext& context, std::string_view typeId, std::string_view propertyId,
    bool primaryOnly, PersistentId instance) {
    // 型IDの値編集はDetailsのScript pickerへ統一する。公開Propertyは従来の共通Drawerで編集する。
    if(typeId == "Script" && propertyId == "scriptType") return;
    if((typeId == "Collider" || typeId == "RigidBody") && propertyId == "collisionMask") {
        return;
    }
    // Collider同居時の旧RigidBody形状値は互換用fallbackであり、無効な編集欄を表示しない。
    const auto hasCollider = [&](PersistentId selected) {
        auto* level = context.DetailsLevel();
        return level && level->FindEntity(selected).HasComponent<ColliderComponent>();
    };
    if(typeId == "RigidBody" && std::ranges::any_of(context.selection.All(), hasCollider)) {
        constexpr std::string_view overridden[] = {"shape", "halfExtent", "radius", "halfHeight", "friction", "restitution", "sensor", "collisionLayer", "collisionMask"};
        if(std::ranges::find(overridden, propertyId) != std::end(overridden)) {
            return;
        }
    }
    if(auto* level = context.DetailsLevel(); level && typeId == "RigidBody") {
        constexpr std::string_view dynamics[] = {"mass", "gravityScale", "linearDamping", "angularDamping",
            "continuous", "allowSleeping", "positionConstraints", "rotationConstraints"};
        const bool dynamicOnly = std::ranges::find(dynamics, propertyId) != std::end(dynamics);
        const bool velocity = propertyId == "velocity" || propertyId == "angularVelocity";
        if(dynamicOnly || velocity) {
            // 同じ編集でStaticやKinematicの未使用値を変えない。
            for(const auto selected : context.selection.All()) {
                const auto* body = level->FindEntity(selected).GetComponent<RigidBodyComponent>();
                if(body && (body->motion == 0 || (dynamicOnly && body->motion != 1))) {
                    return;
                }
            }
        }
    }
    if(auto* level = context.DetailsLevel(); level && typeId == "Collider") {
        // 複数選択時は全対象で有効な寸法だけを編集できるようにする。
        for(const auto selected : context.selection.All()) {
            const auto* collider = level->FindEntity(selected).GetComponent<ColliderComponent>();
            if(collider && ((propertyId == "halfExtent" && collider->shape != 0) ||
                (propertyId == "radius" && collider->shape != 1 && collider->shape != 2) ||
                (propertyId == "halfHeight" && collider->shape != 2) ||
                (propertyId == "meshAsset" && collider->shape < 3))) {
                return;
            }
        }
    }
    const auto* type = context.types.Find(typeId);
    if(!type) return;
    const auto found = std::ranges::find(type->properties, propertyId, &PropertyDescriptor::id);
    if(found == type->properties.end()) return;
    const auto& descriptor = *found;
    if (!MatchesPropertyFilter(context, typeId, descriptor)) {
        return;
    }
    const auto id = context.selection.Primary();
    const PropertyHandle handle{id, std::string(typeId), std::string(propertyId),instance};
    const auto unavailable = [&](PersistentId target) {
        if(instance.IsValid()) { ImGui::TextDisabled("%s",context.text.Text("property.instanceUnavailable").c_str()); return; }
        // 失敗理由は共通Descriptorから取得する。言語専用InspectorやCLR参照を追加しない。
        if(!descriptor.unavailableReason) return;
        auto* level = context.DetailsLevel();
        const auto reason = descriptor.unavailableReason(level ? level->FindEntity(target) : Entity{});
        if(!reason.empty()) ImGui::TextDisabled("%s: %s", context.text.Text(descriptor.labelKey).c_str(), reason.c_str());
    };
    auto value = context.DetailsProperties().Read(handle);
    if(!value) { unavailable(id); return; }
    std::vector<PropertyHandle> handles;
    size_t occurrence=0;
    if(instance.IsValid()) {
        if(!type->instances) return;
        const auto ids=type->instances(context.DetailsEntity());
        const auto foundId=std::ranges::find(ids,instance); if(foundId==ids.end()) return;
        occurrence=static_cast<size_t>(foundId-ids.begin());
    }
    bool mixed = false;
    for(auto selected : context.selection.All()) {
        if(primaryOnly && selected != id) continue;
        PropertyHandle target{selected, handle.type, handle.property};
        if(instance.IsValid()) {
            const auto ids=type->instances(context.DetailsLevel()->FindEntity(selected));
            if(occurrence>=ids.size()) { unavailable(selected); return; }
            target.instance=ids[occurrence];
        }
        const auto other = context.DetailsProperties().Read(target);
        if(!other) { unavailable(selected); return; }
        mixed |= *other != *value; handles.push_back(std::move(target));
    }
    std::string mesh, nodeProperty;
    int node = -1;
    for(const auto& property : type->properties) {
        if(property.kind != PropertyKind::MeshAsset && property.kind != PropertyKind::MeshNode) continue;
        auto current = context.DetailsProperties().Read({id, handle.type, property.id});
        if(!current) continue;
        if(property.kind == PropertyKind::MeshAsset) if(auto* path = std::get_if<std::string>(&*current)) mesh = *path;
        if(property.kind == PropertyKind::MeshNode) if(auto* index = std::get_if<int>(&*current)) { node = *index; nodeProperty = property.id; }
    }
    // 表示用の装飾は、選択対象で値が読める行にだけ描画する。
    if(descriptor.inspectorSpace > 0.f) {
        ImGui::Dummy(ImVec2(0.f, descriptor.inspectorSpace));
    }
    if(!descriptor.inspectorHeader.empty()) {
        ImGui::TextUnformatted(descriptor.inspectorHeader.c_str());
    }
    PropertyRowStyle rowStyle;
    ImGui::PushID(handle.type.c_str()); ImGui::PushID(handle.property.c_str());
    const auto* blocked = context.DetailsProperties().RuntimeEditBlock(handle);
    const auto* change = context.DetailsProperties().FindRuntimeChange(handle);
    ImGui::BeginDisabled(descriptor.readOnlyInInspector || blocked || (context.session.IsPlaying() && !context.runtimeProperties));
    if(change) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_PlotHistogram));
    }
    UI::ItemOptions options;
    const auto label = context.text.Text(descriptor.labelKey);
    const auto displayLabel = mixed ? label + " [" + context.text.Text("property.mixed") + "]" : label;
    const bool numeric = descriptor.kind == PropertyKind::Int || descriptor.kind == PropertyKind::Float ||
        descriptor.kind == PropertyKind::Vector2 || descriptor.kind == PropertyKind::Vector3 ||
        descriptor.kind == PropertyKind::Vector4 || descriptor.kind == PropertyKind::Rotation;
    auto tooltip = numeric ? label + "\n" + context.text.Text("property.number.help") : label;
    if(!descriptor.inspectorTooltip.empty()) {
        tooltip += "\n" + descriptor.inspectorTooltip;
    }
    options.id = UI::ItemId::FromString(handle.property);
    options.label = displayLabel;
    options.tooltip = tooltip;
    options.enabled = !descriptor.readOnlyInInspector &&
        (instance.IsValid() ? static_cast<bool>(found->setInstance) : static_cast<bool>(found->set));
    options.size.x = std::max(40.0f, ImGui::GetContentRegionAvail().x * .54f);
    const float resetWidth = change ? ImGui::GetFrameHeightWithSpacing() : 0.f;
    const bool asset = descriptor.kind == PropertyKind::MeshAsset || descriptor.kind == PropertyKind::TextureAsset || descriptor.kind == PropertyKind::MeshNode ||
        descriptor.kind == PropertyKind::InputActionReference || descriptor.kind == PropertyKind::InputMappingContextReference ||
        descriptor.kind == PropertyKind::PrefabReference || descriptor.kind == PropertyKind::MaterialAsset;
    // Stable columns align labels across independently drawn reflected properties.
    // Asset cards keep their full-width layout for previews and drop targets.
    const bool fullWidth = asset || descriptor.kind == PropertyKind::Vector2 || descriptor.kind == PropertyKind::Vector3 ||
        descriptor.kind == PropertyKind::Vector4 || descriptor.kind == PropertyKind::Rotation || descriptor.kind == PropertyKind::Color ||
        descriptor.kind == PropertyKind::EntityReference || descriptor.kind == PropertyKind::ComponentReference;
    const bool propertyRow = !fullWidth && ImGui::BeginTable("##PropertyRow", 2,
        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings);
    bool openPropertyMenu = false;
    if(propertyRow) {
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 0.36f);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.64f);
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextWrapped("%s", displayLabel.c_str());
        openPropertyMenu = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", tooltip.c_str());
        ImGui::TableSetColumnIndex(1);
        options.label = {};
        options.size.x = std::max(1.0f, ImGui::GetContentRegionAvail().x - resetWidth);
    }
    if (fullWidth && !asset) {
        const auto icon = descriptor.kind == PropertyKind::Rotation ? "viewport.rotate" :
            descriptor.kind == PropertyKind::Color ? "asset_material" :
            descriptor.kind == PropertyKind::EntityReference ? "scene.entity" :
            descriptor.kind == PropertyKind::ComponentReference ? "component.Default" : "viewport.translate";
        ImGui::BeginGroup();
        UI::EditorIcon(icon);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", displayLabel.c_str());
        ImGui::EndGroup();
        if(!descriptor.inspectorTooltip.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", tooltip.c_str());
        }
        openPropertyMenu = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
        options.label = {};
        options.size.x = std::max(1.f, ImGui::GetContentRegionAvail().x - resetWidth);
    }
    UI::ItemResult referenceResult;
    const bool reference = descriptor.kind == PropertyKind::EntityReference || descriptor.kind == PropertyKind::ComponentReference;
    if(reference) {
        // 選択肢にNative pointerを保持せず、保存とUndoの値には永続IDだけを渡す。
        auto& stored = std::get<std::string>(*value);
        auto* level = context.DetailsLevel();
        const bool componentReference = descriptor.kind == PropertyKind::ComponentReference;
        const auto separator = stored.find('|');
        const auto persistent = ParseEntityReference(std::string_view(stored).substr(0, separator));
        auto target = persistent && level ? level->FindEntity(*persistent) : Entity{};
        bool missing = !stored.empty() && !target.IsAlive();
        std::string display = stored.empty() ? context.text.Text("property.reference.none") : context.text.Text("property.reference.missing") + ": " + stored;
        if(target.IsAlive()) {
            const auto* name = target.GetComponent<NameComponent>();
            display = name ? name->name : FormatEntityReference(*persistent);
            if(componentReference) {
                display += " / " + stored.substr(separator + 1);
                const auto* targetType = context.types.Find(stored.substr(separator + 1));
                if(!targetType || !targetType->contains || !targetType->contains(target)) {
                    missing = true;
                    display += " (" + context.text.Text("property.reference.missing") + ")";
                }
            }
        }
        bool changed = false;
        ImGui::BeginDisabled(!options.enabled);
        ImGui::BeginGroup();
        const auto minimum = ImGui::GetCursorScreenPos();
        const float clearWidth = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 2;
        const float referenceWidth = std::max(1.f, options.size.x - clearWidth - ImGui::GetStyle().ItemInnerSpacing.x);
        const ImVec2 maximum{minimum.x + referenceWidth, minimum.y + ImGui::GetFrameHeight()};
        ImGui::SetNextItemWidth(referenceWidth);
        auto* referenceDraw = ImGui::GetWindowDrawList();
        const bool open = ImGui::BeginCombo("##Reference", "");
        if (open) {
            if(ImGui::Selectable(context.text.Text("property.reference.none").c_str(), stored.empty())) {
                stored.clear();
                changed = true;
            }
            if(level) {
                level->GetScene()->ForEachEntity([&](Entity entity) {
                    const auto* entityId = entity.GetComponent<PersistentIdComponent>();
                    if(!entityId) {
                        return;
                    }
                    const auto key = FormatEntityReference(entityId->value);
                    const auto* name = entity.GetComponent<NameComponent>();
                    const auto label = (name ? name->name : key) + "##" + key;
                    UI::EditorIcon("scene.entity");
                    ImGui::SameLine();
                    if(!componentReference) {
                        if(ImGui::Selectable(label.c_str(), stored == key)) {
                            stored = key;
                            changed = true;
                        }
                    } else if(ImGui::BeginMenu(label.c_str())) {
                        for(const auto& [typeId, type] : context.types.Types()) {
                            if (!type.contains || !type.contains(entity)) {
                                continue;
                            }
                            const auto title = context.text.Label(type.editor.displayName.empty() ? type.labelKey : type.editor.displayName, typeId);
                            if (UI::IconMenuItem(type.editor.icon.empty() ? "component.Default" : type.editor.icon, title.c_str(), stored == key + "|" + typeId)) {
                                stored = key + "|" + typeId;
                                changed = true;
                            }
                        }
                        ImGui::EndMenu();
                    }
                });
            }
            ImGui::EndCombo();
        }
        // 空・有効・参照切れを画像と色でも区別する。描画はComboのLastItemを置き換えない。
        const float side = ImGui::GetFontSize();
        const float top = minimum.y + (maximum.y - minimum.y - side) * .5f;
        const float left = minimum.x + ImGui::GetStyle().FramePadding.x;
        referenceDraw->PushClipRect(minimum, {maximum.x - ImGui::GetFrameHeight(), maximum.y}, true);
        UI::DrawEditorIcon(missing ? "missing" : componentReference ? "component.Default" : "scene.entity", {left, top}, side);
        referenceDraw->AddText({left + side + ImGui::GetStyle().ItemInnerSpacing.x, top},
            ImGui::GetColorU32(missing || stored.empty() ? ImGuiCol_TextDisabled : ImGuiCol_Text), display.c_str());
        referenceDraw->PopClipRect();
        // OutlinerからのEntity dropはComponent参照ならTransformを初期候補にする。
        if(ImGui::BeginDragDropTarget()) {
            if(const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ENTITY")) {
                if(payload->DataSize == sizeof(PersistentId) && level) {
                    PersistentId droppedId{};
                    std::memcpy(&droppedId, payload->Data, sizeof(droppedId));
                    if(level->FindEntity(droppedId).IsAlive()) {
                        stored = FormatEntityReference(droppedId) + (componentReference ? "|Transform" : "");
                        changed = true;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (UI::IconButton("delete", context.text.Label("property.reference.clear", "ClearReference").c_str(), !stored.empty())) {
            stored.clear();
            changed = true;
        }
        ImGui::EndGroup();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s\n%s", display.c_str(), context.text.Text("property.reference.help").c_str());
        }
        ImGui::EndDisabled();
        if(changed) {
            referenceResult.status = UI::ItemStatus::Edited | UI::ItemStatus::EditCompleted;
        }
    }
    // 複数選択でも一つでもDynamicなら三角形Meshを候補から外す。setterの制約と一致させる。
    auto drawingDescriptor = descriptor;
    if(typeId == "Collider" && propertyId == "shape") {
        const bool dynamic = std::ranges::any_of(context.selection.All(), [&](PersistentId selected) {
            const auto entity = context.DetailsLevel()->FindEntity(selected);
            const auto* body = entity.GetComponent<RigidBodyComponent>();
            return body && body->motion == 1;
        });
        if(dynamic) {
            std::erase_if(drawingDescriptor.enumValues, [](const auto& item) {
                return item.first == 3;
            });
        }
    }
    if(typeId == "RigidBody" && propertyId == "motion") {
        const bool triangleMesh = std::ranges::any_of(context.selection.All(), [&](PersistentId selected) {
            const auto* collider = context.DetailsLevel()->FindEntity(selected).GetComponent<ColliderComponent>();
            return collider && collider->shape == 3;
        });
        if(triangleMesh) {
            std::erase_if(drawingDescriptor.enumValues, [](const auto& item) {
                return item.first == 1;
            });
        }
    }
    const auto result = descriptor.kind == PropertyKind::CollisionLayer ? DrawCollisionLayers(context, options, *value) :
        reference ? referenceResult : asset && context.assets ? context.assets->Draw(options, *value, descriptor, context.text, mesh, node) :
        context.drawers.Draw(options, *value, drawingDescriptor, context.text);
    openPropertyMenu |= ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    const auto* reason = blocked ? blocked :
        context.DetailsProperties().RuntimeRejected(handle) ? "edit.rejected" : nullptr;
    if(change && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s  →  %s", FormatRuntimeValue(change->original.value_or(change->initial)).c_str(),
            FormatRuntimeValue(change->accepted).c_str());
    }
    if(reason && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", context.text.Text(reason).c_str());
    }
    bool resetRuntime = false;
    if(change) {
        ImGui::PopStyleColor();
        ImGui::SameLine();
        resetRuntime = UI::IconButton("runtime.reset", context.text.Text("runtimeEdit.reset").c_str());
    }
    if(propertyRow) ImGui::EndTable();
    if(descriptor.kind == PropertyKind::CollisionLayer) {
        const CollisionLayerSettings fallback;
        const auto& settings = context.collisionLayers ? context.collisionLayers->Settings() : fallback;
        const auto layer = settings.Resolve(static_cast<uint32_t>(std::get<int>(*value)));
        std::string summary;
        const auto visible = context.collisionLayers ? context.collisionLayers->VisibleLayers() : std::vector<uint32_t>{0};
        for(uint32_t target : visible) {
            if(layer < 32 && (settings.matrix[layer] & (uint32_t{1} << target)) != 0) {
                if(!summary.empty()) {
                    summary += ", ";
                }
                summary += settings.Label(target);
            }
        }
        ImGui::TextWrapped("%s: %s", context.text.Text("physics.summary").c_str(),
            summary.empty() ? context.text.Text("physics.none").c_str() : summary.c_str());
        ImGui::BeginDisabled(!context.commands.CanExecute("physics.open"));
        if(ImGui::Button(context.text.Text("physics.matrix.open").c_str())) {
            if(context.collisionLayers) {
                context.collisionLayers->selected = layer;
            }
            context.commands.Execute("physics.open");
        }
        ImGui::EndDisabled();
    }
    if(typeId == "Collider" && propertyId == "meshAsset") {
        ImGui::PushTextWrapPos(0);
        ImGui::TextWrapped("%s", context.text.Text(mesh.empty() ? "physics.mesh.missing" : "physics.mesh.help").c_str());
        ImGui::PopTextWrapPos();
    }
    if(typeId == "RigidBody" && propertyId == "motion") {
        const bool missingCollider = !std::ranges::all_of(context.selection.All(), hasCollider);
        ImGui::TextWrapped("%s", context.text.Text(missingCollider ? "physics.rigidbody.legacyShape" : "physics.rigidbody.help").c_str());
    }
    if(result.Changed() && descriptor.kind == PropertyKind::MeshAsset && !nodeProperty.empty()) {
        std::vector<PropertyValue> values(handles.size(), *value);
        const auto original = handles;
        for(const auto& target : original) { handles.push_back({target.entity, target.type, nodeProperty}); values.push_back(-1); }
        if(context.DetailsProperties().PreviewValues(handles, values)) context.DetailsProperties().Commit(); else context.DetailsProperties().Cancel();
    } else {
        if(UI::HasStatus(result.status, UI::ItemStatus::Activated)) context.DetailsProperties().Begin(handles);
        if(result.Changed() && !context.DetailsProperties().Preview(handles, *value))
            NEXUS_LOG_WARNING("PropertyEditor", "Property validation rejected an edit.");
        if(result.EditFinished()) context.DetailsProperties().Commit();
    }
    ImGui::EndDisabled();
    if(resetRuntime) {
        context.DetailsProperties().ResetRuntimeChange(handle);
    }
    // 値のWidgetとラベルの両方から操作を開く。
    if (openPropertyMenu) {
        ImGui::OpenPopup("PropertyActions");
    }
    if (ImGui::BeginPopup("PropertyActions")) {
        if (UI::IconMenuItem("copy", context.text.Text("details.copyValue").c_str())) {
            context.DetailsProperties().Commit();
            context.DetailsProperties().CopyValue(handle);
        }
        const bool paste = !descriptor.readOnlyInInspector && (!context.session.IsPlaying() || context.runtimeProperties) && !blocked && !handles.empty() &&
            std::ranges::all_of(handles, [&](const auto& target) { return context.DetailsProperties().CanPasteValue(target); });
        if (UI::IconMenuItem("edit.paste", context.text.Text("details.pasteValue").c_str(), false, paste)) {
            if (!context.DetailsProperties().PasteValue(handles)) {
                NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
            }
        }
        if(const auto* tracked = context.DetailsProperties().FindRuntimeChange(handle)) {
            const bool included = tracked->selected;
            if(UI::IconMenuItem("runtime.reset", context.text.Text("runtimeEdit.reset").c_str(), false, !blocked && !descriptor.readOnlyInInspector)) {
                context.DetailsProperties().ResetRuntimeChange(handle);
            }
            if(ImGui::MenuItem(context.text.Text(included ? "runtimeEdit.exclude" : "runtimeEdit.include").c_str())) {
                for(auto& entry : context.DetailsProperties().RuntimeChanges()) {
                    if(entry.handle == handle) {
                        entry.selected = !included;
                    }
                }
            }
        }
        ImGui::Separator();
        if (UI::IconMenuItem("copy_path", context.text.Text("details.copyPropertyPath").c_str())) {
            ImGui::SetClipboardText((handle.type + "." + handle.property).c_str());
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    ImGui::PopID();
}
void DrawComponentValueActions(const EditorContext& context, std::string_view typeId, PersistentId instance) {
    const auto* type = context.types.Find(typeId);
    auto* level = context.DetailsLevel();
    if (!type || !level || typeId == "Script") {
        return;
    }
    const PropertyHandle source{context.selection.Primary(), std::string(typeId), {}, instance};
    const bool writable = std::ranges::any_of(type->properties, [&](const auto& property) {
        return instance.IsValid() ? static_cast<bool>(property.setInstance) : static_cast<bool>(property.set);
    });
    if (UI::IconMenuItem("copy", context.text.Text("details.copyComponent").c_str(), false, writable)) {
        context.DetailsProperties().Commit();
        context.DetailsProperties().CopyComponent(source);
    }
    size_t occurrence = 0;
    bool available = !instance.IsValid();
    if (instance.IsValid() && type->instances) {
        const auto instances = type->instances(level->FindEntity(source.entity));
        const auto found = std::ranges::find(instances, instance);
        available = found != instances.end();
        if (available) {
            occurrence = static_cast<size_t>(found - instances.begin());
        }
    }
    std::vector<PropertyHandle> targets;
    bool paste = available && !context.session.IsPlaying();
    for (const auto selected : context.selection.All()) {
        PropertyHandle target{selected, std::string(typeId), {}};
        if (instance.IsValid() && type->instances) {
            const auto slots = type->instances(level->FindEntity(selected));
            if (occurrence >= slots.size()) {
                paste = false;
                break;
            }
            target.instance = slots[occurrence];
        }
        paste &= context.DetailsProperties().CanPasteComponent(target);
        targets.push_back(std::move(target));
    }
    if (UI::IconMenuItem("edit.paste", context.text.Text("details.pasteComponent").c_str(), false,
                         paste && !targets.empty())) {
        if (!context.DetailsProperties().PasteComponent(targets)) {
            NEXUS_LOG_WARNING("Details", context.text.Text("edit.rejected"));
        }
    }
    ImGui::Separator();
    if (UI::IconMenuItem("copy_path", context.text.Text("details.copyType").c_str())) {
        ImGui::SetClipboardText(std::string(typeId).c_str());
    }
}
void DrawComponentContextMenu(const EditorContext& context, std::string_view typeId, PersistentId instance) {
    // 見出し自身を右クリック対象にしたまま、型・instanceごとにPopupのIDを分離する。
    const auto key = std::string(typeId) + ":" + std::to_string(instance.high) + ":" + std::to_string(instance.low);
    ImGui::PushID(key.c_str());
    if (ImGui::BeginPopupContextItem("ComponentValues")) {
        DrawComponentValueActions(context, typeId, instance);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}
}
