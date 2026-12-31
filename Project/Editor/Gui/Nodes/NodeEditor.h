#pragma once
#include "NodePresentation.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

struct ImNodesContext;
namespace NexusEngine { class LocalizationService; }
namespace NexusEngine::UI {
/** ImNodesの所有・操作を共通化する。ノードの意味、接続検証、保存とUndoは各Documentが持つ。 */
class NodeEditor final {
public:
    struct Layout {
        int id;
        std::array<float, 2> position;
    };
    NodeEditor();
    ~NodeEditor();
    NodeEditor(const NodeEditor&) = delete;
    NodeEditor& operator=(const NodeEditor&) = delete;
    void BeginSession();
    void EndSession();
    void BeginCanvas(float zoom = 1, bool detachLinksWithPinDrag = true);
    void EndCanvas();
    NodeTheme& Theme();
    void DrawNode(const NodeDef& node);
    void DrawWire(const WireDef& wire);
    // キャンバス終了後に呼ぶ。接続の成立判定やデータの変更は行わない。
    bool DroppedPin(int& pin) const;
    void ConnectionFeedback(const std::function<bool(int, int)>& accepts) const;
    int Palette(const std::vector<PaletteEntry>& entries, const LocalizationService* text = nullptr);
    struct NavigationActions {
        bool frameAll = false, frameSelection = false;
        float requestedZoom = 1.f;
    };
    /** session内・canvas前。操作要求だけ返しDocumentのFrameAll/ZoomAtに適用を委ねる。 */
    NavigationActions Navigation(float zoom, bool hasSelection, const LocalizationService& text);
    enum class Alignment { Left, Top };
    void Align(const std::vector<int>& nodes, Alignment alignment);
    void AddComment(const std::vector<int>& nodes, std::string_view title);
    void GroupMenu(const std::vector<int>& nodes, const LocalizationService* text = nullptr);
    void PruneComments(const std::vector<int>& validNodes);
    size_t CommentCount() const noexcept;
    bool MiniMapVisible() const noexcept;
    void ClearGroups();
    // 色とピン形状は呼び出し元のデータ型に従い、描画は両エディターで共有する。
    void BeginNode(int id, bool error = false);
    void EndNode();
    void BeginTitle();
    void EndTitle();
    void BeginInput(int id, uint32_t color = 0, bool connected = true);
    void EndInput();
    void BeginOutput(int id, uint32_t color = 0, bool connected = true);
    void EndOutput();
    void BeginStatic(int id);
    void EndStatic();
    void PushTitleColor(uint32_t color);
    void PopTitleColor();
    void SetDraggable(int id, bool enabled);
    /** \brief ピンを接続し、指定時はリンク固有の色を使う。 */
    void Link(int id, int output, int input, uint32_t color = 0, bool directed = false);
    bool LinkCreated(int& output, int& input) const;
    bool LinkDestroyed(int& id) const;
    enum class ContextTarget { Canvas, Node, Pin, Link };
    struct ContextHit {
        ContextTarget target;
        int id;
        std::array<float, 2> position;
    };
    /** キャンバスの右クリックと座標変換を共通化し、クリック対象の優先順位を揃える。 */
    bool ContextClick(std::array<float, 2> origin, float zoom, ContextHit& hit) const;
    float ZoomFromWheel(float zoom, std::array<float, 2> origin);
    bool HoveredNode(int& id) const;
    bool HoveredLink(int& id) const;
    bool NodeSelected(int id) const;
    bool LinkSelected(int id) const;
    void SelectNode(int id);
    void SelectLink(int id);
    void ClearSelection();
    std::vector<int> SelectedNodes() const;
    std::vector<int> SelectedLinks() const;
    void SetNodePosition(int id, std::array<float, 2> position);
    std::array<float, 2> NodePosition(int id) const;
    std::array<float, 2> NodeScreenPosition(int id) const;
    std::array<float, 2> NodeDimensions(int id) const;
    std::array<float, 2> Panning() const;
    void SetPanning(std::array<float, 2> value);
    /** アンカー位置の論理座標を維持するズーム。両パネルから同じ制約で使用する。 */
    float ZoomAt(float current, float requested, std::array<float, 2> anchor);
    float FrameAll(const std::vector<Layout>& nodes, std::array<float, 2> size, float zoom);
    void MiniMap(float fraction = .15f);
    /** テスト・診断専用。製品のノード機能からImNodesへ直接依存しない。 */
    ImNodesContext* NativeContext() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
/** 例外や途中returnでも以前のImNodes contextへ必ず戻す。 */
class NodeEditorSession final {
public:
    explicit NodeEditorSession(NodeEditor& editor);
    ~NodeEditorSession();
    NodeEditorSession(const NodeEditorSession&) = delete;
    NodeEditorSession& operator=(const NodeEditorSession&) = delete;
private:
    NodeEditor& editor_;
};
/** canvas内だけstyle/fontを倍率変更し、他パネルへの漏出を防ぐ。 */
class NodeEditorCanvas final {
public:
    NodeEditorCanvas(NodeEditor& editor, float zoom = 1, bool detachLinksWithPinDrag = true);
    ~NodeEditorCanvas();
    void Close();
    NodeEditorCanvas(const NodeEditorCanvas&) = delete;
    NodeEditorCanvas& operator=(const NodeEditorCanvas&) = delete;
private:
    NodeEditor& editor_;
    bool open_ = true;
};
}
