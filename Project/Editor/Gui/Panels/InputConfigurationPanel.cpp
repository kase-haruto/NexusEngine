#include "InputConfigurationPanel.h"
#include "Editor/Core/EditorSession.h"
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
void EditText(const char* label, std::string& text) {
    std::array<char, 64> buffer{};
    std::memcpy(buffer.data(), text.data(), std::min(text.size(), buffer.size() - 1));
    if(ImGui::InputText(label, buffer.data(), buffer.size())) {
        text = buffer.data();
    }
}
void EditModifiers(std::vector<InputModifier>& values) {
    for(size_t index = 0; index < values.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& value = values[index];
        int kind = static_cast<int>(value.kind);
        if(ImGui::Combo("Modifier", &kind, "Scale\0Negate\0Swizzle X/Y\0Dead Zone\0Clamp Magnitude\0Response Curve\0")) {
            value.kind = static_cast<InputModifierKind>(kind);
            value.value = kind == 3 ? std::array<float, 2>{.2f, 1.f} : std::array<float, 2>{1, 1};
        }
        if(kind == 0) {
            ImGui::DragFloat2("Scale X/Y", value.value.data(), .01f, -100, 100);
        } else if(kind == 3 || kind == 5) {
            ImGui::DragFloat("Threshold / Exponent", &value.value[0], .01f, kind == 3 ? 0.f : .01f, kind == 3 ? .99f : 10.f);
        }
        const bool remove = ImGui::SmallButton("Remove Modifier");
        ImGui::PopID();
        if(remove) {
            values.erase(values.begin() + static_cast<ptrdiff_t>(index));
            break;
        }
    }
    if(values.size() < 16 && ImGui::SmallButton("Add Modifier")) {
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
    const auto config = InputConfiguration::Load(file_, assets_);
    if(!config) {
        error_ = config.error().GetMessageText();
        return;
    }
    references_.clear();
    for(const auto& context : config->enhanced->contexts) {
        references_.push_back(context.reference);
    }
    savedReferences_ = references_;
    savedProject_ = Bytes(file_);
    error_.clear();
}
void InputConfigurationPanel::RefreshAssets() {
    actions_.clear();
    contexts_.clear();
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
void InputConfigurationPanel::DrawProject() {
    ImGui::TextWrapped("Larger priority wins. Project changes apply on next Play.");
    for(size_t index = 0; index < references_.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& value = references_[index];
        ImGui::TextUnformatted(value.asset.c_str());
        ImGui::Checkbox("Active at Start", &value.active);
        ImGui::InputInt("Priority", &value.priority);
        const bool remove = ImGui::SmallButton("Remove Context");
        ImGui::PopID();
        if(remove) {
            references_.erase(references_.begin() + static_cast<ptrdiff_t>(index));
            break;
        }
    }
    if(references_.size() < 32 && ImGui::BeginCombo("Add Mapping Context", "Select Asset")) {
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
void InputConfigurationPanel::DrawAction() {
    EditText("Action ID", action_.name);
    int type = static_cast<int>(action_.type);
    if(ImGui::Combo("Value Type", &type, "Button\0Axis1D\0Axis2D\0")) {
        action_.type = static_cast<InputActionType>(type);
    }
    ImGui::Checkbox("Consume Lower Priority Input", &action_.consumeInput);
    EditModifiers(action_.modifiers);
    int trigger = static_cast<int>(action_.trigger.kind);
    if(ImGui::Combo("Trigger", &trigger, "Down\0Pressed\0Released\0Hold\0Tap\0Chord\0")) {
        action_.trigger.kind = static_cast<InputTriggerKind>(trigger);
    }
    ImGui::SliderFloat("Actuation Threshold", &action_.trigger.threshold, 0, .99f);
    if(trigger == 3 || trigger == 4) {
        ImGui::DragFloat("Seconds", &action_.trigger.seconds, .01f, .01f, 60);
    }
    if(trigger == 5) {
        EditText("Required Action ID", action_.trigger.chord);
    }
}
void InputConfigurationPanel::DrawContext() {
    EditText("Context ID", context_.name);
    for(size_t index = 0; index < context_.mappings.size(); ++index) {
        auto& mapping = context_.mappings[index];
        ImGui::PushID(static_cast<int>(index));
        if(ImGui::TreeNodeEx("Mapping", ImGuiTreeNodeFlags_DefaultOpen)) {
            if(ImGui::BeginCombo("Input Action", mapping.action.c_str())) {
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
            if(ImGui::Combo("Source", &source, "Keyboard / Mouse Button\0Gamepad Button\0Left Stick X\0Left Stick Y\0Right Stick X\0Right Stick Y\0Left Trigger\0Right Trigger\0Mouse Delta X\0Mouse Delta Y\0Wheel\0")) {
                mapping.binding.source = static_cast<InputBindingSource>(source);
                mapping.binding.code = source == 1 ? NEXUS_PAD_A : source == 0 ? 32 : 0;
            }
            int code = static_cast<int>(mapping.binding.code);
            int slot = static_cast<int>(mapping.binding.slot);
            if(source == 0) {
                if(ImGui::BeginCombo("Key", ("VK " + std::to_string(code)).c_str())) {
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
                if(ImGui::InputInt("Virtual Key", &code, 0)) {
                    mapping.binding.code = static_cast<uint32_t>(std::clamp(code, 0, 255));
                }
            } else if(source == 1 && ImGui::BeginCombo("Button", ("Mask " + std::to_string(code)).c_str())) {
                for(const auto& [key, label] : {std::pair{0x1000u, "A"}, {0x2000u, "B"}, {0x4000u, "X"}, {0x8000u, "Y"},
                    {0x10u, "Start"}, {0x20u, "Back"}, {0x100u, "LB"}, {0x200u, "RB"},
                    {1u, "DPad Up"}, {2u, "DPad Down"}, {4u, "DPad Left"}, {8u, "DPad Right"}, {0x40u, "LS"}, {0x80u, "RS"}}) {
                    if(ImGui::Selectable(label, mapping.binding.code == key)) {
                        mapping.binding.code = key;
                    }
                }
                ImGui::EndCombo();
            }
            if(source >= 1 && source <= 7 && ImGui::SliderInt("Gamepad Slot", &slot, 0, 3)) {
                mapping.binding.slot = static_cast<uint32_t>(slot);
            }
            ImGui::DragFloat2("Contribution X/Y", mapping.binding.scale.data(), .01f, -100, 100);
            EditModifiers(mapping.modifiers);
            const bool remove = ImGui::SmallButton("Remove Mapping");
            ImGui::TreePop();
            if(remove) {
                context_.mappings.erase(context_.mappings.begin() + static_cast<ptrdiff_t>(index));
                ImGui::PopID();
                break;
            }
        }
        ImGui::PopID();
    }
    if(context_.mappings.size() < 256 && ImGui::Button("Add Mapping")) {
        context_.mappings.emplace_back();
    }
}
void InputConfigurationPanel::Draw(const EditorContext& context) {
    ImGui::BeginDisabled(context.session.IsPlaying());
    if(ImGui::Button("Save Input Changes")) {
        const auto result = SaveDraft();
        error_ = result ? "" : result.error().GetMessageText();
    }
    ImGui::SameLine();
    if(ImGui::Button("Discard and Reload")) {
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
    if(ImGui::Button("Refresh Assets")) {
        RefreshAssets();
    }
    if(!error_.empty()) {
        ImGui::TextWrapped("%s", error_.c_str());
    }
    if(ImGui::CollapsingHeader("Project Mapping Contexts", ImGuiTreeNodeFlags_DefaultOpen)) {
        DrawProject();
    }
    if(!edited_.empty()) {
        ImGui::SeparatorText(ProjectJson::Utf8(edited_).c_str());
        if(actionMode_) {
            DrawAction();
        } else {
            DrawContext();
        }
    }
    ImGui::EndDisabled();
    // 診断はPlay中にも表示し、現在の評価値とTrigger結果を確認できるようにする。
    if(const auto* level = context.session.GetPlayLevel()) {
        const auto& snapshot = level->EnhancedInputActions();
        ImGui::SeparatorText("Live Input");
        ImGui::Text("Focus: %s / Top Context: %s", snapshot.frame.focused ? "yes" : "no", snapshot.frame.context);
        for(uint32_t index = 0; index < snapshot.frame.count; ++index) {
            const auto& value = snapshot.frame.actions[index];
            ImGui::Text("%s: (%.3f, %.3f) events=%u", value.name, value.value[0], value.value[1], snapshot.events[index]);
        }
    }
}
}
