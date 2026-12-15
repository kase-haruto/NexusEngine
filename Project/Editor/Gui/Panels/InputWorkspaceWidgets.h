#pragma once
#include "Runtime/Input/InputAssets.h"
#include "ThirdParty/imgui/imgui.h"

namespace NexusEngine {
class LocalizationService;

// Enhanced Input 各列で共通のラベル・描画部品。編集状態はパネル側に置く。
namespace InputWorkspace {
std::string InputLabel(const LocalizationService& text, const char* key, const char* id);
std::string InputOptions(const LocalizationService& text, std::initializer_list<const char*> keys);
void EditText(const char* label, std::string& value, size_t capacity = 128, const char* hint = "");
void EditModifiers(std::vector<InputModifier>& values, const LocalizationService& text);
const char* TypeName(InputActionType type);
const char* TriggerName(InputTriggerKind kind);
std::string KeyName(const InputBinding& binding);
bool SameControl(const InputBinding& lhs, const InputBinding& rhs);
bool Matches(std::string_view query, std::string_view value);
void FieldLabel(const std::string& label);
void Keycap(const std::string& label, bool held = false);
void Toggle(const std::string& label, bool& value);
void BeginCard(const char* id, const std::string& title);
void EndCard();
void CopyDetails(const LocalizationService& text, const std::string& path, const std::string& identity);
}
}
