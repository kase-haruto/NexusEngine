#include "NodeEditor.h"
#include "ThirdParty/imnodes/imnodes_internal.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace NexusEngine::UI {
struct NodeEditor::Impl {
    ImNodesContext* context = nullptr;
    ImNodesContext* previous = nullptr;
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
    impl_->gui = ImGui::GetStyle();
    impl_->nodes = ImNodes::GetStyle();
    ImGui::GetStyle().ScaleAllSizes(zoom);
    ImGui::PushFont(nullptr, impl_->gui.FontSizeBase * (std::max)(.65f, zoom));
    auto& style = ImNodes::GetStyle();
    // 小目盛と主目盛の強さを分け、テーマ変更後も背景とノードの境界を保つ。
    style.Flags |= ImNodesStyleFlags_GridLinesPrimary;
    style.GridSpacing = 18.f * zoom;
    style.NodeCornerRounding = 5.f;
    style.PinCircleRadius = 4.f;
    style.Colors[ImNodesCol_GridBackground] = ImGui::GetColorU32(ImGuiCol_WindowBg);
    style.Colors[ImNodesCol_NodeBackground] = ImGui::GetColorU32(ImGuiCol_FrameBg);
    style.Colors[ImNodesCol_NodeBackgroundHovered] = style.Colors[ImNodesCol_NodeBackground];
    style.Colors[ImNodesCol_NodeBackgroundSelected] = style.Colors[ImNodesCol_NodeBackground];
    for(auto index : {ImNodesCol_GridLine, ImNodesCol_GridLinePrimary}) {
        auto color = ImGui::ColorConvertU32ToFloat4(style.Colors[index]);
        color.w *= .55f;
        style.Colors[index] = ImGui::ColorConvertFloat4ToU32(color);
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
    ImNodes::EndNodeEditor();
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
                draw->AddRect(rect.Min, rect.Max, ImGui::GetColorU32(ImGuiCol_NavCursor),
                    ImNodes::GetStyle().NodeCornerRounding, 2.f);
            }
        }
        for (const auto id : impl_->errors) {
            const auto index = editor.Nodes.IdMap.GetInt(static_cast<ImGuiID>(id), -1);
            if (index >= 0) {
                const auto& rect = editor.Nodes.Pool[index].Rect;
                constexpr ImVec2 inset{3.f, 3.f};
                draw->AddRect(rect.Min + inset, rect.Max - inset, IM_COL32(232, 100, 95, 255),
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
        ImGui::IsAnyItemActive()) {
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
    ImNodes::MiniMap(fraction, ImNodesMiniMapLocation_BottomRight);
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
