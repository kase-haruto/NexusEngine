#include "NodeEditor.h"
#include "ThirdParty/imnodes/imnodes_internal.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <set>
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/AssetItemWidget.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Services/LocalizationService.h"

namespace NexusEngine::UI {
struct NodeEditor::Impl {
    ImNodesContext* context = nullptr;
    ImNodesContext* previous = nullptr;
    NodeTheme theme;
    float zoom = 1;
    std::string search;
    bool paletteSearchActive = false, miniMap = true;
    float baseFont = 18.f;
    uint32_t nextGroupId = 1;
    struct Group {
        uint32_t id = 0;
        std::vector<int> members;
        std::array<char, 96> title = {"Comment"};
    };
    std::vector<Group> groups;
    std::vector<int> align;
    int axis = 0;
    int hoveredWire = 0;
    bool hasHoveredWire = false;
    ImGuiStyle gui;
    ImNodesStyle nodes;
    std::vector<int> errors; //< 描画済み領域に診断枠を追加するノードだけ保持
    std::vector<int> arrows; //< Canvasの描画中に登録された有向Link
    bool session = false, canvas = false;
};
NodeEditor::NodeEditor() : impl_(std::make_unique<Impl>()) {
}
NodeEditor::~NodeEditor() {
    if(impl_->canvas) {
        EndCanvas();
    }
    if(impl_->session) {
        EndSession();
    }
    if(impl_->context) {
        ImNodes::DestroyContext(impl_->context);
    }
}
void NodeEditor::BeginSession() {
    if(impl_->session) {
        throw std::logic_error("A node editor session cannot be reentered.");
    }
    impl_->previous = ImNodes::GetCurrentContext();
    if(!impl_->context) {
        impl_->context = ImNodes::CreateContext();
    }
    ImNodes::SetCurrentContext(impl_->context);
    ImNodes::GetIO().LinkDetachWithModifierClick.Modifier = &ImGui::GetIO().KeyCtrl;
    impl_->session = true;
}
void NodeEditor::EndSession() {
    if(impl_->canvas) {
        EndCanvas();
    }
    ImNodes::SetCurrentContext(impl_->previous);
    impl_->session = false;
}
void NodeEditor::BeginCanvas(float zoom, bool detachLinksWithPinDrag) {
    if(!impl_->session || impl_->canvas || !std::isfinite(zoom) || zoom <= 0) {
        throw std::logic_error("A node canvas requires an active session and positive zoom.");
    }
    impl_->theme.ApplyEditorTheme();
    impl_->baseFont = ImGui::GetFontSize();
    impl_->gui = ImGui::GetStyle();
    impl_->nodes = ImNodes::GetStyle();
    ImGui::GetStyle().ScaleAllSizes(zoom);
    ImGui::PushFont(nullptr, impl_->gui.FontSizeBase * (std::max)(.65f, zoom));
    auto& style = ImNodes::GetStyle();
    // 小目盛と主目盛の強さを分け、テーマ変更後も背景とノードの境界を保つ。
    style.Flags |= ImNodesStyleFlags_GridLinesPrimary;
    const auto& theme = impl_->theme;
    impl_->zoom = zoom;
    style.GridSpacing = theme.spacing * zoom;
    style.NodeCornerRounding = theme.rounding;
    style.PinCircleRadius = theme.radius;
    style.PinTriangleSideLength = theme.triangle;
    style.LinkThickness = theme.wire;
    style.Colors[ImNodesCol_GridBackground] = theme.grid;
    style.Colors[ImNodesCol_GridLine] = theme.minor;
    style.Colors[ImNodesCol_GridLinePrimary] = theme.major;
    style.Colors[ImNodesCol_NodeOutline] = theme.outline;
    style.Colors[ImNodesCol_TitleBar] = theme.TitleBackground(theme.slate);
    style.Colors[ImNodesCol_TitleBarHovered] = theme.TitleBackground(theme.blue);
    style.Colors[ImNodesCol_TitleBarSelected] = theme.TitleBackground(theme.blue);
    style.Colors[ImNodesCol_MiniMapBackground] = theme.surface;
    style.Colors[ImNodesCol_MiniMapBackgroundHovered] = theme.surface;
    style.Colors[ImNodesCol_MiniMapOutline] = theme.outline;
    style.Colors[ImNodesCol_MiniMapOutlineHovered] = theme.selection;
    style.Colors[ImNodesCol_MiniMapNodeBackground] = theme.minor;
    style.Colors[ImNodesCol_MiniMapNodeBackgroundHovered] = theme.major;
    style.Colors[ImNodesCol_MiniMapNodeBackgroundSelected] = theme.selection;
    style.Colors[ImNodesCol_MiniMapNodeOutline] = theme.outline;
    style.Colors[ImNodesCol_MiniMapLink] = theme.major;
    style.Colors[ImNodesCol_MiniMapLinkSelected] = theme.selection;
    style.Colors[ImNodesCol_MiniMapCanvas] = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
    style.Colors[ImNodesCol_MiniMapCanvasOutline] = theme.selection;
    for (auto index : {ImNodesCol_NodeBackground, ImNodesCol_NodeBackgroundHovered, ImNodesCol_NodeBackgroundSelected}) {
        style.Colors[index] = theme.surface;
    }
    style.NodeCornerRounding *= zoom;
    style.NodePadding = {style.NodePadding.x*zoom, style.NodePadding.y*zoom};
    style.NodeBorderThickness *= zoom;
    style.LinkThickness *= zoom;
    style.LinkHoverDistance *= zoom;
    style.PinCircleRadius *= zoom;
    style.PinQuadSideLength *= zoom;
    style.PinTriangleSideLength *= zoom;
    style.PinLineThickness *= zoom;
    style.PinHoverRadius *= zoom;
    style.PinOffset *= zoom;
    style.MiniMapPadding = {style.MiniMapPadding.x*zoom, style.MiniMapPadding.y*zoom};
    style.MiniMapOffset = {style.MiniMapOffset.x*zoom, style.MiniMapOffset.y*zoom};
    ImNodes::PushAttributeFlag(detachLinksWithPinDrag
        ? ImNodesAttributeFlags_EnableLinkDetachWithDragClick
        : ImNodesAttributeFlags_None);
    ImGui::PushID(impl_->context);
    ImNodes::BeginNodeEditor();
    impl_->arrows.clear();
    impl_->errors.clear();
    impl_->canvas = true;
}
void NodeEditor::EndCanvas() {
    auto& context = *impl_->context;
    auto* background = context.CanvasDrawList;
    const auto& theme = impl_->theme;
    // チャンネル0はグリッドとリンクの間。コメントはノードのヒットテストを遮らない。
    background->ChannelsSetCurrent(0);
    for (const auto& group : impl_->groups) {
        ImRect rect(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (const int index : context.NodeIdxSubmissionOrder) {
            const auto& node = context.EditorCtx->Nodes.Pool[index];
            if (std::ranges::find(group.members, node.Id) != group.members.end()) {
                rect.Add(node.Rect);
            }
        }
        if (rect.IsInverted()) {
            continue;
        }
        rect.Expand(theme.commentMargin * impl_->zoom);
        rect.Min.y -= ImGui::GetTextLineHeightWithSpacing();
        rect.Max.x = (std::max)(rect.Max.x, rect.Min.x + ImGui::CalcTextSize(group.title.data()).x + theme.commentMargin);
        background->AddRectFilled(rect.Min, rect.Max, ImGui::GetColorU32(theme.comment, .12f), theme.rounding);
        background->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(theme.comment, .65f), theme.rounding);
        background->AddText(rect.Min + ImVec2(6, 3), theme.comment, group.title.data());
    }
    ImNodes::EndNodeEditor();
    impl_->hasHoveredWire = ImNodes::IsLinkHovered(&impl_->hoveredWire);
    // メニューは描画後に開くため、次の座標同期直前に一度だけ整列を反映する。
    if (!impl_->align.empty()) {
        float anchor = (std::numeric_limits<float>::max)();
        std::vector<int> targets;
        for (const int index : context.NodeIdxSubmissionOrder) {
            const auto& node = context.EditorCtx->Nodes.Pool[index];
            if (node.Draggable && std::ranges::find(impl_->align, node.Id) != impl_->align.end()) {
                targets.push_back(node.Id);
                anchor = (std::min)(anchor, NodePosition(node.Id)[impl_->axis]);
            }
        }
        for (int id : targets) {
            auto position = NodePosition(id);
            position[impl_->axis] = anchor;
            SetNodePosition(id, position);
        }
        impl_->align.clear();
    }
    // EndNodeEditorで確定したピン座標を使うため、ノードの移動にも矢印が追従する。
    auto& editor = *impl_->context->EditorCtx;
    auto* draw = impl_->context->CanvasDrawList;
    if(draw && !impl_->arrows.empty()) {
        const auto bounds = impl_->context->CanvasRectScreenSpace;
        draw->PushClipRect(bounds.Min, bounds.Max, true);
        for(int id : impl_->arrows) {
            const auto index = editor.Links.IdMap.GetInt(static_cast<ImGuiID>(id), -1);
            if(index < 0) {
                continue;
            }
            const auto& edge = editor.Links.Pool[index];
            const auto start = editor.Pins.Pool[edge.StartPinIdx].Pos;
            const auto end = editor.Pins.Pool[edge.EndPinIdx].Pos;
            const float separation = std::hypot(end.x - start.x, end.y - start.y);
            if(separation < 12) {
                continue;
            }
            const float bend = separation * .25f;
            const ImVec2 a{start.x + bend, start.y}, b{end.x - bend, end.y};
            const ImVec2 center{(start.x + 3 * a.x + 3 * b.x + end.x) / 8, (start.y + 3 * a.y + 3 * b.y + end.y) / 8};
            const ImVec2 tangent{end.x + b.x - a.x - start.x, end.y + b.y - a.y - start.y};
            const float length = std::hypot(tangent.x, tangent.y);
            if(length < .001f) {
                continue;
            }
            const ImVec2 forward{tangent.x * 6 / length, tangent.y * 6 / length};
            const ImVec2 normal{-forward.y * .55f, forward.x * .55f};
            draw->AddTriangleFilled(center + forward, center - forward + normal, center - forward - normal,
                edge.ColorStyle.Base);
        }
        draw->PopClipRect();
    }
    // 当フレームの選択とドラッグ位置は EndNodeEditor の後で確定する。
    if (draw) {
        const auto bounds = impl_->context->CanvasRectScreenSpace;
        draw->PushClipRect(bounds.Min, bounds.Max, true);
        for (const auto id : SelectedNodes()) {
            const auto index = editor.Nodes.IdMap.GetInt(static_cast<ImGuiID>(id), -1);
            if (index >= 0) {
                const auto& rect = editor.Nodes.Pool[index].Rect;
                draw->AddRect(rect.Min, rect.Max, theme.selection,
                    ImNodes::GetStyle().NodeCornerRounding, 2.f);
            }
        }
        for (const auto id : impl_->errors) {
            const auto index = editor.Nodes.IdMap.GetInt(static_cast<ImGuiID>(id), -1);
            if (index >= 0) {
                const auto& rect = editor.Nodes.Pool[index].Rect;
                constexpr ImVec2 inset{3.f, 3.f};
                draw->AddRect(rect.Min + inset, rect.Max - inset, theme.error,
                    ImNodes::GetStyle().NodeCornerRounding);
            }
        }
        draw->PopClipRect();
    }
    ImGui::PopID();
    ImNodes::PopAttributeFlag();
    ImGui::PopFont();
    ImGui::GetStyle() = impl_->gui;
    ImNodes::GetStyle() = impl_->nodes;
    impl_->canvas = false;
}
NodeTheme& NodeEditor::Theme() {
    return impl_->theme;
}

void NodeEditor::DrawNode(const NodeDef& def) {
    auto& context = *impl_->context;
    const auto& theme = impl_->theme;
    const auto header = theme.TitleBackground(def.error ? theme.error : theme.Header(def.category));
    // 本体とタイトルを同じ背景チャンネルに描く。前景のテキストや選択順は ImNodes に任せる。
    for (auto index : {ImNodesCol_NodeBackground, ImNodesCol_NodeBackgroundHovered, ImNodesCol_NodeBackgroundSelected}) {
        ImNodes::PushColorStyle(index, 0);
    }
    PushTitleColor(0);
    BeginNode(def.id, def.error);
    PopTitleColor();
    for (int i = 0; i < 3; ++i) {
        ImNodes::PopColorStyle();
    }
    SetDraggable(def.id, def.draggable);
    ImGui::PushStyleColor(ImGuiCol_Text, theme.TitleText(header));
    BeginTitle();
    ImGui::TextUnformatted(def.title.c_str());
    if (def.error && !def.diagnostic.empty()) {
        ImGui::SetItemTooltip("%s", def.diagnostic.c_str());
    }
    float width = (std::max)(ImGui::GetItemRectSize().x, theme.minimumWidth * impl_->zoom);
    EndTitle();
    ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_Text, theme.text);
    const auto drawPins = [&](PinDirection direction) {
        for (const auto& pin : def.pins) {
            if (pin.direction != direction) {
                continue;
            }
            const auto style = theme.Pin(pin.type);
            const auto shape = style.shape == PinShape::Triangle ?
                (pin.connected ? ImNodesPinShape_TriangleFilled : ImNodesPinShape_Triangle) :
                (pin.connected ? ImNodesPinShape_CircleFilled : ImNodesPinShape_Circle);
            ImNodes::PushColorStyle(ImNodesCol_Pin, style.color);
            ImNodes::PushColorStyle(ImNodesCol_PinHovered, theme.white);
            if (direction == PinDirection::Input) {
                ImNodes::BeginInputAttribute(pin.id, shape);
                ImGui::TextUnformatted(pin.name.c_str());
                if (pin.ShowsDefault()) {
                    ImGui::SameLine();
                    pin.drawDefault();
                }
                EndInput();
                width = (std::max)(width, ImGui::GetItemRectSize().x);
            } else {
                ImNodes::BeginOutputAttribute(pin.id, shape);
                const float gap = width - ImGui::CalcTextSize(pin.name.c_str()).x;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.f, gap));
                ImGui::TextUnformatted(pin.name.c_str());
                EndOutput();
            }
            ImNodes::PopColorStyle();
            ImNodes::PopColorStyle();
        }
    };
    drawPins(PinDirection::Input);
    if (def.body) {
        BeginStatic(def.bodyId);
        def.body();
        EndStatic();
        width = (std::max)(width, ImGui::GetItemRectSize().x);
    }
    drawPins(PinDirection::Output);
    ImGui::PopStyleColor();
    EndNode();

    // EndNode で確定した実寸を使い、前フレームの幅を次のレイアウトに戻さない。
    const auto& node = context.EditorCtx->Nodes.Pool[context.CurrentNodeIdx];
    const auto& rect = node.Rect;
    auto* draw = context.CanvasDrawList;
    const int foreground = draw->_Splitter._Current;
    draw->ChannelsSetCurrent(foreground - 1);
    const float shift = theme.shadowOffset * impl_->zoom;
    const ImVec2 offset(shift * .6f, shift);
    const float radius = node.LayoutStyle.CornerRounding;
    draw->AddRectFilled(rect.Min + offset, rect.Max + offset, theme.shadow, radius);
    draw->AddRectFilled(rect.Min, rect.Max, theme.surface, radius);
    const ImVec2 end(rect.Max.x, node.TitleBarContentRect.Max.y + node.LayoutStyle.Padding.y);
    draw->AddRectFilled(rect.Min, end, header, radius, ImDrawFlags_RoundCornersTop);
    draw->ChannelsSetCurrent(foreground);
}

void NodeEditor::DrawWire(const WireDef& wire) {
    const auto& theme = impl_->theme;
    const auto color = wire.active ? theme.selection : theme.Pin(wire.type).color;
    const auto base = ImGui::ColorConvertU32ToFloat4(color);
    const auto highlight = ImGui::ColorConvertFloat4ToU32({.4f + .6f * base.x, .4f + .6f * base.y, .4f + .6f * base.z, 1});
    ImNodes::PushColorStyle(ImNodesCol_LinkHovered, highlight);
    ImNodes::PushColorStyle(ImNodesCol_LinkSelected, theme.selection);
    Link(wire.id, wire.output, wire.input, color, wire.directed);
    ImNodes::PopColorStyle();
    ImNodes::PopColorStyle();
    auto& context = *impl_->context;
    const auto& editor = *context.EditorCtx;
    const auto index = editor.Links.IdMap.GetInt(wire.id, -1);
    if (index < 0 || (!editor.SelectedLinkIndices.contains(index) &&
        !(impl_->hasHoveredWire && impl_->hoveredWire == wire.id))) {
        return;
    }
    // ImNodes の線幅は全体設定のため、強調する線だけ同じ制御点で下描きする。
    const auto& link = editor.Links.Pool[index];
    const auto point = [&](int pinIndex, bool output) {
        const auto& pin = editor.Pins.Pool[pinIndex];
        const auto& rect = editor.Nodes.Pool[pin.ParentNodeIdx].Rect;
        return ImVec2(output ? rect.Max.x : rect.Min.x, pin.AttributeRect.GetCenter().y);
    };
    const auto a = point(link.StartPinIdx, true);
    const auto b = point(link.EndPinIdx, false);
    const ImVec2 bend(.25f * std::hypot(b.x - a.x, b.y - a.y), 0);
    auto* draw = context.CanvasDrawList;
    const int channel = draw->_Splitter._Current;
    draw->ChannelsSetCurrent(0);
    draw->AddBezierCubic(a, a + bend, b - bend, b,
        editor.SelectedLinkIndices.contains(index) ? theme.selection : highlight, (theme.wire + theme.emphasis) * impl_->zoom);
    draw->ChannelsSetCurrent(channel);
}

bool NodeEditor::DroppedPin(int& pin) const {
    int target = 0;
    return ImNodes::IsLinkDropped(&pin, false) && !ImNodes::IsPinHovered(&target) &&
        !HoveredNode(target) && impl_->context->CanvasRectScreenSpace.Contains(ImGui::GetMousePos());
}

void NodeEditor::ConnectionFeedback(const std::function<bool(int,int)>& accepts) const {
    const auto& editor = *impl_->context->EditorCtx;
    const auto& action = editor.ClickInteraction;
    int target = 0;
    if (action.Type == ImNodesClickInteractionType_LinkCreation && ImNodes::IsPinHovered(&target)) {
        const auto& pin = editor.Pins.Pool[action.LinkCreation.StartPinIdx];
        if (pin.Id != target) {
            const bool valid = pin.Type == ImNodesAttributeType_Output ? accepts(pin.Id, target) : accepts(target, pin.Id);
            ImGui::SetTooltip("%s", valid ? "Connect" : "Incompatible");
        }
    }
}

NodeEditor::NavigationActions NodeEditor::Navigation(float zoom, bool hasSelection, const LocalizationService& text) {
    NavigationActions actions;
    actions.requestedZoom = zoom;
    // 各Documentが所有するzoomやnode位置に触れず、canvasの前で要求だけ返す。
    ImGui::PushID(impl_->context);
    const float fullWidth = (std::max)(1.f, ImGui::GetContentRegionAvail().x);
    const auto button = [&](std::string_view key, const char* id, bool enabled, bool sameLine, bool selected = false) {
        const auto label = text.Label(key, id);
        const float width = (std::min)(fullWidth, ImGui::CalcTextSize(label.c_str(), nullptr, true).x +
            ImGui::GetStyle().FramePadding.x * 2.f);
        if (sameLine) {
            UI::ContinueToolbarRow(width);
        }
        ImGui::BeginDisabled(!enabled);
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        }
        const bool pressed = ImGui::Button(label.c_str(), {width, 0.f});
        if (selected) {
            UI::DrawSelectionIndicator(true);
            ImGui::PopStyleColor();
        }
        ImGui::EndDisabled();
        return pressed;
    };
    actions.frameAll = button("node.nav.fitAll", "NodeFitAll", true, false);
    actions.frameSelection = button("node.nav.fitSelection", "NodeFitSelection", hasSelection, true);
    if (button("node.nav.zoomOut", "NodeZoomOut", zoom > .25f, true)) {
        actions.requestedZoom = std::clamp(zoom / 1.15f, .25f, 2.f);
    }
    if (button("node.nav.zoomIn", "NodeZoomIn", zoom < 2.f, true)) {
        actions.requestedZoom = std::clamp(zoom * 1.15f, .25f, 2.f);
    }
    if (button("node.nav.reset", "NodeZoomReset", true, true)) {
        actions.requestedZoom = 1.f;
    }
    if (button("node.nav.minimap", "NodeMiniMap", true, true, impl_->miniMap)) {
        impl_->miniMap = !impl_->miniMap;
    }
    const auto percent = std::to_string(static_cast<int>(std::round(zoom * 100.f))) + "%";
    UI::ContinueToolbarRow(ImGui::CalcTextSize(percent.c_str()).x);
    ImGui::TextDisabled("%s", percent.c_str());
    ImGui::PopID();
    return actions;
}

int NodeEditor::Palette(const std::vector<PaletteEntry>& entries, const LocalizationService* text) {
    auto& search = impl_->search;
    ImGui::PushID(impl_->context);
    if (ImGui::IsWindowAppearing()) {
        search.clear();
        impl_->paletteSearchActive = false;
        ImGui::SetKeyboardFocusHere();
    }
    const float font = ImGui::GetFontSize();
    const float width = (std::max)(font*6.f, (std::min)(font*23.f, ImGui::GetMainViewport()->WorkSize.x*.8f));
    const auto translated = [&](std::string_view key, const char* fallback) {
        return text ? text->Text(key) : std::string(fallback);
    };
    const auto hint = translated("node.palette.search", "Search nodes");
    const bool wasSearchActive = impl_->paletteSearchActive;
    UI::SearchBar("NodePaletteSearch", search, hint.c_str(), width);
    const bool searchActive = ImGui::IsItemActive();
    impl_->paletteSearchActive = searchActive;
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    // IME確定やInputTextのEnterがNode生成にならないよう検索欄の操作を分離する。
    // Enterで入力が終了した場合は先頭結果へfocusを移すだけ。次の明示Enterで選択する。
    bool focusFirst = enter && wasSearchActive && !searchActive;
    const bool suppressEnter = enter && (wasSearchActive || searchActive);
    const auto ranked = RankPaletteEntries(entries, search);
    ImGui::TextDisabled("%s", (std::to_string(ranked.size()) + " / " + std::to_string(entries.size())).c_str());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", translated("node.palette.keys", "Tab or arrows to navigate; Enter selects a result.").c_str());
    }
    int result = -1;
    if (ImGui::BeginChild("Node palette", {width,
        ImGui::GetFrameHeightWithSpacing() * (std::min)(12.f, 2.f + static_cast<float>(ranked.size()))},
        ImGuiChildFlags_Borders)) {
        const auto draw = [&](const PaletteEntry& item, bool showCategory) {
            ImGui::PushID(item.key);
            if (focusFirst) {
                ImGui::SetKeyboardFocusHere();
                focusFirst = false;
            }
            const auto label = showCategory && !item.category.empty() ? item.name + "  (" + item.category + ")" : item.name;
            if (ImGui::Selectable((label + "###PaletteItem").c_str()) && !suppressEnter) {
                result = item.key;
            }
            if (ImGui::IsItemHovered() && !item.aliases.empty()) {
                ImGui::SetTooltip("%s", item.aliases.c_str());
            }
            ImGui::PopID();
        };
        if (!search.empty()) {
            // 検索中は全カテゴリ横断の順位を維持。カテゴリ名も併記して由来を見失わない。
            for (const auto index : ranked) {
                draw(entries[index], true);
            }
        } else {
            std::map<std::string, std::vector<size_t>> categories;
            for (const auto index : ranked) {
                categories[entries[index].category].push_back(index);
            }
            for (const auto& [category, items] : categories) {
                ImGui::PushID(category.c_str());
                const auto label = category.empty() ? translated("node.palette.other", "Other") : category;
                if (ImGui::CollapsingHeader((label + "###NodeCategory").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (const auto index : items) {
                        draw(entries[index], false);
                    }
                }
                ImGui::PopID();
            }
        }
        if (ranked.empty()) {
            ImGui::TextDisabled("%s", translated("node.palette.empty", "No matching nodes").c_str());
        }
    }
    ImGui::EndChild();
    ImGui::PopID();
    if (result >= 0) {
        ImGui::CloseCurrentPopup();
    }
    return result;
}


void NodeEditor::ClearGroups() {
    impl_->groups.clear();
    impl_->align.clear();
}

void NodeEditor::Align(const std::vector<int>& nodes, Alignment alignment) {
    impl_->axis = alignment == Alignment::Left ? 0 : 1;
    impl_->align = nodes;
}

void NodeEditor::AddComment(const std::vector<int>& nodes, std::string_view title) {
    auto members = nodes;
    std::ranges::sort(members);
    members.erase(std::unique(members.begin(), members.end()), members.end());
    // 空・同一選択の重複・極端に大きい集合は保存しない。一時コメントの上限を固定する。
    if (members.empty() || members.size() > 4096 || impl_->groups.size() >= 128 ||
        std::ranges::any_of(impl_->groups, [&](const auto& group) { return group.members == members; })) {
        return;
    }
    auto& group = impl_->groups.emplace_back();
    group.id = impl_->nextGroupId++;
    group.members = std::move(members);
    if (title.find_first_not_of(" \t\r\n") == std::string_view::npos) {
        title = "Comment";
    }
    auto length = (std::min)(title.size(), group.title.size() - 1);
    while (length < title.size() && length > 0 && (static_cast<unsigned char>(title[length]) & 0xc0) == 0x80) {
        --length;
    }
    std::copy_n(title.begin(), length, group.title.begin());
    group.title[length] = 0;
}

void NodeEditor::PruneComments(const std::vector<int>& validNodes) {
    // 永続Graphの責務には触れない。Documentが確定したID集合で欠落したmemberのみ落とす。
    const std::set<int> valid(validNodes.begin(), validNodes.end());
    for (auto& group : impl_->groups) {
        std::erase_if(group.members, [&](int id) { return !valid.contains(id); });
    }
    std::set<std::vector<int>> seen;
    std::erase_if(impl_->groups, [&](const auto& group) {
        return group.members.empty() || !seen.insert(group.members).second;
    });
}

size_t NodeEditor::CommentCount() const noexcept {
    return impl_->groups.size();
}

bool NodeEditor::MiniMapVisible() const noexcept {
    return impl_->miniMap;
}

void NodeEditor::GroupMenu(const std::vector<int>& nodes, const LocalizationService* text) {
    const auto label = [&](std::string_view key, const char* fallback, const char* id) {
        return text ? text->Label(key, id) : std::string(fallback) + "###" + id;
    };
    ImGui::PushID(impl_->context);
    if (ImGui::MenuItem(label("node.group.alignLeft", "Align left", "AlignLeft").c_str(), nullptr, false, nodes.size() > 1)) {
        Align(nodes, Alignment::Left);
    }
    if (ImGui::MenuItem(label("node.group.alignTop", "Align top", "AlignTop").c_str(), nullptr, false, nodes.size() > 1)) {
        Align(nodes, Alignment::Top);
    }
    const auto members = [&] {
        auto sorted = nodes;
        std::ranges::sort(sorted);
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        return sorted;
    }();
    const bool canComment = !members.empty() && members.size() <= 4096 && impl_->groups.size() < 128 &&
        !std::ranges::any_of(impl_->groups, [&](const auto& group) { return group.members == members; });
    if (ImGui::MenuItem(label("node.group.create", "Comment selection (session only)", "AddComment").c_str(),
        nullptr, false, canComment)) {
        AddComment(members, text ? text->Text("node.group.default") : "Comment");
    }
    if (!impl_->groups.empty() && ImGui::BeginMenu(label("node.group.comments", "Comments (session only)", "Comments").c_str())) {
        for (size_t i = 0; i < impl_->groups.size(); ++i) {
            auto& group = impl_->groups[i];
            ImGui::PushID(static_cast<int>(group.id));
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*12.f);
            ImGui::InputText("###CommentTitle", group.title.data(), group.title.size());
            if (ImGui::IsItemDeactivatedAfterEdit() && std::string_view(group.title.data()).find_first_not_of(" \t\r\n") ==
                std::string_view::npos) {
                const auto fallback = text ? text->Text("node.group.default") : "Comment";
                const auto count = (std::min)(fallback.size(), group.title.size()-1);
                std::copy_n(fallback.begin(), count, group.title.begin());
                group.title[count] = 0;
            }
            ImGui::TextDisabled("%zu", group.members.size());
            ImGui::SameLine();
            if (ImGui::SmallButton(label("node.group.select", "Select members", "SelectMembers").c_str())) {
                ClearSelection();
                // 描画済みnodeのみ選択できる。削除/graph再読込の途中でもImNodesへの無効IDを防ぐ。
                for (const int id : group.members) {
                    const auto& pool = impl_->context->EditorCtx->Nodes;
                    const int index = pool.IdMap.GetInt(static_cast<ImGuiID>(id), -1);
                    if (index >= 0 && index < pool.InUse.Size && pool.InUse[index]) {
                        SelectNode(id);
                    }
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            const bool remove = ImGui::SmallButton(label("node.group.remove", "Remove", "RemoveComment").c_str());
            ImGui::PopID();
            if (remove) {
                impl_->groups.erase(impl_->groups.begin() + i);
                break;
            }
        }
        ImGui::EndMenu();
    }
    ImGui::PopID();
}


void NodeEditor::BeginNode(int id, bool error) {
    ImNodes::BeginNode(id);
    if (error) {
        impl_->errors.push_back(id);
    }
}
void NodeEditor::EndNode() {
    ImNodes::EndNode();
}
void NodeEditor::BeginTitle() {
    ImNodes::BeginNodeTitleBar();
}
void NodeEditor::EndTitle() {
    ImNodes::EndNodeTitleBar();
}
void NodeEditor::BeginInput(int id, uint32_t color, bool connected) {
    if (color) {
        ImNodes::PushColorStyle(ImNodesCol_Pin, color);
    }
    ImNodes::BeginInputAttribute(id, connected ? ImNodesPinShape_CircleFilled : ImNodesPinShape_Circle);
    if (color) {
        ImNodes::PopColorStyle();
    }
}
void NodeEditor::EndInput() {
    ImNodes::EndInputAttribute();
}
void NodeEditor::BeginOutput(int id, uint32_t color, bool connected) {
    if (color) {
        ImNodes::PushColorStyle(ImNodesCol_Pin, color);
    }
    ImNodes::BeginOutputAttribute(id, connected ? ImNodesPinShape_CircleFilled : ImNodesPinShape_Circle);
    if (color) {
        ImNodes::PopColorStyle();
    }
}
void NodeEditor::EndOutput() {
    ImNodes::EndOutputAttribute();
}
void NodeEditor::BeginStatic(int id) {
    ImNodes::BeginStaticAttribute(id);
}
void NodeEditor::EndStatic() {
    ImNodes::EndStaticAttribute();
}
void NodeEditor::PushTitleColor(uint32_t color) {
    ImNodes::PushColorStyle(ImNodesCol_TitleBar, color);
    ImNodes::PushColorStyle(ImNodesCol_TitleBarHovered, color);
    ImNodes::PushColorStyle(ImNodesCol_TitleBarSelected, color);
}
void NodeEditor::PopTitleColor() {
    for (int index = 0; index != 3; ++index) {
        ImNodes::PopColorStyle();
    }
}
void NodeEditor::SetDraggable(int id, bool enabled) {
    ImNodes::SetNodeDraggable(id, enabled);
}
void NodeEditor::Link(int id, int output, int input, uint32_t color, bool directed) {
    if(color != 0) {
        ImNodes::PushColorStyle(ImNodesCol_Link, color);
    }
    ImNodes::Link(id, output, input);
    if(directed) {
        impl_->arrows.push_back(id);
    }
    if(color != 0) {
        ImNodes::PopColorStyle();
    }
}
bool NodeEditor::LinkCreated(int& output, int& input) const {
    return ImNodes::IsLinkCreated(&output, &input);
}
bool NodeEditor::LinkDestroyed(int& id) const {
    return ImNodes::IsLinkDestroyed(&id);
}
bool NodeEditor::ContextClick(std::array<float, 2> origin, float zoom, ContextHit& hit) const {
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) ||
        !impl_->context->CanvasRectScreenSpace.Contains(ImGui::GetMousePos()) || !ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
        ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right) || ImGui::IsAnyItemActive()) {
        return false;
    }
    const auto mouse = ImGui::GetMousePos();
    const auto pan = Panning();
    hit = {ContextTarget::Canvas, 0, {(mouse.x - origin[0] - pan[0]) / zoom,
        (mouse.y - origin[1] - pan[1]) / zoom}};
    if (ImNodes::IsPinHovered(&hit.id)) {
        hit.target = ContextTarget::Pin;
    } else if (HoveredNode(hit.id)) {
        hit.target = ContextTarget::Node;
    } else if (HoveredLink(hit.id)) {
        hit.target = ContextTarget::Link;
    }
    return true;
}

float NodeEditor::ZoomFromWheel(float zoom, std::array<float, 2> origin) {
    const float wheel = std::clamp(ImGui::GetIO().MouseWheel, -20.f, 20.f);
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) ||
        !impl_->context->CanvasRectScreenSpace.Contains(ImGui::GetMousePos()) || wheel == 0.f || ImGui::IsAnyItemActive() ||
        ImGui::IsMouseDown(0) || ImGui::IsMouseDown(1) || ImGui::IsMouseDown(2)) {
        return zoom;
    }
    const auto mouse = ImGui::GetMousePos();
    return ZoomAt(zoom, zoom * std::pow(1.15f, wheel), {mouse.x - origin[0], mouse.y - origin[1]});
}

bool NodeEditor::HoveredNode(int& id) const {
    return ImNodes::IsNodeHovered(&id);
}
bool NodeEditor::HoveredLink(int& id) const {
    return ImNodes::IsLinkHovered(&id);
}
bool NodeEditor::NodeSelected(int id) const {
    return ImNodes::IsNodeSelected(id);
}
bool NodeEditor::LinkSelected(int id) const {
    return ImNodes::IsLinkSelected(id);
}
void NodeEditor::SelectNode(int id) {
    if(!ImNodes::IsNodeSelected(id)) {
        ImNodes::SelectNode(id);
    }
}
void NodeEditor::SelectLink(int id) {
    if(!ImNodes::IsLinkSelected(id)) {
        ImNodes::SelectLink(id);
    }
}
void NodeEditor::ClearSelection() {
    ImNodes::ClearNodeSelection();
    ImNodes::ClearLinkSelection();
}
std::vector<int> NodeEditor::SelectedNodes() const {
    std::vector<int> result(static_cast<size_t>(ImNodes::NumSelectedNodes()));
    if(!result.empty()) {
        ImNodes::GetSelectedNodes(result.data());
    }
    return result;
}
std::vector<int> NodeEditor::SelectedLinks() const {
    std::vector<int> result(static_cast<size_t>(ImNodes::NumSelectedLinks()));
    if(!result.empty()) {
        ImNodes::GetSelectedLinks(result.data());
    }
    return result;
}
void NodeEditor::SetNodePosition(int id, std::array<float, 2> position) {
    ImNodes::SetNodeGridSpacePos(id, {position[0],position[1]});
}
std::array<float, 2> NodeEditor::NodePosition(int id) const {
    const auto value = ImNodes::GetNodeGridSpacePos(id);
    return {value.x,value.y};
}
std::array<float, 2> NodeEditor::NodeScreenPosition(int id) const {
    const auto value = ImNodes::GetNodeScreenSpacePos(id);
    return {value.x,value.y};
}
std::array<float, 2> NodeEditor::NodeDimensions(int id) const {
    const auto value = ImNodes::GetNodeDimensions(id);
    return {value.x,value.y};
}
std::array<float, 2> NodeEditor::Panning() const {
    const auto value = ImNodes::EditorContextGetPanning();
    return {value.x,value.y};
}
void NodeEditor::SetPanning(std::array<float, 2> value) {
    ImNodes::EditorContextResetPanning({value[0],value[1]});
}
float NodeEditor::ZoomAt(float current, float requested, std::array<float, 2> anchor) {
    if(!std::isfinite(requested) || !std::isfinite(current) || current <= 0) {
        return current;
    }
    const float zoom = std::clamp(requested,.25f,2.0f);
    const auto pan = Panning();
    const float ratio = zoom/current;
    SetPanning({anchor[0]-(anchor[0]-pan[0])*ratio,anchor[1]-(anchor[1]-pan[1])*ratio});
    return zoom;
}
void NodeEditor::MiniMap(float fraction) {
    if (!impl_->miniMap || !impl_->canvas) {
        return;
    }
    const auto rect = impl_->context->CanvasRectScreenSpace;
    // Minimapが小さいcanvasの操作領域を覆わない。表示倍率は実画面のfont基準、zoomに依存させない。
    if (rect.GetWidth() < impl_->baseFont * 15.f || rect.GetHeight() < impl_->baseFont * 10.f ||
        !std::isfinite(fraction) || fraction <= 0.f) {
        return;
    }
    ImNodes::MiniMap(std::clamp(fraction, .05f, .3f), ImNodesMiniMapLocation_BottomRight);
}
float NodeEditor::FrameAll(const std::vector<Layout>& nodes, std::array<float, 2> size, float zoom) {
    if(nodes.empty() || size[0] <= 0 || size[1] <= 0 || zoom <= 0) {
        return zoom;
    }
    std::array<float, 2> minimum{(std::numeric_limits<float>::max)(), (std::numeric_limits<float>::max)()};
    std::array<float, 2> maximum{-(std::numeric_limits<float>::max)(), -(std::numeric_limits<float>::max)()};
    for(const auto& node : nodes) {
        const auto dimensions = NodeDimensions(node.id);
        for(size_t axis = 0; axis < 2; ++axis) {
            minimum[axis] = (std::min)(minimum[axis], node.position[axis]);
            maximum[axis] = (std::max)(maximum[axis], node.position[axis] + dimensions[axis]/zoom);
        }
    }
    const float fit = (std::min)((size[0]-64)/(std::max)(maximum[0]-minimum[0],1.0f),
        (size[1]-64)/(std::max)(maximum[1]-minimum[1],1.0f));
    const float result = std::clamp(fit,.25f,2.0f);
    SetPanning({size[0]*.5f-(minimum[0]+maximum[0])*.5f*result,
        size[1]*.5f-(minimum[1]+maximum[1])*.5f*result});
    return result;
}
ImNodesContext* NodeEditor::NativeContext() const noexcept {
    return impl_->context;
}
NodeEditorSession::NodeEditorSession(NodeEditor& editor) : editor_(editor) {
    editor_.BeginSession();
}
NodeEditorSession::~NodeEditorSession() {
    editor_.EndSession();
}
NodeEditorCanvas::NodeEditorCanvas(NodeEditor& editor, float zoom, bool detachLinksWithPinDrag) : editor_(editor) {
    editor_.BeginCanvas(zoom, detachLinksWithPinDrag);
}
NodeEditorCanvas::~NodeEditorCanvas() {
    Close();
}
void NodeEditorCanvas::Close() {
    if(open_) {
        editor_.EndCanvas();
        open_ = false;
    }
}
}
