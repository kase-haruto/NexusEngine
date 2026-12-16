#include "EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include <algorithm>
#include <array>
#include <string>
#include <map>

namespace NexusEngine::UI {
namespace {
std::map<ImGuiContext *, std::map<std::string, bool>> monochrome;
struct IconPalette {
    std::map<std::string, uint32_t, std::less<>> colors;
    std::map<std::string, uint32_t, std::less<>> boundColors;
};
std::map<ImGuiContext*, IconPalette> iconPalettes;
const EditorIconDefinition definitions[] = {
                                            {"terminal.split", "terminal.split.png", "", ""},
                                            {"terminal.clear", "terminal.clear.png", "", ""},
                                            {"terminal.more", "terminal.more.png", "", ""},
                                            {"component.Default", "component.Default.png", "", ""},
                                            {"details.Sky", "details.Sky.png", "", ""},
                                            {"details.Fog", "details.Fog.png", "", ""},
                                            {"details.Animation", "details.Animation.png", "", ""},
                                            {"details.SkyAtmosphere", "details.SkyAtmosphere.png", "", ""},
                                            {"details.SkyLight", "details.SkyLight.png", "", ""},
                                            {"details.ExponentialHeightFog", "details.ExponentialHeightFog.png", "", ""},
                                            {"scene.entity", "scene.entity.png", "", ""},
                                            {"file.new", "file.new.png", "", ""},
                                            {"file.saveAs", "file.saveAs.png", "", ""},
                                            {"file.exit", "file.exit.png", "", ""},
                                            {"edit.cut", "edit.cut.png", "", ""},
                                            {"edit.paste", "edit.paste.png", "", ""},
                                            {"window.reset", "window.reset.png", "", ""},
                                            {"runtime.play", "runtime.play.png", "", "asset_animation"},
                                            {"runtime.pause", "runtime.pause.png", "", "dirty"},
                                            {"runtime.changes", "runtime.changes.png", "", "view_list"},
                                            {"runtime.reset", "runtime.reset.png", "", "window.reset"},
                                            {"workspace.General", "workspace.General.png", "", ""},
                                            {"workspace.Lighting", "workspace.Lighting.png", "", ""},
                                            {"workspace.Animation", "workspace.Animation.png", "", ""},
                                            {"play.mode.editor", "play.mode.editor.png", "", ""},
                                            {"play.mode.window", "play.mode.window.png", "", ""},
                                            {"file.open", "open.png", "", ""},
                                            {"edit.copy", "copy.png", "", ""},
                                            {"edit.duplicate", "duplicate.png", "", ""},
                                            {"edit.delete", "delete.png", "", ""},
                                            {"edit.preferences", "settings.png", "", ""},
                                            {"physics.open", "component.Physics.png", "", ""},
                                            {"scene.model", "asset.model.png", "", ""},
                                            {"scene.camera", "details.Camera.png", "", ""},
                                            {"scene.light", "details.Light.png", "", ""},
                                            {"scene.sky", "details.Sky.png", "", ""},
                                            {"help.iconGuide", "info.png", "", ""},
                                            {"help.about", "info.png", "", ""},
{"back", "back.png", "", "edit.undo"},
                                            {"forward", "forward.png", "", "edit.redo"},
                                            {"folder_up", "folder_up.png", "", "asset.folderOpen"},
                                            {"add", "add.png", "", ""},
                                            {"import", "import.png", "", ""},
                                            {"save", "save.png", "file.save", ""},
                                            {"save_all", "save_all.png", "", "file.save"},
                                            {"refresh", "refresh.png", "", "project.reloadCpp"},
                                            {"filter", "filter.png", "", ""},
                                            {"search", "search.png", "", ""},
                                            {"settings", "settings.png", "", "viewport.show"},
                                            {"view_grid", "view_grid.png", "", ""},
                                            {"view_list", "view_list.png", "", ""},
                                            {"view_details", "view_details.png", "", ""},
                                            {"sort_ascending", "sort_ascending.png", "", ""},
                                            {"sort_descending", "sort_descending.png", "", ""},
                                            {"folder", "folder.png", "asset.folder", ""},
                                            {"folder_open", "folder_open.png", "asset.folderOpen", ""},
                                            {"favorite", "favorite.png", "", ""},
                                            {"collection", "collection.png", "", ""},
                                            {"project", "project.png", "", ""},
                                            {"content", "content.png", "", "asset.folder"},
                                            {"source", "source.png", "", "component.Script"},
                                            {"plugin", "plugin.png", "", ""},
                                            {"file", "file.png", "", ""},
                                            {"asset_model", "asset_model.png", "asset.model", ""},
                                            {"asset_texture", "asset_texture.png", "asset.texture", ""},
                                            {"asset_material", "asset_material.png", "", "details.Material"},
                                            {"asset_level", "asset_level.png", "", ""},
                                            {"asset_prefab", "asset_prefab.png", "", ""},
                                            {"asset_animation", "asset_animation.png", "", ""},
                                            {"asset_curve", "asset_curve.png", "", ""},
                                            {"asset_input_action", "asset_input_action.png", "", "settings"},
                                            {"asset_input_context", "asset_input_context.png", "", "settings"},
                                            {"asset_audio", "asset_audio.png", "", ""},
                                            {"asset_shader", "asset_shader.png", "", ""},
                                            {"source_cpp", "source_cpp.png", "", "component.Script"},
                                            {"source_header", "source_header.png", "", "component.Script"},
                                            {"source_csharp", "source_csharp.png", "", "component.Script"},
                                            {"open", "open.png", "", ""},
                                            {"rename", "rename.png", "", ""},
                                            {"duplicate", "duplicate.png", "", "copy"},
                                            {"delete", "delete.png", "", ""},
                                            {"copy", "copy.png", "", ""},
                                            {"move", "move.png", "", ""},
                                            {"copy_path", "copy_path.png", "", ""},
                                            {"explorer", "explorer.png", "", "asset.folderOpen"},
                                            {"code_editor", "code_editor.png", "", "component.Script"},
                                            {"references", "references.png", "", ""},
                                            {"dependencies", "dependencies.png", "", ""},
                                            {"reimport", "reimport.png", "", "project.reloadCpp"},
                                            {"dirty", "dirty.png", "", ""},
                                            {"warning", "warning.png", "", ""},
                                            {"error", "error.png", "", ""},
                                            {"loading", "loading.png", "", ""},
                                            {"missing", "missing.png", "", ""},
                                            {"lock", "lock.png", "", ""},
                                            {"info", "info.png", "", ""}};
const char *Symbol(std::string_view id) {
    if (id == "terminal.split") {
        return "||";
    }
    if (id == "terminal.clear") {
        return "CLR";
    }
    if (id == "terminal.more") {
        return "...";
    }
    if (id == "back") {
        return "<";
    }
    if (id == "forward") {
        return ">";
    }
    if (id == "folder_up") {
        return "^";
    }
    if (id == "add") {
        return "+";
    }
    if (id == "save" || id == "save_all") {
        return "S";
    }
    if (id == "refresh" || id == "reimport") {
        return "R";
    }
    if (id == "filter") {
        return "F";
    }
    if (id == "search") {
        return "?";
    }
    if (id == "settings") {
        return "...";
    }
    if (id == "view_grid") {
        return "#";
    }
    if (id == "view_list" || id == "view_details") {
        return "=";
    }
    if (id == "sort_ascending") {
        return "A^";
    }
    if (id == "sort_descending") {
        return "Av";
    }
    if (id == "favorite") {
        return "*";
    }
    if (id == "delete" || id == "error" || id == "missing") {
        return "X";
    }
    if (id == "warning" || id == "dirty") {
        return "!";
    }
    if (id == "source_cpp") {
        return "C+";
    }
    if (id == "source_header") {
        return "H";
    }
    if (id == "source_csharp") {
        return "C#";
    }
    if(id == "runtime.pause") {
        return "||";
    }
    if (id == "asset_animation" || id == "runtime.play") {
        return ">";
    }
    if (id == "asset_audio") {
        return "~";
    }
    if (id == "asset_curve") {
        return "/";
    }
    if (id == "collection") {
        return "{}";
    }
    return "[]";
}
} // namespace
void SetEditorIconMonochrome(std::string_view key, bool enabled) {
    monochrome[ImGui::GetCurrentContext()][std::string(key)] = enabled;
}
void ClearEditorIconTheme() {
    monochrome.erase(ImGui::GetCurrentContext());
    iconPalettes.erase(ImGui::GetCurrentContext());
}
void BindEditorIconTint(const std::string& key) {
    const auto palette = iconPalettes.find(ImGui::GetCurrentContext());
    if (palette == iconPalettes.end()) {
        return;
    }
    const auto color = palette->second.colors.find(key);
    const auto* texture = FindEditorIcon(key);
    if (color != palette->second.colors.end() && texture && texture->_TexData) {
        palette->second.boundColors[std::string(key)] = color->second;
    }
}
void SetEditorIconTint(std::string_view key, uint32_t rgb) {
    auto& colors = iconPalettes[ImGui::GetCurrentContext()].colors;
    const auto entry = colors.insert_or_assign(std::string(key), rgb).first;
    BindEditorIconTint(entry->first);
}
std::span<const EditorIconDefinition> EditorIconDefinitions() {
    return definitions;
}
EditorIconRegion ResolveEditorIconRegion(const ImTextureRef& texture, float side) {
    // Content Browser向けの画像だけ、大表示用の256px領域を同じテクスチャに追加する。
    const auto* data = texture._TexData;
    if (!data) {
        return {};
    }
    const bool largeTier = data->Width == 336 && data->Height == 260;
    if (!largeTier && (data->Width != 76 || data->Height != 104)) {
        return {};
    }
    ImVec4 tint = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const auto palette = iconPalettes.find(ImGui::GetCurrentContext());
    if (palette != iconPalettes.end()) {
        // キーの現在の登録先だけを参照し、解放済みテクスチャのアドレスを保持しない。
        const auto color = std::ranges::find_if(palette->second.boundColors, [data](const auto& entry) {
            const auto* texture = FindEditorIcon(entry.first);
            return texture && texture->_TexData == data;
        });
        if (color != palette->second.boundColors.end()) {
            const auto bg = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
            // 旧来の色相を使い、明るいテーマ上では同系色を暗くして輪郭のコントラストを確保する。
            const float intensity = .2126f*bg.x + .7152f*bg.y + .0722f*bg.z > .55f ? .51f : 1.f;
            const float scale = intensity / 255.f;
            tint.x = static_cast<float>((color->second >> 16) & 255) * scale;
            tint.y = static_cast<float>((color->second >> 8) & 255) * scale;
            tint.z = static_cast<float>(color->second & 255) * scale;
        }
    }
    const auto scale = ImGui::GetWindowViewport()->FramebufferScale;
    const float physicalSide = side * std::max(scale.x, scale.y);
    const float width = static_cast<float>(data->Width);
    const float height = static_cast<float>(data->Height);
    if (physicalSide <= 24.f) {
        return {{2.f / width, 2.f / height}, {26.f / width, 26.f / height}, true, tint};
    }
    if (largeTier && physicalSide > 72.f) {
        return {{78.f / width, 2.f / height}, {334.f / width, 258.f / height}, true, tint};
    }
    return {{2.f / width, 30.f / height}, {74.f / width, 102.f / height}, true, tint};
}

const ImTextureRef *ResolveEditorIcon(std::string_view id) {
    const auto found = std::ranges::find(definitions, id, &EditorIconDefinition::id);
    if (found != std::end(definitions) && !found->registered.empty()) {
        if (const auto *texture = FindEditorIcon(std::string(found->registered))) {
            return texture;
        }
    }
    const auto imageKey = found == std::end(definitions) ? id : found->file.substr(0, found->file.size() - 4);
    if (const auto *texture = FindEditorIcon(std::string(imageKey))) {
        return texture;
    }
    if (found != std::end(definitions) && !found->substitute.empty()) {
        return FindEditorIcon(std::string(found->substitute));
    }
    return FindEditorIcon("file");
}
void DrawEditorIcon(std::string_view id, ImVec2 position, float side, bool selected) {
    const auto color = ImGui::GetColorU32(selected ? ImGuiCol_CheckMark : ImGuiCol_Text);
    auto *draw = ImGui::GetWindowDrawList();
    if (const auto *image = ResolveEditorIcon(id)) {
        const auto region = ResolveEditorIconRegion(*image, side);
        draw->AddImage(*image, position, {position.x + side, position.y + side}, region.uv0, region.uv1, [&] {
            if (region.monochrome) {
                return selected ? color : ImGui::GetColorU32(region.tint);
            }
            const auto theme = monochrome.find(ImGui::GetCurrentContext());
            if (theme != monochrome.end()) {
                for (const auto &[key, tinted] : theme->second) {
                    if (tinted && FindEditorIcon(key) == image) {
                        return color;
                    }
                }
            }
            return ImGui::GetColorU32(ImVec4{1, 1, 1, 1});
        }());
        return;
    }
    // 画像未配置でもサイズと操作領域は変えず、文字記号をテーマ色で描く。
    // GPU資源を増やさず、画像の追加は次回起動時の既存loaderだけで反映する。
    draw->AddRect(position, {position.x + side, position.y + side}, color, side * .15f);
    const auto *symbol = Symbol(id);
    const auto size = ImGui::CalcTextSize(symbol);
    const float scale = std::min(1.f, side * .85f / std::max(1.f, size.x));
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize() * scale,
                  {position.x + (side - size.x * scale) * .5f, position.y + (side - size.y * scale) * .5f}, color,
                  symbol);
}
void EditorIcon(std::string_view id, float side) {
    if (side <= 0) {
        side = ImGui::GetFontSize();
    }
    const auto position = ImGui::GetCursorScreenPos();
    ImGui::Dummy({side, side});
    DrawEditorIcon(id, position, side);
}
bool IconButton(std::string_view id, const char *label, bool enabled, bool selected) {
    ImGui::BeginDisabled(!enabled);
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
    }
    const float side = ImGui::GetFontSize();
    const auto start = ImGui::GetCursorScreenPos();
    const auto padding = ImGui::GetStyle().FramePadding;
    // IDを画像名や翻訳から独立させ、画像の有無でクリック・focusを変えない。
    const bool pressed =
        ImGui::Button(("##" + std::string(label)).c_str(), {side + padding.x * 2, side + padding.y * 2});
    DrawEditorIcon(id, {start.x + padding.x, start.y + padding.y}, side, selected);
    if (selected) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        const auto title = std::string_view(label).substr(0, std::string_view(label).find("##"));
        ImGui::SetTooltip("%.*s", static_cast<int>(title.size()), title.data());
    }
    ImGui::EndDisabled();
    return pressed;
}
bool IconMenuItem(std::string_view id, const char *label, bool selected, bool enabled, const char *shortcut) {
    const auto start = ImGui::GetCursorScreenPos();
    const float side = ImGui::GetFontSize();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + side + ImGui::GetStyle().ItemInnerSpacing.x);
    const bool pressed = ImGui::MenuItem(label, shortcut, selected, enabled);
    ImGui::BeginDisabled(!enabled);
    DrawEditorIcon(id, {start.x, ImGui::GetItemRectMin().y + (ImGui::GetItemRectSize().y - side) * .5f}, side,
                   selected);
    ImGui::EndDisabled();
    return pressed;
}
bool IconTextButton(std::string_view id, const char* label) {
    const auto start = ImGui::GetCursorScreenPos();
    const auto padding = ImGui::GetStyle().FramePadding;
    const auto size = ImGui::CalcTextSize(label, nullptr, true);
    const float side = ImGui::GetFontSize();
    // 標準ButtonのIDとlabelを維持する。左に画像幅を予約し、textは右へ揃える。
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {1.f, .5f});
    const bool pressed = ImGui::Button(label, {size.x + side + ImGui::GetStyle().ItemInnerSpacing.x + padding.x * 2,
                                              std::max(size.y, side) + padding.y * 2});
    ImGui::PopStyleVar();
    DrawEditorIcon(id, {start.x + padding.x, start.y + padding.y}, side);
    return pressed;
}
} // namespace NexusEngine::UI
