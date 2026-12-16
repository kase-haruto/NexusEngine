#include "PropertyDrawerRegistry.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "ThirdParty/imgui/imgui.h"
#include "Runtime/Reflection/GamePropertyMetadata.h"
#include <cstring>
#include "Runtime/Reflection/ManagedScriptMetadata.h"

namespace NexusEngine {
namespace {
using ProjectJson::Json;

// 追加時の値は空コレクションでも型定義だけで作れる。enumは0が未定義でも最初の選択肢を使う。
Json NewElement(const Json& shape) {
    const auto kind = shape.at("kind").get<std::string>();
    if (kind == "String") {
        return "";
    }
    if (kind == "Bool") {
        return false;
    }
    if (kind == "Enum") {
        return shape.at("choices").at(0).at(0);
    }
    if (kind.starts_with("Vector")) {
        return std::vector<float>(static_cast<size_t>(kind.back() - '0'), 0.f);
    }
    return 0;
}

// 子Widgetの編集区間を一つの公開Propertyに集約し、配列操作は1クリックで履歴を確定する。
void DrawManagedField(const Json& shape, Json& data, UI::ItemStatus& status) {
    using UI::ItemStatus;
    const auto& kind = shape.at("kind").get_ref<const std::string&>();
    if (kind.starts_with("Array:") || kind.starts_with("List:")) {
        if (!ImGui::TreeNode("##items", "%s [%zu]", kind.c_str(), data.size())) {
            return;
        }
        const auto& element = shape.at("element");
        for (size_t i = 0; i < data.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text("[%zu]", i);
            ImGui::SameLine();
            ImGui::BeginDisabled(i == 0);
            const bool up = ImGui::ArrowButton("##up", ImGuiDir_Up);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(i + 1 == data.size());
            const bool down = ImGui::ArrowButton("##down", ImGuiDir_Down);
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool remove = ImGui::Button("-##remove");
            DrawManagedField(element, data.at(i), status);
            ImGui::PopID();
            // 子Widgetの参照とIDを解放してから配列を変更する。
            if (remove || up || down) {
                if (remove) {
                    data.erase(i);
                } else {
                    data.at(i).swap(data.at(up ? i - 1 : i + 1));
                }
                status = ItemStatus::Edited | ItemStatus::EditCompleted;
                break;
            }
        }
        ImGui::BeginDisabled(data.size() >= 256);
        if (ImGui::Button("+##add")) {
            data.push_back(NewElement(element));
            status = ItemStatus::Edited | ItemStatus::EditCompleted;
        }
        ImGui::EndDisabled();
        ImGui::TreePop();
        return;
    }
    if (kind.starts_with("Record:")) {
        if (ImGui::TreeNode("##record", "%s", kind.c_str() + 7)) {
            for (const auto& field : shape.at("fields")) {
                const auto& id = field.at("id").get_ref<const std::string&>();
                ImGui::PushID(id.c_str());
                ImGui::TextWrapped("%s", field.at("label").get_ref<const std::string&>().c_str());
                DrawManagedField(field, data.at(id), status);
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        return;
    }

    bool changed = false;
    ImGui::PushItemWidth(-1.f);
    if (kind == "Enum") {
        auto preview = data.dump();
        for (const auto& option : shape.at("choices")) {
            if (option.at(0) == data) {
                preview = option.at(1).get<std::string>();
                break;
            }
        }
        if (ImGui::BeginCombo("##value", preview.c_str())) {
            for (const auto& option : shape.at("choices")) {
                if (ImGui::Selectable(option.at(1).get_ref<const std::string&>().c_str(), option.at(0) == data)) {
                    data = option.at(0);
                    status = ItemStatus::Edited | ItemStatus::EditCompleted;
                }
            }
            ImGui::EndCombo();
        }
    } else if (kind == "Bool") {
        auto value = data.get<bool>();
        if (ImGui::Checkbox("##value", &value)) {
            data = value;
            status = ItemStatus::Edited | ItemStatus::EditCompleted;
        }
    } else if (kind == "Double") {
        auto value = data.get<double>();
        if (ImGui::InputDouble("##value", &value, 0, 0, "%.17g") && std::isfinite(value)) {
            data = value;
            changed = true;
        }
    } else if (kind == "Int") {
        auto value = data.get<int>();
        if (ImGui::InputInt("##value", &value, 0, 0)) {
            data = value;
            changed = true;
        }
    } else if (kind == "Float" || kind.starts_with("Vector")) {
        const int count = kind == "Float" ? 1 : kind.back() - '0';
        float values[4]{};
        for (int i = 0; i < count; ++i) {
            values[i] = (count == 1 ? data : data.at(i)).get<float>();
        }
        if (ImGui::InputScalarN("##value", ImGuiDataType_Float, values, count, nullptr, nullptr, "%.9g")) {
            for (int i = 0; i < count; ++i) {
                if (std::isfinite(values[i])) {
                    (count == 1 ? data : data.at(i)) = values[i];
                    changed = true;
                }
            }
        }
    } else {
        const auto& value = data.get_ref<const std::string&>();
        std::vector<char> buffer(16385);
        if (value.size() < buffer.size()) {
            std::memcpy(buffer.data(), value.data(), value.size());
            if (ImGui::InputText("##value", buffer.data(), buffer.size())) {
                data = buffer.data();
                changed = true;
            }
        }
    }
    ImGui::PopItemWidth();
    if (ImGui::IsItemActivated()) {
        status = status | ItemStatus::Activated;
    }
    if (changed) {
        status = status | ItemStatus::Edited;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        status = status | ItemStatus::EditCompleted;
    }
}
}

UI::ItemResult PropertyDrawerRegistry::Draw(const UI::ItemOptions& options, PropertyValue& value,
    const PropertyDescriptor& property, const LocalizationService& text) const {
    if (property.managedShape && property.kind == PropertyKind::String) {
        UI::ItemResult result;
        auto* encoded = std::get_if<std::string>(&value);
        if (!options.visible || !encoded) {
            return result;
        }
        auto checked = *encoded;
        if (!ManagedScriptMetadata::CheckEditorValue(*property.managedShape, checked)) {
            ImGui::TextWrapped("Invalid serialized field. Check the field type and string length (16384 bytes maximum).");
            return result;
        }
        auto data = Json::parse(checked, nullptr, false);
        ImGui::PushID(static_cast<int>(options.id.value));
        ImGui::BeginDisabled(!options.enabled);
        ImGui::BeginGroup();
        DrawManagedField(property.managedShape->definition, data, result.status);
        ImGui::EndGroup();
        ImGui::EndDisabled();
        ImGui::PopID();
        if (result.Changed()) {
            *encoded = data.dump();
        }
        return result;
    }
    auto it = drawers_.find(property.kind);
    if(it != drawers_.end()) return it->second(options, value, property, text);
    ImGui::TextUnformatted(text.Text("property.unsupported").c_str());
    return {};
}
void PropertyDrawerRegistry::RegisterDefaults() {
    const auto integerChoices = [](const UI::ItemOptions& options, PropertyValue& value, const PropertyDescriptor& property, const LocalizationService& text) {
        auto* integer = std::get_if<int>(&value);
        if(!integer) {
            return UI::ItemResult{};
        }
        std::vector<std::string> labels;
        std::vector<UI::EnumOption> choices;
        if(property.kind == PropertyKind::CollisionLayer) {
            for(int layer = 0; layer < 32; ++layer) {
                labels.push_back(layer == 0 ? "0 (Default)" : "Layer " + std::to_string(layer));
            }
        } else {
            for(const auto& [number, label] : property.enumValues) {
                static_cast<void>(number);
                labels.push_back(text.Text(label));
            }
        }
        for(size_t index = 0; index < labels.size(); ++index) {
            choices.push_back({property.kind == PropertyKind::CollisionLayer ? static_cast<int>(index) : property.enumValues[index].first, labels[index]});
        }
        return UI::PropertyEnum(options, *integer, choices);
    };
    Register(PropertyKind::ColliderShape, integerChoices);
    Register(PropertyKind::CollisionLayer, integerChoices);
    Register(PropertyKind::LayerMask, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* integer = std::get_if<int>(&value);
        if(!integer) {
            return UI::ItemResult{};
        }
        bool changed = false;
        ImGui::PushID(static_cast<int>(options.id.value));
        ImGui::SetNextItemWidth(options.size.x);
        uint32_t mask = static_cast<uint32_t>(*integer);
        const auto preview = mask == UINT32_MAX ? "Everything" : mask == 0 ? "Nothing" : "Selected layers";
        if(ImGui::BeginCombo("##LayerMask", preview)) {
            if(ImGui::Selectable("Everything")) {
                mask = UINT32_MAX;
                changed = true;
            }
            if(ImGui::Selectable("Nothing")) {
                mask = 0;
                changed = true;
            }
            for(uint32_t layer = 0; layer < 32; ++layer) {
                const auto bit = uint32_t{1} << layer;
                const auto label = "Layer " + std::to_string(layer);
                if(ImGui::MenuItem(label.c_str(), nullptr, (mask & bit) != 0)) {
                    mask ^= bit;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
        if(changed) {
            *integer = static_cast<int32_t>(mask);
        }
        return UI::ItemResult{changed ? UI::ItemStatus::Edited | UI::ItemStatus::EditCompleted : UI::ItemStatus::None};
    });
    Register(PropertyKind::Rotation, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::array<float, 4>>(&value);
        return typed ? UI::PropertyRotation(options, *typed) : UI::ItemResult{};
    });
    Register(PropertyKind::Color, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::array<float, 4>>(&value);
        return typed ? UI::PropertyColor(options, *typed) : UI::ItemResult{};
    });
    // ReflectionとWidget間の値変換だけを担当し、入力UIはWidgetsへ集約する。
    Register(PropertyKind::Bool, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<bool>(&value);
        return typed ? UI::PropertyBool(options, *typed) : UI::ItemResult{};
    });
    Register(PropertyKind::Int, [](const auto& options, auto& value, const auto& descriptor, const auto&) {
        auto* typed = std::get_if<int>(&value);
        if(typed && descriptor.inspectorRange) {
            const auto& [min, max] = *descriptor.inspectorRange;
            return UI::PropertyRange(options, *typed, static_cast<int>(min), static_cast<int>(max));
        }
        return typed ? UI::PropertyInt(options, *typed) : UI::ItemResult{};
    });
    Register(PropertyKind::Float, [](const auto& options, auto& value, const auto& descriptor, const auto&) {
        auto* typed = std::get_if<float>(&value);
        if(typed && descriptor.inspectorRange) {
            const auto& [min, max] = *descriptor.inspectorRange;
            return UI::PropertyRange(options, *typed, static_cast<float>(min), static_cast<float>(max));
        }
        return typed ? UI::PropertyFloat(options, *typed) : UI::ItemResult{};
    });
    Register(PropertyKind::String, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::string>(&value);
        return typed ? UI::PropertyText(options, *typed) : UI::ItemResult{};
    });
    Register(PropertyKind::Vector2, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::array<float, 2>>(&value);
        return typed ? UI::PropertyVector(options, std::span<float>{*typed}) : UI::ItemResult{};
    });
    Register(PropertyKind::Vector3, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::array<float, 3>>(&value);
        return typed ? UI::PropertyVector(options, std::span<float>{*typed}) : UI::ItemResult{};
    });
    Register(PropertyKind::Vector4, [](const auto& options, auto& value, const auto&, const auto&) {
        auto* typed = std::get_if<std::array<float, 4>>(&value);
        return typed ? UI::PropertyVector(options, std::span<float>{*typed}) : UI::ItemResult{};
    });
    Register(PropertyKind::Enum, [](const auto& options, auto& value, const auto& descriptor, const auto& text) {
        auto* typed = std::get_if<EnumValue>(&value);
        if(!typed) return UI::ItemResult{};
        std::vector<std::string> labels;
        labels.reserve(descriptor.enumValues.size());
        for(const auto& [number, key] : descriptor.enumValues) {
            static_cast<void>(number);
            labels.push_back(text.Text(key));
        }
        // 全表示名の構築後にstring_viewを作り、vector再確保で参照を無効化しない。
        std::vector<UI::EnumOption> choices;
        choices.reserve(labels.size());
        for(size_t index = 0; index < labels.size(); ++index)
            choices.push_back({descriptor.enumValues[index].first, labels[index]});
        return UI::PropertyEnum(options, typed->value, choices);
    });
}
}
