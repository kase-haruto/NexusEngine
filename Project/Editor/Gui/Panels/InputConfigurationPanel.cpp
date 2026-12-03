#include "InputConfigurationPanel.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Application/ApplicationPaths.h"
#include "ThirdParty/imgui/imgui.h"
#include <cstring>
#include <fstream>
#include <algorithm>

namespace NexusEngine {
namespace {
std::string Bytes(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
template<size_t Capacity = 64>
void EditText(const char* label, std::string& text) {
    std::array<char, Capacity> buffer{};
    std::memcpy(buffer.data(), text.data(), std::min(text.size(), buffer.size() - 1));
    if(ImGui::InputText(label, buffer.data(), buffer.size())) {
        text = buffer.data();
    }
}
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
}
InputConfigurationPanel::InputConfigurationPanel(std::filesystem::path file, std::filesystem::path assets) :
    file_(std::move(file)), assets_(assets.empty() ? file_.parent_path().parent_path() / "Assets" : std::move(assets)) {
    Reload();
    RefreshAssets();
}
std::string_view InputConfigurationPanel::Id() const noexcept {
    return "InputConfiguration";
}
std::string_view InputConfigurationPanel::TitleKey() const noexcept {
    return "input.title";
}
std::array<float, 2> InputConfigurationPanel::InitialSize() const noexcept {
    return {900, 700};
}
const std::filesystem::path& InputConfigurationPanel::EditedPath() const noexcept {
    return edited_;
}
void InputConfigurationPanel::Reload() {
    std::error_code status;
    const bool exists = std::filesystem::exists(file_, status);
    if(status) {
        error_ = "Cannot inspect Input configuration.";
        return;
    }
    references_.clear();
    if(exists) {
        const auto references = InputAssets::LoadProjectReferences(file_);
        if(!references) {
            error_ = references.error().GetMessageText();
            return;
        }
        references_ = *references;
    }
    savedReferences_ = references_;
    savedProject_ = Bytes(file_);

    // 参照切れでも一覧を開けるよう、設定の読込と参照先の検証を分ける。
    const auto config = InputConfiguration::Load(file_, assets_);
    error_ = config ? "" : config.error().GetMessageText();
}
void InputConfigurationPanel::RefreshAssets() {
    actions_.clear();
    contexts_.clear();
    actionReferences_.clear();
    std::error_code error;
    std::filesystem::recursive_directory_iterator files(assets_, std::filesystem::directory_options::skip_permission_denied, error), end;
    for(; !error && files != end; files.increment(error)) {
        // 外部directoryを列挙せず、ProjectのAssetsだけを候補にする。
        if(files->is_symlink(error)) {
            files.disable_recursion_pending();
            continue;
        }
        const auto path = files->path();
        if(path.extension() == ".inputaction") {
            actions_.push_back(path);
        } else if(path.extension() == ".inputcontext") {
            contexts_.push_back(path);
        }
    }
    std::sort(actions_.begin(), actions_.end());
    std::sort(contexts_.begin(), contexts_.end());
}
Result<void> InputConfigurationPanel::RequestOpen(const std::filesystem::path& file) {
    if(HasUnsavedChanges()) {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Save or discard Input edits before opening another Asset."));
    }
    const auto resolved = ResolveProjectPath(assets_, file);
    if(!resolved) {
        return std::unexpected(resolved.error());
    }
    if(file.extension() == ".inputaction") {
        const auto loaded = InputAssets::LoadAction(*resolved);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        action_ = savedAction_ = *loaded;
        actionMode_ = true;
    } else if(file.extension() == ".inputcontext") {
        const auto loaded = InputAssets::LoadContext(*resolved);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        context_ = savedContext_ = *loaded;
        actionMode_ = false;
    } else {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Select an Input Action or Mapping Context Asset."));
    }
    edited_ = *resolved;
    undo_.clear();
    redo_.clear();
    editStart_.reset();
    savedAsset_ = Bytes(edited_);
    RefreshAssets();
    return {};
}
bool InputConfigurationPanel::HasUnsavedChanges() const {
    return references_ != savedReferences_ || (!edited_.empty() && (actionMode_ ? action_ != savedAction_ : context_ != savedContext_));
}
Result<void> InputConfigurationPanel::SaveDraft() {
    // 保存元bytesとの比較で外部編集を保護する。失敗したdraftは画面に保持する。
    if(!edited_.empty() && (actionMode_ ? action_ != savedAction_ : context_ != savedContext_)) {
        if(Bytes(edited_) != savedAsset_) {
            return std::unexpected(Error(ErrorCategory::Resource, 280, "Input Asset changed externally. Discard and reload before saving."));
        }
        const auto result = actionMode_ ? InputAssets::Save(edited_, action_) : InputAssets::Save(edited_, context_);
        if(!result) {
            return result;
        }
        savedAsset_ = Bytes(edited_);
        savedAction_ = action_;
        savedContext_ = context_;
    }
    if(references_ != savedReferences_) {
        if(Bytes(file_) != savedProject_) {
            return std::unexpected(Error(ErrorCategory::Resource, 280, "Input configuration changed externally. Reload before saving."));
        }
        const auto id = CreateUuid();
        if(!id) {
            return std::unexpected(id.error());
        }
        const auto candidate = file_.parent_path() / (*id + ".inputcandidate");
        std::error_code error;
        std::filesystem::create_directories(file_.parent_path(), error);
        auto saved = InputAssets::SaveProject(candidate, references_);
        if(!saved) {
            return saved;
        }
        const auto validated = InputAssets::LoadProject(candidate, assets_);
        std::filesystem::remove(candidate, error);
        if(!validated) {
            return std::unexpected(validated.error());
        }
        saved = InputAssets::SaveProject(file_, references_);
        if(!saved) {
            return saved;
        }
        savedProject_ = Bytes(file_);
        savedReferences_ = references_;
    }
    return {};
}
void InputConfigurationPanel::DrawProject(const LocalizationService& text) {
    ImGui::TextWrapped("Larger priority wins. Project changes apply on next Play.");
    for(size_t index = 0; index < references_.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& value = references_[index];
        ImGui::TextUnformatted(value.asset.c_str());
        ImGui::Checkbox(InputLabel(text, "input.label.Active_at_Start", "Active at Start").c_str(), &value.active);
        ImGui::InputInt(InputLabel(text, "input.label.Priority", "Priority").c_str(), &value.priority);
        const bool remove = ImGui::SmallButton(InputLabel(text, "input.label.Remove_Context", "Remove Context").c_str());
        ImGui::PopID();
        if(remove) {
            references_.erase(references_.begin() + static_cast<ptrdiff_t>(index));
            break;
        }
    }
    if(references_.size() < 32 && ImGui::BeginCombo(InputLabel(text, "input.label.Add_Mapping_Context", "Add Mapping Context").c_str(), "Select Asset")) {
        for(const auto& path : contexts_) {
            if(ImGui::Selectable(ProjectJson::Utf8(path.lexically_relative(assets_)).c_str())) {
                const auto ref = EnsureAssetIdentity(assets_, path);
                if(ref) {
                    references_.push_back({*ref, 0, true});
                }
            }
        }
        ImGui::EndCombo();
    }
}
void InputConfigurationPanel::DrawAction(const LocalizationService& text) {
    EditText(InputLabel(text, "input.label.Action_ID", "Action ID").c_str(), action_.name);
    EditText<128>(InputLabel(text, "input.label.Display_Name", "Display Name").c_str(), action_.displayName);
    EditText<512>(InputLabel(text, "input.label.Description", "Description").c_str(), action_.description);
    int type = static_cast<int>(action_.type);
    if(ImGui::Combo(InputLabel(text, "input.label.Value_Type", "Value Type").c_str(), &type, InputOptions(text, {"input.option.Button", "input.option.Axis1D", "input.option.Axis2D", "input.option.Axis3D"}).c_str())) {
        action_.type = static_cast<InputActionType>(type);
    }
    if(action_.type != InputActionType::Button) {
        int aggregation = static_cast<int>(action_.aggregation);
        if(ImGui::Combo(InputLabel(text, "input.label.Axis_Aggregation", "Axis Aggregation").c_str(), &aggregation, InputOptions(text, {"input.option.Sum", "input.option.Strongest"}).c_str())) {
            action_.aggregation = static_cast<InputAxisAggregation>(aggregation);
        }
    }
    ImGui::Checkbox(InputLabel(text, "input.label.Consume_Lower_Priority_Input", "Consume Lower Priority Input").c_str(), &action_.consumeInput);
    EditModifiers(action_.modifiers, text);
    int trigger = static_cast<int>(action_.trigger.kind);
    if(ImGui::Combo(InputLabel(text, "input.label.Trigger", "Trigger").c_str(), &trigger, InputOptions(text, {"input.option.Down", "input.option.Pressed", "input.option.Released", "input.option.Hold", "input.option.Tap", "input.option.Chord", "input.option.Double_Tap"}).c_str())) {
        action_.trigger.kind = static_cast<InputTriggerKind>(trigger);
    }
    ImGui::SliderFloat(InputLabel(text, "input.label.Actuation_Threshold", "Actuation Threshold").c_str(), &action_.trigger.threshold, 0, .99f);
    if(action_.trigger.kind == InputTriggerKind::Hold || action_.trigger.kind == InputTriggerKind::Tap ||
        action_.trigger.kind == InputTriggerKind::DoubleTap) {
        ImGui::DragFloat(InputLabel(text, "input.label.Seconds", "Seconds").c_str(), &action_.trigger.seconds, .01f, .01f, 60);
    }
    if(trigger == 5) {
        EditText(InputLabel(text, "input.label.Required_Action_ID", "Required Action ID").c_str(), action_.trigger.chord);
    }
}
////////////////////////////
// 同じ参照を複数のMappingから使う場合も、表示情報はRefreshまで共有する
////////////////////////////
const std::optional<InputActionAsset>& InputConfigurationPanel::DescribeAction(const std::string& reference) {
    const auto [found, inserted] = actionReferences_.try_emplace(reference);
    if(inserted && !reference.empty()) {
        const auto path = ResolveAssetReference(assets_, reference);
        if(path && path->extension() == ".inputaction") {
            if(auto action = InputAssets::LoadAction(*path)) {
                found->second = std::move(*action);
            }
        }
    }
    return found->second;
}
void InputConfigurationPanel::DrawContext(const EditorContext& context) {
    const auto& text = context.text;
    EditText(InputLabel(text, "input.label.Context_ID", "Context ID").c_str(), context_.name);
    EditText<128>(InputLabel(text, "input.label.Search_Mappings", "Search Mappings").c_str(), mappingSearch_);
    // 表示はAction単位でまとめる。評価順の保存には元のMappingインデックスを使う。
    std::vector<std::string> actionOrder;
    std::unordered_map<std::string, std::vector<size_t>> groups;
    for(size_t index = 0; index < context_.mappings.size(); ++index) {
        const auto& reference = context_.mappings[index].action;
        const auto [group, inserted] = groups.try_emplace(reference);
        if(inserted) {
            actionOrder.push_back(reference);
        }
        group->second.push_back(index);
    }
    bool structureChanged = false;
    for(const auto& reference : actionOrder) {
        const auto& action = DescribeAction(reference);
        const auto unassigned = context.text.Text("input.unassigned");
        const auto missing = context.text.Text("input.missing");
        const char* title = unassigned.c_str();
        const char* type = "";
        if(action) {
            title = (action->displayName.empty() ? action->name : action->displayName).c_str();
            switch(action->type) {
            case InputActionType::Button:
                type = "Boolean";
                break;
            case InputActionType::Axis1D:
                type = "Axis1D";
                break;
            case InputActionType::Axis2D:
                type = "Axis2D";
                break;
            case InputActionType::Axis3D:
                type = "Axis3D";
                break;
            }
        } else if(!reference.empty()) {
            title = missing.c_str();
        }
        if(!mappingSearch_.empty() && std::string_view(title).find(mappingSearch_) == std::string_view::npos &&
            reference.find(mappingSearch_) == std::string::npos &&
            (!action || action->name.find(mappingSearch_) == std::string::npos)) {
            continue;
        }
        ImGui::PushID(reference.c_str());
        if(ImGui::TreeNodeEx("Action Group", ImGuiTreeNodeFlags_DefaultOpen, "%s %s", title, type)) {
            for(const size_t index : groups.at(reference)) {
                structureChanged = DrawMapping(index, title, context);
                if(structureChanged) {
                    break;
                }
            }
            if(!structureChanged && !reference.empty() && context_.mappings.size() < 256 &&
                ImGui::SmallButton(context.text.Label("input.addBinding", "Add Action Binding").c_str())) {
                InputAssetMapping binding;
                binding.action = reference;
                const size_t position = groups.at(reference).back() + 1;
                context_.mappings.insert(context_.mappings.begin() + static_cast<ptrdiff_t>(position), std::move(binding));
                structureChanged = true;
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
        if(structureChanged) {
            break;
        }
    }
    if(context_.mappings.size() < 256 && ImGui::Button(InputLabel(text, "input.label.Add_Mapping", "Add Mapping").c_str())) {
        mappingSearch_.clear();
        context_.mappings.emplace_back();
    }
}

////////////////////////////
// 各行は描画を終えた後でだけ配列を更新し、古い参照を無効化する
////////////////////////////
bool InputConfigurationPanel::DrawMapping(size_t index, const char* title, const EditorContext& context) {
    const auto& text = context.text;
    auto& mapping = context_.mappings[index];
    ImGui::PushID(static_cast<int>(index));
    const auto bindingLabel = context.text.Text("input.binding");
    const bool expanded = ImGui::TreeNodeEx("Mapping", ImGuiTreeNodeFlags_DefaultOpen, "%s %zu", bindingLabel.c_str(), index + 1);
    std::optional<size_t> moveFrom;
    if(ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload("NEXUS_INPUT_MAPPING", &index, sizeof(index));
        ImGui::Text("%s %zu", bindingLabel.c_str(), index + 1);
        ImGui::EndDragDropSource();
    }
    if(ImGui::BeginDragDropTarget()) {
        const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_INPUT_MAPPING");
        if(payload && payload->DataSize == sizeof(size_t)) {
            size_t source = 0;
            std::memcpy(&source, payload->Data, sizeof(source));
            if(source != index && source < context_.mappings.size()) {
                moveFrom = source;
            }
        }
        ImGui::EndDragDropTarget();
    }
    if(expanded) {
        if(ImGui::BeginCombo(InputLabel(text, "input.label.Input_Action", "Input Action").c_str(), title)) {
            for(const auto& path : actions_) {
                if(ImGui::Selectable(ProjectJson::Utf8(path.lexically_relative(assets_)).c_str())) {
                    const auto ref = EnsureAssetIdentity(assets_, path);
                    if(ref) {
                        mapping.action = *ref;
                    }
                }
            }
            ImGui::EndCombo();
        }
        int source = static_cast<int>(mapping.binding.source);
        if(ImGui::Combo(InputLabel(text, "input.label.Source", "Source").c_str(), &source, InputOptions(text, {"input.option.Keyboard_Mouse_Button", "input.option.Gamepad_Button", "input.option.Left_Stick_X", "input.option.Left_Stick_Y", "input.option.Right_Stick_X", "input.option.Right_Stick_Y", "input.option.Left_Trigger", "input.option.Right_Trigger", "input.option.Mouse_Delta_X", "input.option.Mouse_Delta_Y", "input.option.Wheel"}).c_str())) {
            mapping.binding.source = static_cast<InputBindingSource>(source);
            mapping.binding.code = source == 1 ? NEXUS_PAD_A : source == 0 ? 32 : 0;
        }
        int code = static_cast<int>(mapping.binding.code);
        int slot = static_cast<int>(mapping.binding.slot);
        if(source == 0) {
            if(ImGui::BeginCombo(InputLabel(text, "input.label.Key", "Key").c_str(), ("VK " + std::to_string(code)).c_str())) {
                for(int key = 32; key <= 90; ++key) {
                    if(key != 32 && !(key >= 48 && key <= 57) && !(key >= 65 && key <= 90)) {
                        continue;
                    }
                    const auto label = key == 32 ? std::string("Space") : std::string(1, static_cast<char>(key));
                    if(ImGui::Selectable(label.c_str(), code == key)) {
                        mapping.binding.code = static_cast<uint32_t>(key);
                    }
                }
                for(const auto& [key, label] : {std::pair{1u, "Mouse Left"}, {2u, "Mouse Right"}, {4u, "Mouse Middle"},
                    {13u, "Enter"}, {16u, "Shift"}, {17u, "Ctrl"}, {18u, "Alt"}, {27u, "Escape"},
                    {37u, "Arrow Left"}, {38u, "Arrow Up"}, {39u, "Arrow Right"}, {40u, "Arrow Down"}}) {
                    if(ImGui::Selectable(label, mapping.binding.code == key)) {
                        mapping.binding.code = key;
                    }
                }
                ImGui::EndCombo();
            }
            if(ImGui::InputInt(InputLabel(text, "input.label.Virtual_Key", "Virtual Key").c_str(), &code, 0)) {
                mapping.binding.code = static_cast<uint32_t>(std::clamp(code, 0, 255));
            }
        } else if(source == 1 && ImGui::BeginCombo(InputLabel(text, "input.label.Button", "Button").c_str(), ("Mask " + std::to_string(code)).c_str())) {
            for(const auto& [key, label] : {std::pair{0x1000u, "A"}, {0x2000u, "B"}, {0x4000u, "X"}, {0x8000u, "Y"},
                {0x10u, "Start"}, {0x20u, "Back"}, {0x100u, "LB"}, {0x200u, "RB"},
                {1u, "DPad Up"}, {2u, "DPad Down"}, {4u, "DPad Left"}, {8u, "DPad Right"}, {0x40u, "LS"}, {0x80u, "RS"}}) {
                if(ImGui::Selectable(label, mapping.binding.code == key)) {
                    mapping.binding.code = key;
                }
            }
            ImGui::EndCombo();
        }
        if(source >= 1 && source <= 7 && ImGui::SliderInt(InputLabel(text, "input.label.Gamepad_Slot", "Gamepad Slot").c_str(), &slot, 0, 3)) {
            mapping.binding.slot = static_cast<uint32_t>(slot);
        }
        DrawBindingCapture(mapping.binding, context);
        const auto& selectedAction = DescribeAction(mapping.action);
        if(selectedAction && selectedAction->type == InputActionType::Axis3D) {
            ImGui::DragFloat3(InputLabel(text, "input.label.Contribution_XYZ", "Contribution X/Y/Z").c_str(),
                mapping.binding.scale.data(), .01f, -100, 100);
        } else {
            ImGui::DragFloat2(InputLabel(text, "input.label.Contribution_X_Y", "Contribution X/Y").c_str(),
                mapping.binding.scale.data(), .01f, -100, 100);
        }
        if(selectedAction && (selectedAction->type == InputActionType::Button || selectedAction->type == InputActionType::Axis1D) &&
            mapping.binding.scale[1] != 0) {
            ImGui::TextDisabled("This Action keeps only X after its Modifiers.");
        }
        // 同じContextではデバイス入力を共有する。別Actionへの重複割り当ては許可し、表示で通知する。
        const bool shared = !mapping.action.empty() && std::ranges::any_of(context_.mappings, [&](const auto& other) {
            if(other.action.empty() || other.action == mapping.action || other.binding.source != mapping.binding.source) {
                return false;
            }
            switch(mapping.binding.source) {
            case InputBindingSource::Key:
                return other.binding.code == mapping.binding.code;
            case InputBindingSource::GamepadButton:
                return other.binding.slot == mapping.binding.slot && other.binding.code == mapping.binding.code;
            case InputBindingSource::MouseX:
            case InputBindingSource::MouseY:
            case InputBindingSource::Wheel:
                return true;
            default:
                return other.binding.slot == mapping.binding.slot;
            }
        });
        if(shared) {
            ImGui::TextDisabled("This input is shared with another Action in this Context.");
        }
        EditModifiers(mapping.modifiers, text);
        const bool remove = ImGui::SmallButton(InputLabel(text, "input.label.Remove_Mapping", "Remove Mapping").c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(mapping.action.empty() || context_.mappings.size() > 252);
        const bool wasd = ImGui::SmallButton(InputLabel(text, "input.label.Add_WASD", "Add WASD").c_str());
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(context_.mappings.size() >= 256);
        const bool duplicate = ImGui::SmallButton(InputLabel(text, "input.label.Duplicate_Mapping", "Duplicate Mapping").c_str());
        ImGui::EndDisabled();
        ImGui::TreePop();
        if(remove) {
            context_.mappings.erase(context_.mappings.begin() + static_cast<ptrdiff_t>(index));
            ImGui::PopID();
            return true;
        }
        if(duplicate || wasd) {
            // 挿入でmappingへの参照が無効になるため、変更後の一覧は次のframeで描画する。
            if(duplicate) {
                const auto copy = mapping;
                context_.mappings.insert(context_.mappings.begin() + static_cast<ptrdiff_t>(index + 1), copy);
            } else {
                AddWasd(mapping.action);
            }
            ImGui::PopID();
            return true;
        }
    }
    ImGui::PopID();
    if(moveFrom) {
        auto& mappings = context_.mappings;
        auto binding = std::move(mappings[*moveFrom]);
        mappings.erase(mappings.begin() + static_cast<ptrdiff_t>(*moveFrom));
        mappings.insert(mappings.begin() + static_cast<ptrdiff_t>(index), std::move(binding));
        return true;
    }
    return false;
}
////////////////////////////
// モーダル表示中は既存のEditor・Viewportのポップアップ入力抑止を使う
////////////////////////////
void InputConfigurationPanel::DrawBindingCapture(InputBinding& binding, const EditorContext& context) {
    constexpr auto popupId = "###InputBindingCapture";
    ImGui::BeginDisabled(!context.editorInput);
    if(ImGui::SmallButton(context.text.Text("input.capture").c_str())) {
        captureOpenedFrame_ = ImGui::GetFrameCount();
        captureCommitted_ = false;
        ImGui::OpenPopup(popupId);
    }
    ImGui::EndDisabled();
    const auto title = context.text.Text("input.capture") + popupId;
    if(!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    if(captureCommitted_) {
        // モーダルを同じframeで閉じると、後段のショートカットに登録キーが渡る。
        // キーの解放edgeも通過してから閉じ、Viewportの押しっぱなし操作も防ぐ。
        ImGui::TextUnformatted(context.text.Text("input.captureRelease").c_str());
        if(context.editorInput) {
            const auto& frame = *context.editorInput;
            const bool active = std::ranges::any_of(frame.down, [](uint8_t value) { return value != 0; }) ||
                std::ranges::any_of(frame.pressed, [](uint8_t value) { return value != 0; }) ||
                std::ranges::any_of(frame.released, [](uint8_t value) { return value != 0; });
            const bool padActive = binding.source == InputBindingSource::GamepadButton &&
                ((frame.gamepads[binding.slot].down | frame.gamepads[binding.slot].released |
                    frame.gamepads[binding.slot].pressed) & binding.code) != 0;
            if(!active && !padActive) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
        return;
    }
    ImGui::TextUnformatted(context.text.Text("input.capturePrompt").c_str());
    const bool cancelButton = ImGui::Button(context.text.Label("input.captureCancel", "CancelCapture").c_str());
    const bool cancel = cancelButton || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false) || context.session.IsPlaying();
    if(cancel) {
        ImGui::CloseCurrentPopup();
    } else if(context.editorInput && context.editorInput->focused && captureOpenedFrame_ < ImGui::GetFrameCount()) {
        const auto& frame = *context.editorInput;
        const auto pressed = std::ranges::find(frame.pressed, uint8_t{1});
        if(pressed != frame.pressed.end()) {
            binding.source = InputBindingSource::Key;
            binding.code = static_cast<uint32_t>(pressed - frame.pressed.begin());
            binding.slot = 0;
            captureCommitted_ = true;
        } else {
            for(size_t slot = 0; slot < frame.gamepads.size(); ++slot) {
                const auto& pad = frame.gamepads[slot];
                const uint32_t buttons = pad.pressed & GamepadFrame::ButtonMask;
                if(pad.connected && buttons != 0) {
                    binding.source = InputBindingSource::GamepadButton;
                    binding.code = buttons & (0u - buttons);
                    binding.slot = static_cast<uint32_t>(slot);
                    captureCommitted_ = true;
                    break;
                }
            }
        }
    }
    ImGui::EndPopup();
}
////////////////////////////
// 選択されたAxis2D Actionへキーボードの4方向を割り当てる
////////////////////////////
void InputConfigurationPanel::AddWasd(std::string reference) {
    const auto path = ResolveAssetReference(assets_, reference);
    if(!path) {
        error_ = path.error().GetMessageText();
        return;
    }
    const auto action = InputAssets::LoadAction(*path);
    if(!action) {
        error_ = action.error().GetMessageText();
        return;
    }
    if(action->type != InputActionType::Axis2D) {
        error_ = "The WASD preset requires an Axis2D Input Action.";
        return;
    }
    const InputBinding bindings[] = {
        {InputBindingSource::Key, 'W', 0, {0, 1}},
        {InputBindingSource::Key, 'A', 0, {-1, 0}},
        {InputBindingSource::Key, 'S', 0, {0, -1}},
        {InputBindingSource::Key, 'D', 0, {1, 0}},
    };
    for(const auto& binding : bindings) {
        InputAssetMapping mapping{reference, binding, {}};
        if(std::ranges::find(context_.mappings, mapping) == context_.mappings.end()) {
            context_.mappings.push_back(std::move(mapping));
        }
    }
    error_.clear();
}
////////////////////////////
// 保存対象と同じ値を履歴に記録し、UIの検索・展開状態は維持する
////////////////////////////
InputConfigurationPanel::Draft InputConfigurationPanel::SnapshotDraft() const {
    return {action_, context_, references_};
}

////////////////////////////
// 履歴移動ではディスクを更新せず、通常の保存判定を通す
////////////////////////////
void InputConfigurationPanel::RestoreDraft(Draft draft) {
    action_ = std::move(draft.action);
    context_ = std::move(draft.context);
    references_ = std::move(draft.references);
}

////////////////////////////
// スライダーやテキスト入力の連続変更を操作単位で確定する
////////////////////////////
void InputConfigurationPanel::FinishDraftEdit() {
    if(!editStart_) {
        return;
    }
    if(*editStart_ != SnapshotDraft()) {
        constexpr size_t historyLimit = 64;
        if(undo_.size() == historyLimit) {
            undo_.erase(undo_.begin());
        }
        undo_.push_back(std::move(*editStart_));
        redo_.clear();
    }
    editStart_.reset();
}

void InputConfigurationPanel::Draw(const EditorContext& context) {
    const auto& text = context.text;
    ImGui::BeginDisabled(context.session.IsPlaying());
    if(ImGui::Button(InputLabel(text, "input.label.Save_Input_Changes", "Save Input Changes").c_str())) {
        const auto result = SaveDraft();
        error_ = result ? "" : result.error().GetMessageText();
    }
    ImGui::SameLine();
    if(ImGui::Button(InputLabel(text, "input.label.Discard_and_Reload", "Discard and Reload").c_str())) {
        undo_.clear();
        redo_.clear();
        editStart_.reset();
        action_ = savedAction_;
        context_ = savedContext_;
        references_ = savedReferences_;
        const auto path = edited_;
        edited_.clear();
        Reload();
        if(!path.empty()) {
            const auto result = RequestOpen(path);
            error_ = result ? "" : result.error().GetMessageText();
        }
    }
    ImGui::SameLine();
    if(ImGui::Button(InputLabel(text, "input.label.Refresh_Assets", "Refresh Assets").c_str())) {
        RefreshAssets();
    }
    if(HasUnsavedChanges()) {
        ImGui::SameLine();
        ImGui::TextUnformatted(context.text.Text("input.unsaved").c_str());
    }
    if(!error_.empty()) {
        ImGui::TextWrapped("%s", error_.c_str());
    }
    const auto historyButton = [&](const char* key, std::vector<Draft>& from, std::vector<Draft>& to) {
        ImGui::BeginDisabled(from.empty());
        if(ImGui::Button(context.text.Text(key).c_str())) {
            to.push_back(SnapshotDraft());
            RestoreDraft(std::move(from.back()));
            from.pop_back();
        }
        ImGui::EndDisabled();
    };
    if(!ImGui::IsAnyItemActive()) {
        FinishDraftEdit();
    }
    historyButton("input.undo", undo_, redo_);
    ImGui::SameLine();
    historyButton("input.redo", redo_, undo_);
    auto before = SnapshotDraft();
    if(ImGui::CollapsingHeader(InputLabel(text, "input.label.Project_Mapping_Contexts", "Project Mapping Contexts").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        DrawProject(text);
    }
    if(!edited_.empty()) {
        ImGui::SeparatorText(ProjectJson::Utf8(edited_).c_str());
        if(actionMode_) {
            DrawAction(text);
        } else {
            DrawContext(context);
        }
    }
    if(before != SnapshotDraft() && !editStart_) {
        editStart_ = std::move(before);
    }
    if(!ImGui::IsAnyItemActive()) {
        FinishDraftEdit();
    }
    ImGui::EndDisabled();
    // 診断はPlay中にも表示し、現在の評価値とTrigger結果を確認できるようにする。
    if(auto* level = context.session.GetPlayLevel()) {
        const auto& snapshot3D = level->EnhancedInputActions3D();
        const auto& snapshot = snapshot3D.base;
        ImGui::SeparatorText("Live Input");
        ImGui::Text("Focus: %s / Top Context: %s", snapshot.frame.focused ? "yes" : "no", snapshot.frame.context);
        if(ImGui::TreeNode(InputLabel(text, "input.label.Physical_Input", "Physical Input").c_str())) {
            // Levelが使用したframeを表示する。Editorからデバイスを再取得しない。
            const auto& physical = level->Input();
            if(ImGui::TreeNode(InputLabel(text, "input.label.Keyboard_Mouse", "Keyboard / Mouse").c_str())) {
                ImGui::Text("Mouse (%.1f, %.1f) / Delta (%.1f, %.1f) / Wheel %.2f",
                    physical.mouseX, physical.mouseY, physical.deltaX, physical.deltaY, physical.wheel);
                for(size_t key = 0; key < physical.down.size(); ++key) {
                    if(physical.down[key] || physical.pressed[key] || physical.released[key]) {
                        ImGui::Text("VK %u  Down %u  Pressed %u  Released %u", static_cast<unsigned>(key),
                            static_cast<unsigned>(physical.down[key]), static_cast<unsigned>(physical.pressed[key]),
                            static_cast<unsigned>(physical.released[key]));
                    }
                }
                ImGui::TreePop();
            }
            for(size_t slot = 0; slot < physical.gamepads.size(); ++slot) {
                const auto& pad = physical.gamepads[slot];
                ImGui::Text("Gamepad %u %s", static_cast<unsigned>(slot), pad.connected ? "Connected" : "Disconnected");
                if(pad.connected) {
                    ImGui::Text("Buttons 0x%04X / Left (%.2f, %.2f) / Right (%.2f, %.2f) / Triggers (%.2f, %.2f)",
                        pad.down, pad.leftStick[0], pad.leftStick[1], pad.rightStick[0], pad.rightStick[1],
                        pad.leftTrigger, pad.rightTrigger);
                }
            }
            ImGui::TreePop();
        }
        for(uint32_t index = 0; index < snapshot.frame.count; ++index) {
            const auto& value = snapshot.frame.actions[index];
            ImGui::Text("%s: (%.3f, %.3f, %.3f) events=%u", value.name, value.value[0], value.value[1],
                snapshot3D.z[index], snapshot.events[index]);
        }
        if(ImGui::TreeNode(context.text.Label("input.trace", "InputEvaluationTrace").c_str())) {
            if(const auto* trace = level->RequestInputDebugFrame()) {
                for(const auto& active : trace->contexts) {
                    const auto priority = context.text.Text("input.tracePriority");
                    ImGui::Text("%s (%s %d)", active.name.data(), priority.c_str(), active.priority);
                }
                for(uint32_t index = 0; index < snapshot.frame.count; ++index) {
                    const auto& unmodified = trace->beforeActionModifiers[index];
                    const auto& after = trace->afterActionModifiers[index];
                    ImGui::Text("%s: (%.3f, %.3f) -> (%.3f, %.3f)", snapshot.frame.actions[index].name,
                        unmodified[0], unmodified[1], after[0], after[1]);
                }
                // 評価順を保ったまま、表示領域に入る診断行だけ描画する。
                constexpr std::array states{"input.traceEvaluated", "input.traceShadowed", "input.traceConsumed",
                    "input.traceDisconnected", "input.traceSuppressed", "input.traceInvalid"};
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(trace->mappings.size()));
                while(clipper.Step()) {
                    for(int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                        const auto& mapping = trace->mappings[row];
                        const auto status = context.text.Text(states[static_cast<size_t>(mapping.state)]);
                        ImGui::Text("%s / %s #%zu: %s (%.3f, %.3f) -> (%.3f, %.3f)",
                            mapping.context.data(), mapping.action.data(), mapping.index + 1, status.c_str(),
                            mapping.before[0], mapping.before[1], mapping.after[0], mapping.after[1]);
                    }
                }
            }
            ImGui::TreePop();
        }
    }
}
}
