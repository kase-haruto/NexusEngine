#pragma once
#include "ThirdParty/imgui/imgui.h"
#include <span>
#include <cstdint>
#include <string_view>
#include <string>

namespace NexusEngine::UI {
/*-----------------------------------------------------------------------------------------
 * EditorIconDefinition
 * - 論理IDと起動時に登録される画像名の対応。GPU資源はImGuiRendererが所有する
 * - 暫定画像の参照は共有し、Panelごとのdecode / uploadを行わない
 *---------------------------------------------------------------------------------------*/
struct EditorIconDefinition {
    std::string_view id, file, registered, substitute;
};
void SetEditorIconMonochrome(std::string_view key, bool enabled);
void ClearEditorIconTheme();
void SetEditorIconTint(std::string_view key, uint32_t rgb);
void BindEditorIconTint(const std::string& key);
std::span<const EditorIconDefinition> EditorIconDefinitions();
const ImTextureRef *ResolveEditorIcon(std::string_view id);
void DrawEditorIcon(std::string_view id, ImVec2 position, float side, bool selected = false);
void EditorIcon(std::string_view id, float side = 0);
bool IconButton(std::string_view id, const char *label, bool enabled = true, bool selected = false);
bool IconTextButton(std::string_view id, const char* label);
bool IconMenuItem(std::string_view id, const char *label, bool selected = false, bool enabled = true,
                  const char *shortcut = nullptr);
} // namespace NexusEngine::UI
