#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/AssetItemWidget.h"
#include "Editor/Gui/Widgets/FlatTreeLines.h"
#include "Editor/Gui/Widgets/InspectorSummary.h"
#include <vector>
#include "Editor/ImGui/ImGuiStyle.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

// GPU/Windowを使わず入力イベントを送り、外部状態とImGui登録の契約を検証する。
namespace {
float ComponentLuminance(float channel) {
    if (channel <= .04045f) {
        return channel / 12.92f;
    }
    return std::pow((channel + .055f) / 1.055f, 2.4f);
}
float Luminance(const NexusEngine::UI::Color& color) {
    return .2126f * ComponentLuminance(color.red) +
           .7152f * ComponentLuminance(color.green) +
           .0722f * ComponentLuminance(color.blue);
}
float Contrast(const NexusEngine::UI::Color& a, const NexusEngine::UI::Color& b) {
    const auto left = Luminance(a);
    const auto right = Luminance(b);
    return (std::max(left, right) + .05f) / (std::min(left, right) + .05f);
}

void VerifyInspectorSummary() {
    using namespace NexusEngine::UI;
    for (const bool light : {false, true}) {
        ApplyEditorStyle({light, 18.f, 1.5f});
        for (const float width : {280.f, 500.f}) {
            for (int frame = 0; frame < 2; ++frame) {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos({0, 0});
                ImGui::SetNextWindowSize({width, 300});
                ImGui::Begin("InspectorSummaryTest", nullptr, ImGuiWindowFlags_NoSavedSettings);
                const auto available = ImGui::GetContentRegionAvail().x;
                const auto nextId = ImGui::GetID("##followup");
                const auto idDepth = ImGui::GetCurrentWindow()->IDStack.Size;
                const auto styleDepth = GImGui->StyleVarStack.Size;
                InspectorSummary("scene.entity", "長い名前のEntity_LongEntityName_With_Many_Characters",
                    "Transform / Camera / MeshRenderer / 7 selected / 長い補足情報");
                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                assert(ImGui::GetItemID() == 0 && max.x - min.x <= available + .01f);
                assert(max.y - min.y >= ImGui::GetFontSize() * 2.f);
                assert(ImGui::GetID("##followup") == nextId);
                assert(ImGui::GetCurrentWindow()->IDStack.Size == idDepth && GImGui->StyleVarStack.Size == styleDepth);
                ImGui::Button("##followup");
                assert(ImGui::GetItemRectMin().y >= max.y && ImGui::GetItemID() == nextId);
                ImGui::End();
                ImGui::Render();
            }
        }
    }
    ApplyEditorStyle();
    std::cout << "Inspector summary narrow/wide Dark/Light layout and stable IDs passed\n";
}

void VerifyFlatTreeConnectors() {
    using namespace NexusEngine::UI;
    std::vector<FlatTreeLineRow> rows{{0}, {1}, {2}, {2}, {1}, {2}, {0}};
    PrepareFlatTreeLines(rows);
    assert(rows[0].parent == FlatTreeLineRow::NoParent && rows[0].hasVisibleChildren);
    assert(rows[1].parent == 0 && rows[1].hasNextSibling && rows[1].hasVisibleChildren);
    assert(rows[2].parent == 1 && rows[2].hasNextSibling);
    assert(rows[3].parent == 1 && !rows[3].hasNextSibling);
    assert(rows[4].parent == 0 && !rows[4].hasNextSibling && rows[4].hasVisibleChildren);
    assert(rows[5].parent == 4 && !rows[5].hasNextSibling);
    assert(rows[6].parent == FlatTreeLineRow::NoParent && !rows[6].hasVisibleChildren);
    // Search results or collapsed roots contain no display children.
    std::vector<FlatTreeLineRow> flat{{0}, {0}, {0}};
    PrepareFlatTreeLines(flat);
    for (const auto& row : flat) {
        assert(row.parent == FlatTreeLineRow::NoParent && !row.hasVisibleChildren);
    }

    for (const bool light : {false, true}) {
        ApplyEditorStyle({light, 18.f, 1.5f});
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({700, 500});
        ImGui::Begin("FlatTreeTest", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::End();
        ImGui::Render();

        ImGui::NewFrame();
        ImGui::SetNextWindowSize({700, 500});
        ImGui::Begin("FlatTreeTest", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {ImGui::GetStyle().CellPadding.x, 0.f});
        assert(ImGui::BeginTable("TreeTest", 2, ImGuiTableFlags_SizingStretchSame));
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Type");
        for (size_t index : {size_t(2), size_t(3), size_t(5), size_t(6)}) {
            // Clip-like case: parent rows 0,1,4 are deliberately not submitted.
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            const float left = ImGui::GetCursorScreenPos().x;
            const float indent = static_cast<float>(rows[index].depth) * ImGui::GetStyle().IndentSpacing;
            if (indent > 0.f) {
                ImGui::Indent(indent);
            }
            ImGui::PushID(static_cast<int>(index));
            const auto id = ImGui::GetID("entity");
            ImGui::TreeNodeEx("entity", ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_Leaf |
                              ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_FramePadding |
                              ImGuiTreeNodeFlags_DrawLinesNone, " ");
            const auto min = ImGui::GetItemRectMin();
            const auto max = ImGui::GetItemRectMax();
            auto* draw = ImGui::GetWindowDrawList();
            const auto savedFlags = draw->Flags;
            draw->Flags &= ~ImDrawListFlags_AntiAliasedLines; // 4 vertices per nondegenerate segment
            const int firstVertex = draw->VtxBuffer.Size;
            DrawFlatTreeNodeLines(rows, index, left);
            const int expectedSegments = index == 2 || index == 3 ? 3 : (index == 5 ? 2 : 0);
            assert(draw->VtxBuffer.Size - firstVertex == expectedSegments * 4);
            const auto lineColor = ImGui::GetColorU32(ImGuiCol_TreeLines);
            for (int i = firstVertex; i < draw->VtxBuffer.Size; ++i) {
                assert(draw->VtxBuffer[i].col == lineColor);
            }
            if (index == 3) {
                // Direct parent's last child ends at mid-row; ancestor remains because
                // index 1 has index 4 as a later sibling. Segment order: own L, ancestor.
                const auto& owner = draw->VtxBuffer[firstVertex];
                const auto& ancestor = draw->VtxBuffer[firstVertex + 8];
                assert(ancestor.pos.x < owner.pos.x);
                const float centerY = (min.y + max.y) * .5f;
                for (int i = firstVertex; i < firstVertex + 4; ++i) {
                    assert(draw->VtxBuffer[i].pos.y <= centerY + ImGui::GetStyle().TreeLinesSize);
                }
            }
            draw->Flags = savedFlags;
            assert(ImGui::GetItemID() == id);
            assert(ImGui::GetItemRectMin().x == min.x && ImGui::GetItemRectMax().y == max.y);
            ImGui::PopID();
            if (indent > 0.f) {
                ImGui::Unindent(indent);
            }
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted("Primitive");
        }
        ImGui::EndTable();
        ImGui::PopStyleVar();
        ImGui::End();
        ImGui::Render();
    }
    ApplyEditorStyle();
    std::cout << "FlatTree connector topology, clipped ancestors, draw data and IDs passed\n";
}

void VerifyFullWidthHierarchyHighlights() {
    using namespace NexusEngine::UI;
    for (const bool light : {false, true}) {
        ApplyEditorStyle({light, 18.f, 1.5f});
        const auto selectedColor = ImGui::GetColorU32(ImGuiCol_HeaderActive);
        const auto hoverColor = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        const auto focusColor = ImGui::GetColorU32(ImGuiCol_NavCursor);
        assert(selectedColor != hoverColor && focusColor == ImGui::GetColorU32(ImGuiCol_CheckMark));
        // ImGui may hide a newly opened Window during its sizing frame.
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({700, 500});
        ImGui::Begin("HierarchyHighlights", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::End();
        ImGui::Render();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({700, 500});
        ImGui::Begin("HierarchyHighlights", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {ImGui::GetStyle().CellPadding.x, 0.f});
        assert(ImGui::BeginTable("EntitiesTest", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchSame));
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Type");
        struct RowBounds { float left, right, top, bottom; ImU32 color; };
        RowBounds bounds[4]{};
        for (int index = 0; index < 5; ++index) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID(index);
            const float left = ImGui::GetCursorScreenPos().x;
            const float indentation = static_cast<float>(index) * ImGui::GetStyle().IndentSpacing;
            ImGui::Indent(indentation);
            const bool selected = index < 2;
            auto flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_Leaf;
            if (selected) {
                flags |= ImGuiTreeNodeFlags_Selected;
            }
            const auto nativeId = ImGui::GetID("entity");
            const int stackDepth = GImGui->ColorStack.Size;
            {
                const TableTreeRowStyleScope styleScope;
                ImGui::TreeNodeEx("entity", flags, " ");
            }
            assert(GImGui->ColorStack.Size == stackDepth);
            assert(ImGui::GetItemID() == nativeId);
            const auto minimum = ImGui::GetItemRectMin();
            const auto maximum = ImGui::GetItemRectMax();
            if (selected) {
                DrawTableTreeRowSelectionIndicator(left);
            }
            HighlightTableTreeRow(selected, index == 2, index == 3);
            const auto expected = selected ? selectedColor : (index < 4 ? hoverColor : IM_COL32_DISABLE);
            assert(ImGui::GetCurrentTable()->RowBgColor[1] == expected);
            assert(ImGui::GetItemID() == nativeId);
            // 装飾が深いindent左側に及んでもTreeNodeのinteraction rectは維持。
            assert(ImGui::GetItemRectMin().x == minimum.x && minimum.x >= left + indentation - 1.f);
            assert(ImGui::GetItemRectMax().x == maximum.x);
            ImGui::Unindent(indentation);
            ImGui::TableSetColumnIndex(1);
            if (index < 4) {
                bounds[index] = {left, ImGui::GetCursorScreenPos().x, minimum.y, maximum.y, expected};
            }
            ImGui::TextUnformatted("Primitive");
            ImGui::PopID();
        }
        ImGui::EndTable();
        ImGui::PopStyleVar();
        ImGui::End();
        ImGui::Render();
        // 実際のdraw dataにも列原点と種類列より右まで届く同色の頂点がある。
        for (const auto& bound : bounds) {
            bool leftCovered = false;
            bool rightCovered = false;
            const auto* data = ImGui::GetDrawData();
            for (const auto* list : data->CmdLists) {
                for (const auto& vertex : list->VtxBuffer) {
                    if (vertex.col == bound.color && vertex.pos.y >= bound.top - 1.f && vertex.pos.y <= bound.bottom + 1.f) {
                        leftCovered |= vertex.pos.x <= bound.left;
                        rightCovered |= vertex.pos.x > bound.right;
                    }
                }
            }
            if (!leftCovered || !rightCovered) {
                std::cerr << "Hierarchy row coverage failed: left=" << leftCovered << " right=" << rightCovered
                          << " color=" << bound.color << " x=" << bound.left << "," << bound.right
                          << " y=" << bound.top << "," << bound.bottom << " lists=" << ImGui::GetDrawData()->CmdListsCount << "\n";
                std::exit(EXIT_FAILURE);
            }
        }
    }
    ApplyEditorStyle();
}

void VerifyEditorDesignTokensAndWidgets() {
    using namespace NexusEngine::UI;
    // 共通のLauncher向けStyleは既存Orangeのままであることを確認。
    ApplyStyle();
    assert(ImGui::GetStyle().Colors[ImGuiCol_CheckMark].x > ImGui::GetStyle().Colors[ImGuiCol_CheckMark].z);
    for (const bool light : {false, true}) {
        ApplyEditorStyle({light, 18.f, 1.f});
        const auto base = CurrentEditorTheme();
        for (const auto color : {base.background, base.panel, base.panelRaised, base.surface, base.selection}) {
            assert(Contrast(base.text, color) >= 4.5f);
        }
        assert(Contrast(base.textDisabled, base.background) >= 4.5f);
        assert(Contrast(base.accent, base.surface) >= 3.f);
        assert(base.accent.blue > base.accent.red && Contrast(base.accent, base.selection) >= 3.f);
        const auto sameColor = [](ImGuiCol slot, const Color& expected) {
            const auto& actual = ImGui::GetStyle().Colors[slot];
            return actual.x == expected.red && actual.y == expected.green &&
                   actual.z == expected.blue && actual.w == expected.alpha;
        };
        assert(sameColor(ImGuiCol_CheckboxSelectedBg, base.selection));
        assert(sameColor(ImGuiCol_InputTextCursor, base.text));
        assert(sameColor(ImGuiCol_TextLink, base.accent));
        auto hierarchyColor = base.textDisabled;
        hierarchyColor.alpha = .72f;
        assert(sameColor(ImGuiCol_TreeLines, hierarchyColor));
        assert(sameColor(ImGuiCol_UnsavedMarker, base.text));
        auto dragTarget = base.accent;
        dragTarget.alpha = .14f;
        assert(sameColor(ImGuiCol_DragDropTargetBg, dragTarget));
        ApplyEditorStyle({light, 18.f, 1.5f});
        const auto scaled = CurrentEditorTheme();
        assert(scaled.framePadding.x == base.framePadding.x * 1.5f);
        assert(scaled.controlRounding == base.controlRounding * 1.5f);
        assert(scaled.dividerWidth == 1.5f);
        ApplyEditorStyle({light, 18.f, 1.5f});
        const auto repeated = CurrentEditorTheme();
        assert(repeated.framePadding.x == scaled.framePadding.x);
        assert(repeated.panelPadding.y == scaled.panelPadding.y);
        assert(repeated.surface.red == scaled.surface.red);
    }

    const auto frame = [&](bool light, bool selected, bool enabled) {
        ApplyEditorStyle({light, 18.f, 1.5f});
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({700, 500});
        ImGui::Begin("DesignWidgetTest", nullptr, ImGuiWindowFlags_NoSavedSettings);
        const auto oldColorDepth = GImGui->ColorStack.Size;
        const auto oldStyleDepth = GImGui->StyleVarStack.Size;
        const auto expected = ImGui::GetID("##Grid###stable-control");
        IconSectionHeading("project", "Project");
        const auto headingHeight = ImGui::GetItemRectSize().y;
        assert(headingHeight == ImGui::GetFrameHeight());
        assert(ImGui::GetItemID() == 0); // Decorative; no fake action.
        const bool clicked = IconButton("view_grid", "Grid###stable-control", enabled, selected);
        assert(!clicked);
        assert(ImGui::GetItemID() == expected);
        const auto nativeId = ImGui::GetID("Row###stable-row");
        {
            const SelectedItemStyleScope styleScope(selected);
            ImGui::Selectable("Row###stable-row", selected);
        }
        if (selected) {
            DrawSelectionIndicator();
        }
        assert(ImGui::GetItemID() == nativeId);
        assert(GImGui->ColorStack.Size == oldColorDepth && GImGui->StyleVarStack.Size == oldStyleDepth);
        ImGui::End();
        ImGui::Render();
        return expected;
    };
    const auto darkId = frame(false, true, true);
    const auto lightId = frame(true, false, false);
    assert(darkId == lightId);
    ApplyEditorStyle();
}
}

void RunLevelMenuTests();
void RunExecutionModeMenuTests();

void VerifyAssetItemWidget() {
    using namespace NexusEngine::UI;
    auto& g = *ImGui::GetCurrentContext();
    for (bool light : {false, true}) {
        ApplyEditorStyle({light, 18.f, 1.5f});
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({640, 450});
        ImGui::Begin("Asset Widget Test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        const auto narrow = MeasureAssetTiles(90.f, 130.f);
        const auto wide = MeasureAssetTiles(550.f, 130.f);
        assert(narrow.columns == 1 && narrow.previewSide < 90.f);
        assert(wide.columns > 1 && wide.itemHeight >= wide.previewSide);
        const auto before = ImGui::GetCursorScreenPos();
        ImGui::Button("First", {120.f, 0.f});
        ContinueToolbarRow(120.f);
        ImGui::Button("Second", {120.f, 0.f});
        assert(ImGui::GetItemRectMin().y == before.y);
        ContinueToolbarRow(600.f);
        ImGui::Button("Third", {120.f, 0.f});
        assert(ImGui::GetItemRectMin().y > before.y);

        for (bool card : {false, true}) {
            ImGui::PushID(card ? 1 : 0);
            const auto start = ImGui::GetCursorScreenPos();
            const float height = card ? narrow.itemHeight : ImGui::GetFrameHeight();
            ImGui::Selectable("###ContentItem", true, 0, {90.f, height});
            const auto id = ImGui::GetItemID();
            const auto rect = ImGui::GetItemRectMax();
            const auto colorCount = g.ColorStack.Size;
            const auto vars = g.StyleVarStack.Size;
            const auto clips = ImGui::GetWindowDrawList()->_ClipRectStack.Size;
            DrawAssetItemVisual(start, 90.f, height, card ? narrow.previewSide : 0.f, "asset_texture",
                "非常に長い日本語アセット名012345678901234567890123456789", "Texture", {},
                true, true, false, true, true);
            assert(ImGui::GetItemID() == id && ImGui::GetItemRectMax().x == rect.x &&
                ImGui::GetItemRectMax().y == rect.y);
            assert(g.ColorStack.Size == colorCount && g.StyleVarStack.Size == vars);
            assert(ImGui::GetWindowDrawList()->_ClipRectStack.Size == clips);
            ImGui::PopID();
        }
        ImGui::End();
        ImGui::Render();
    }
    ApplyEditorStyle();
}

int main(int argc,char** argv) {
    if(argc == 2 && std::string_view(argv[1]) == "--menus-only") {
        RunLevelMenuTests(); RunExecutionModeMenuTests(); return 0;
    }
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800, 600);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    std::string first, second = "independent";
    ImGuiID firstId = 0, secondId = 0;
    bool changed = false;
    bool focus = false;
    auto frame = [&](const char* hint = "Search...") {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(700, 500));
        ImGui::Begin("Test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        const auto padding = ImGui::GetStyle().FramePadding;
        const int colors = GImGui->ColorStack.Size;
        const int vars = GImGui->StyleVarStack.Size;
        if(focus) ImGui::SetKeyboardFocusHere();
        changed = NexusEngine::UI::SearchBar("first", first, hint, 300);
        firstId = ImGui::GetItemID();
        assert(ImGui::GetItemRectSize().x == 300);
        const auto scale = ImGui::GetStyle().FontScaleMain;
        const float expectedHeight = std::max(16.f * scale, ImGui::GetFontSize() + 2.f * scale);
        assert(std::abs(ImGui::GetItemRectSize().y - expectedHeight) < .01f);
        ImGui::SameLine();
        assert(!NexusEngine::UI::SearchBar("second", second, "Other", 180));
        secondId = ImGui::GetItemID();
        assert(firstId != secondId && second == "independent");
        assert(GImGui->ColorStack.Size == colors && GImGui->StyleVarStack.Size == vars);
        assert(ImGui::GetStyle().FramePadding.x == padding.x);
        ImGui::BeginGroup();
        ImGui::BeginChild("Child", ImVec2(500, 100));
        if(ImGui::BeginTable("Table", 2)) {
            ImGui::TableNextColumn();
            std::string other;
            assert(!NexusEngine::UI::SearchBar("cell", other));
            ImGui::TableNextColumn();
            ImGui::Button("Following");
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::EndGroup();
        ImGui::End();
        ImGui::Render();
    };
    frame();
    assert(!changed);
    focus = true;
    frame();
    focus = false;
    frame();
    assert(ImGui::GetInputTextState(firstId));
    io.AddInputCharactersUTF8("abc");
    frame();
    assert(changed && first == "abc");
    frame("New hint");
    assert(!changed && first == "abc");
    first = "external";
    frame();
    assert(!changed && first == "external");
    assert(std::string(ImGui::GetInputTextState(firstId)->GetText()) == first);
    first.clear();
    frame();
    assert(!changed && first.empty());
    const std::string large(8192, 'x');
    io.AddInputCharactersUTF8(large.c_str());
    frame();
    assert(changed && first == large);
    ImGui::GetInputTextState(firstId)->SelectAll();
    io.AddKeyEvent(ImGuiKey_Backspace, true);
    frame();
    assert(changed && first.empty());
    io.AddKeyEvent(ImGuiKey_Backspace, false);
    frame();
    assert(!changed);
    io.AddInputCharactersUTF8("\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
    frame();
    assert(changed && first.size() == 9);
    // テーマ切替中でも検索文字・IDとアクティブ入力を維持する。
    NexusEngine::UI::ApplyEditorStyle({false, 18.f, 1.5f});
    const auto inputId = firstId;
    frame();
    assert(firstId == inputId && first.size() == 9);
    NexusEngine::UI::ApplyEditorStyle({true, 18.f, 1.5f});
    frame();
    assert(firstId == inputId && first.size() == 9);
    io.AddInputCharactersUTF8("z");
    frame();
    assert(changed && first.size() == 10);
    VerifyEditorDesignTokensAndWidgets();
    VerifyFullWidthHierarchyHighlights();
    VerifyFlatTreeConnectors();
    VerifyInspectorSummary();
    VerifyAssetItemWidget();
    ImGui::DestroyContext();
    RunLevelMenuTests();
    RunExecutionModeMenuTests();
    std::cout << "SearchBar headless tests passed\n";
}
