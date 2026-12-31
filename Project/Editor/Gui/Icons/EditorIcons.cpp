#include "EditorIcons.h"
#include "Editor/Gui/Widgets/FlatTreeLines.h"
#include "Editor/Gui/Widgets/InspectorSummary.h"
#include <vector>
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
                                            {"runtime.play", "play.start.png", "", ""},
                                            {"runtime.pause", "play.pause.png", "", ""},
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
                                            {"save", "file.save.png", "file.save", ""},
                                            {"save_all", "save_all.png", "", "file.save"},
                                            {"refresh", "refresh.png", "", ""},
                                            {"filter", "filter.png", "", ""},
                                            {"search", "search.png", "", ""},
                                            {"settings", "settings.png", "", ""},
                                            {"view_grid", "view_grid.png", "", ""},
                                            {"view_list", "view_list.png", "", ""},
                                            {"view_details", "view_details.png", "", ""},
                                            {"sort_ascending", "sort_ascending.png", "", ""},
                                            {"sort_descending", "sort_descending.png", "", ""},
                                            {"folder", "asset.folder.png", "asset.folder", ""},
                                            {"folder_open", "asset.folderOpen.png", "asset.folderOpen", ""},
                                            {"favorite", "favorite.png", "", ""},
                                            {"collection", "collection.png", "", ""},
                                            {"project", "project.png", "", ""},
                                            {"content", "content.png", "", "asset.folder"},
                                            {"source", "source.png", "", "component.Script"},
                                            {"plugin", "plugin.png", "", ""},
                                            {"file", "file.png", "", ""},
                                            {"asset_model", "asset.model.png", "asset.model", ""},
                                            {"asset_texture", "asset.texture.png", "asset.texture", ""},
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
                                            {"reimport", "reimport.png", "", "refresh"},
                                            {"dirty", "dirty.png", "", ""},
                                            {"warning", "warning.png", "", ""},
                                            {"error", "error.png", "", ""},
                                            {"loading", "loading.png", "", ""},
                                            {"missing", "missing.png", "", ""},
                                            {"lock", "lock.png", "", ""},
                                            {"info", "info.png", "", ""},
                                            {"asset.folder", "asset.folder.png", "", ""},
                                            {"asset.folderOpen", "asset.folderOpen.png", "", ""},
                                            {"asset.model", "asset.model.png", "", ""},
                                            {"asset.texture", "asset.texture.png", "", ""},
                                            {"component.Physics", "component.Physics.png", "", ""},
                                            {"component.Script", "component.Script.png", "", ""},
                                            {"details.Camera", "details.Camera.png", "", ""},
                                            {"details.Light", "details.Light.png", "", ""},
                                            {"details.Material", "details.Material.png", "", ""},
                                            {"details.Object", "details.Object.png", "", ""},
                                            {"details.Other", "details.Other.png", "", ""},
                                            {"details.Rendering", "details.Rendering.png", "", ""},
                                            {"edit.redo", "edit.redo.png", "", ""},
                                            {"edit.undo", "edit.undo.png", "", ""},
                                            {"file.save", "file.save.png", "", ""},
                                            {"place.cylinder", "place.cylinder.png", "", ""},
                                            {"place.door", "place.door.png", "", ""},
                                            {"place.ramp", "place.ramp.png", "", ""},
                                            {"place.recent", "place.recent.png", "", ""},
                                            {"place.stairs", "place.stairs.png", "", ""},
                                            {"place.tube", "place.tube.png", "", ""},
                                            {"place.window", "place.window.png", "", ""},
                                            {"play.pause", "play.pause.png", "", ""},
                                            {"play.resume", "play.resume.png", "", ""},
                                            {"play.start", "play.start.png", "", ""},
                                            {"play.stop", "play.stop.png", "", ""},
                                            {"project.reloadCpp", "project.reloadCpp.png", "", ""},
                                            {"viewport.cameraTools", "viewport.cameraTools.png", "", ""},
                                            {"viewport.local", "viewport.local.png", "", ""},
                                            {"viewport.rotate", "viewport.rotate.png", "", ""},
                                            {"viewport.scale", "viewport.scale.png", "", ""},
                                            {"viewport.select", "viewport.select.png", "", ""},
                                            {"viewport.show", "viewport.show.png", "", ""},
                                            {"viewport.snap", "viewport.snap.png", "", ""},
                                            {"viewport.translate", "viewport.translate.png", "", ""},
                                            {"viewport.world", "viewport.world.png", "", ""},
                                            {"asset_material_instance", "asset_material_instance.png", "", ""},
                                            {"asset_material_function", "asset_material_function.png", "", ""},
                                            {"asset_material_template", "asset_material_template.png", "", ""},
                                            {"asset_pbr_set", "asset_pbr_set.png", "", ""},
                                            {"asset_animator", "asset_animator.png", "", ""},
                                            {"asset_timeline", "asset_timeline.png", "", ""},
                                            {"project.reloadCSharp", "project.reloadCpp.png", "", ""},
                                            {"details.pin", "details.pin.png", "", ""},
                                            {"details.unpin", "details.unpin.png", "", ""},
                                            {"asset.batchEdit", "asset.batchEdit.png", "", ""},
                                            {"asset.health", "asset.health.png", "", ""},
                                            {"place.sphere", "place.sphere.png", "", ""},
                                            {"place.plane", "place.plane.png", "", ""},
                                            {"place.cone", "place.cone.png", "", ""}};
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
    if (id == "source_csharp" || id == "project.reloadCSharp") {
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
SelectedItemStyleScope::SelectedItemStyleScope(bool selected) noexcept : selected_(selected) {
    if (selected_) {
        const auto& selection = ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive);
        ImGui::PushStyleColor(ImGuiCol_Header, selection);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, selection);
    }
}

SelectedItemStyleScope::~SelectedItemStyleScope() {
    if (selected_) {
        ImGui::PopStyleColor(2);
    }
}

void DrawSelectionIndicator(bool bottom) {
    if (!ImGui::IsItemVisible()) {
        return;
    }
    const auto minimum = ImGui::GetItemRectMin();
    const auto maximum = ImGui::GetItemRectMax();
    const float thickness = std::max(1.f, ImGui::GetStyle().FontScaleMain * 2.f);
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(minimum, maximum, true);
    const auto color = ImGui::GetColorU32(ImGuiCol_CheckMark);
    // 塗りの色相だけに依存せず、縁の位置と形でも選択状態を区別する。
    if (bottom) {
        draw->AddRectFilled({minimum.x, maximum.y - thickness}, maximum, color);
    } else {
        draw->AddRectFilled(minimum, {minimum.x + thickness, maximum.y}, color);
    }
    draw->PopClipRect();
}

void PrepareFlatTreeLines(std::span<FlatTreeLineRow> rows) {
    // TreeNodeEx自体はflatのまま。全visibleを先に走査し、実際に描画する
    // clipper範囲に依存しない親子・兄弟の情報を構築する。
    std::vector<size_t> path;
    for (auto& row : rows) {
        row.parent = FlatTreeLineRow::NoParent;
        row.hasNextSibling = false;
        row.hasVisibleChildren = false;
    }
    for (size_t index = 0; index < rows.size(); ++index) {
        auto& row = rows[index];
        const size_t depth = std::min(row.depth, path.size());
        row.depth = depth;
        size_t previousSibling = FlatTreeLineRow::NoParent;
        while (path.size() > depth) {
            previousSibling = path.back();
            path.pop_back();
        }
        if (!path.empty()) {
            row.parent = path.back();
            rows[row.parent].hasVisibleChildren = true;
        }
        if (previousSibling != FlatTreeLineRow::NoParent && rows[previousSibling].parent == row.parent) {
            rows[previousSibling].hasNextSibling = true;
        }
        path.push_back(index);
    }
}

void DrawFlatTreeNodeLines(std::span<const FlatTreeLineRow> rows, size_t index, float columnStartX) {
    if (index >= rows.size()) {
        return;
    }
    const auto& row = rows[index];
    const auto minimum = ImGui::GetItemRectMin();
    const auto maximum = ImGui::GetItemRectMax();
    const auto& style = ImGui::GetStyle();
    if (maximum.y <= minimum.y || style.TreeLinesSize <= 0.f) {
        return;
    }

    // ImGuiのTreeNodeStoreStackData / TreeNodeDrawLineToChildNodeと同じ
    // disclosure arrow中心を基準とする。NoTreePushOnOpenおよび行clipperでは
    // そのstackを使えないので、現在の列clip内でDrawListだけに線を加える。
    auto* draw = ImGui::GetWindowDrawList();
    const auto clipMin = draw->GetClipRectMin();
    const auto clipMax = draw->GetClipRectMax();
    const auto color = ImGui::GetColorU32(ImGuiCol_TreeLines);
    const float font = ImGui::GetFontSize();
    const float centerY = (minimum.y + maximum.y) * .5f;
    const auto trunkX = [&](size_t depth) {
        return columnStartX + static_cast<float>(depth) * style.IndentSpacing + style.FramePadding.x + font * .5f;
    };
    const auto vertical = [&](float x, float upper, float lower) {
        if (x < clipMin.x || x >= clipMax.x) {
            return;
        }
        const float y1 = std::max(upper, clipMin.y);
        const float y2 = std::min(lower, clipMax.y);
        if (y2 > y1) {
            draw->AddLine({x, y1}, {x, y2}, color, style.TreeLinesSize);
        }
    };

    if (row.parent != FlatTreeLineRow::NoParent) {
        const float x = trunkX(rows[row.parent].depth);
        // 最後の子だけ親の幹を行中央で止める。途中の兄弟は行末まで。
        vertical(x, minimum.y, row.hasNextSibling ? maximum.y : centerY);
        const float childStart = columnStartX + static_cast<float>(row.depth) * style.IndentSpacing +
                                 style.FramePadding.x - style.ItemInnerSpacing.x;
        const float from = std::max(x, clipMin.x);
        const float to = std::min(childStart, clipMax.x);
        if (centerY >= clipMin.y && centerY < clipMax.y && to > from) {
            draw->AddLine({from, centerY}, {to, centerY}, color, style.TreeLinesSize);
        }

        // 親の後に兄弟がいる場合だけ、祖父より上の幹をこの子孫の行に通す。
        // 最後の子の下のサブツリーには外側の幹を残さない。
        for (size_t ancestor = row.parent; rows[ancestor].parent != FlatTreeLineRow::NoParent;
             ancestor = rows[ancestor].parent) {
            if (rows[ancestor].hasNextSibling) {
                vertical(trunkX(rows[rows[ancestor].parent].depth), minimum.y, maximum.y);
            }
        }
    }

    if (row.hasVisibleChildren) {
        // 展開矢印の下から次の子へつなぐ。折り畳み中は描画しない。
        vertical(trunkX(row.depth), std::min(centerY + font * .35f, maximum.y), maximum.y);
    }
}

TableTreeRowStyleScope::TableTreeRowStyleScope() noexcept {
    // 背景はTableのBgChannelへ集約する。TreeNodeの入力やナビ描画は標準のまま。
    constexpr ImVec4 transparent {0.f, 0.f, 0.f, 0.f};
    ImGui::PushStyleColor(ImGuiCol_Header, transparent);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, transparent);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, transparent);
}

TableTreeRowStyleScope::~TableTreeRowStyleScope() {
    ImGui::PopStyleColor(3);
}

void HighlightTableTreeRow(bool selected, bool hovered, bool focused) {
    if (selected) {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_HeaderActive));
    } else if (hovered || focused) {
        // 半透明のAccentを交互行色に重ね、選択の実色と区別する。
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(ImGuiCol_TextSelectedBg));
    }
    // 通常行はTable本来の交互行色を維持する。白固定の塗りは追加しない。
}

void DrawTableTreeRowSelectionIndicator(float columnStartX) {
    const auto minimum = ImGui::GetItemRectMin();
    const auto maximum = ImGui::GetItemRectMax();
    const ImVec2 markerOrigin{columnStartX, minimum.y};
    if (maximum.y <= minimum.y || maximum.x <= columnStartX) {
        return;
    }
    const float width = std::min(maximum.x - columnStartX, std::max(1.f, ImGui::GetStyle().FontScaleMain * 2.f));
    auto* draw = ImGui::GetWindowDrawList();
    // 現在のTable列のclipを保ち、高い階層深度でも同じX位置の線を描く。
    draw->PushClipRect(markerOrigin, maximum, true);
    draw->AddRectFilled(markerOrigin, {columnStartX + width, maximum.y}, ImGui::GetColorU32(ImGuiCol_CheckMark));
    draw->PopClipRect();
}

void InspectorSummary(std::string_view icon, std::string_view title, std::string_view subtitle) {
    const float width = ImGui::GetContentRegionAvail().x;
    if (width <= 0.f) {
        return;
    }
    const auto& style = ImGui::GetStyle();
    const float font = ImGui::GetFontSize();
    const float height = font * 2.45f + style.FramePadding.y * 2;
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 limit{origin.x + width, origin.y + height};
    // 操作IDは親Panelが所有する。情報カード自体はクリック/Dragの対象にしない。
    ImGui::Dummy({width, height});
    if (!ImGui::IsItemVisible()) {
        return;
    }
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, limit, true);
    draw->AddRectFilled(origin, limit, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
    draw->AddRect(origin, limit, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding);
    const float stripe = std::max(1.f, font * .13f);
    draw->AddRectFilled({origin.x + 1.f, origin.y + stripe}, {origin.x + stripe + 1.f, limit.y - stripe},
        ImGui::GetColorU32(ImGuiCol_CheckMark), stripe * .5f);
    const float side = font * 1.7f;
    const float padding = std::max(style.FramePadding.x, stripe * 2.f);
    float x = origin.x + padding;
    if (!icon.empty() && width > side + padding * 2 + font * 2) {
        DrawEditorIcon(icon, {x, origin.y + (height - side) * .5f}, side);
        x += side + style.ItemInnerSpacing.x;
    }
    if (!title.empty()) {
        draw->AddText(ImGui::GetFont(), font * 1.12f, {x, origin.y + style.FramePadding.y},
            ImGui::GetColorU32(ImGuiCol_Text), title.data(), title.data() + title.size());
    }
    if (!subtitle.empty()) {
        draw->AddText({x, origin.y + style.FramePadding.y + font * 1.27f},
            ImGui::GetColorU32(ImGuiCol_TextDisabled), subtitle.data(), subtitle.data() + subtitle.size());
    }
    draw->PopClipRect();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::BeginTooltip();
        if (!title.empty()) {
            ImGui::TextUnformatted(title.data(), title.data() + title.size());
        }
        if (!subtitle.empty()) {
            ImGui::TextUnformatted(subtitle.data(), subtitle.data() + subtitle.size());
        }
        ImGui::EndTooltip();
    }
}

void IconSectionHeading(std::string_view icon, std::string_view title) {
    const float width = ImGui::GetContentRegionAvail().x;
    if (width <= 0.f) {
        return;
    }
    const auto& style = ImGui::GetStyle();
    const float height = ImGui::GetFrameHeight();
    const auto origin = ImGui::GetCursorScreenPos();
    const ImVec2 limit{origin.x + width, origin.y + height};
    // 見出しは折り畳み・選択Buttonではない。Dummyだけで既存Layoutに
    // 高さを予約し、次の操作ItemのID scopeやDrag/Dropを変更しない。
    ImGui::Dummy({width, height});
    if (!ImGui::IsItemVisible()) {
        return;
    }
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, limit, true);
    draw->AddRectFilled(origin, limit, ImGui::GetColorU32(ImGuiCol_Header), style.FrameRounding);
    const float scale = std::max(style.FontScaleMain, .01f);
    draw->AddLine({origin.x, limit.y - .5f * scale}, {limit.x, limit.y - .5f * scale},
                  ImGui::GetColorU32(ImGuiCol_Separator), scale);
    const float side = ImGui::GetFontSize();
    ImVec2 position{origin.x + style.FramePadding.x, origin.y + (height - side) * .5f};
    if (!icon.empty()) {
        DrawEditorIcon(icon, position, side);
        position.x += side + style.ItemInnerSpacing.x;
    }
    if (!title.empty()) {
        draw->AddText(position, ImGui::GetColorU32(ImGuiCol_Text), title.data(), title.data() + title.size());
    }
    draw->PopClipRect();
    // 幅が足りない見出しもタイトル全体を確認できる。Itemは非対話で維持する。
    if (!title.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) &&
        position.x + ImGui::CalcTextSize(title.data(), title.data() + title.size()).x > limit.x) {
        ImGui::SetTooltip("%.*s", static_cast<int>(title.size()), title.data());
    }
}


bool IconButton(std::string_view id, const char *label, bool enabled, bool selected) {
    ImGui::BeginDisabled(!enabled);
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
    }
    const float side = ImGui::GetFontSize();
    const auto start = ImGui::GetCursorScreenPos();
    const auto padding = ImGui::GetStyle().FramePadding;
    // IDを画像名や翻訳から独立させ、画像の有無でクリック・focusを変えない。
    const bool pressed =
        ImGui::Button(("##" + std::string(label)).c_str(), {side + padding.x * 2, side + padding.y * 2});
    DrawEditorIcon(id, {start.x + padding.x, start.y + padding.y}, side, selected);
    if (selected) {
        DrawSelectionIndicator(true);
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
bool RestrictionButton(const char* id, const char* tooltip, bool visibility, int state, bool enabled) {
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    const float side = ImGui::GetFontSize();
    const bool clicked = ImGui::Button(("##" + std::string(id)).c_str(),
        {side + ImGui::GetStyle().FramePadding.x * 2, ImGui::GetFrameHeight()});
    ImGui::PopStyleColor();
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 center{(min.x + max.x) * .5f, (min.y + max.y) * .5f};
    const float r = side * .36f, line = std::max(1.f, side / 13.f);
    const auto color = ImGui::GetColorU32(state ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    auto* draw = ImGui::GetWindowDrawList();
    // アイコンは色だけでなく形状で状態を表示。追加のテクスチャや外部依存は不要。
    if (visibility) {
        const ImVec2 left{center.x - r, center.y}, right{center.x + r, center.y};
        draw->AddBezierQuadratic(left, {center.x, center.y - r}, right, color, line);
        draw->AddBezierQuadratic(left, {center.x, center.y + r}, right, color, line);
        draw->AddCircleFilled(center, r * .31f, color, 12);
        if (state == 1) {
            draw->AddLine({center.x - r, center.y + r}, {center.x + r, center.y - r}, color, line * 1.4f);
        }
    } else {
        draw->AddRect({center.x - r * .72f, center.y - r * .1f},
            {center.x + r * .72f, center.y + r * .8f}, color, line, line, ImDrawFlags_None);
        const float x = center.x + (state == 1 ? 0.f : r * .3f);
        draw->PathArcTo({x, center.y - r * .2f}, r * .48f, 3.14159265f, 6.28318531f, 12);
        draw->PathStroke(color, line, ImDrawFlags_None);
        if (state == 1) {
            draw->AddLine({x + r * .48f, center.y - r * .2f}, {x + r * .48f, center.y}, color, line);
        }
    }
    if (state == 2) {
        draw->AddLine({center.x - r * .65f, center.y + r}, {center.x + r * .65f, center.y + r}, color, line * 1.5f);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    ImGui::EndDisabled();
    return clicked;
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
