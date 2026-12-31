#include "WidgetGalleryPanel.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include "Editor/Gui/Widgets/AssetItemWidget.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Gui/Widgets/FlatTreeLines.h"
#include "Editor/Gui/Widgets/InspectorSummary.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Editor/Services/LocalizationService.h"
#include "ThirdParty/imgui/imgui.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

namespace NexusEngine {
namespace {
using namespace UI;

struct Chapter {
    const char* key;
    const char* icon;
    const char* api;
    const char* aliases;
};

constexpr Chapter chapters[]{
    {"gallery.controls", "settings", "IconButton / IconTextButton / SearchBar / Play Pause Stop", "controls buttons search ボタン 検索 再生"},
    {"gallery.properties", "viewport.translate", "PropertyTable / PropertyBool / PropertyInt / PropertyFloat / PropertyRange / PropertyVector / PropertyRotation / PropertyColor / PropertyEnum / PropertyText / XYZ", "properties transform プロパティ 変換 数値 色"},
    {"gallery.assets", "asset_model", "MeasureAssetTiles / DrawAssetItemVisual / AssetPropertyWidget / Asset Slot Card", "assets cards slots アセット カード スロット"},
    {"gallery.hierarchy", "folder", "TreeNodeEx / PrepareFlatTreeLines / TableTreeRowStyleScope / HighlightTableTreeRow / RestrictionButton / InspectorSummary / Hierarchy", "hierarchy selection tree outliner 階層 ツリー 選択 アウトライナー"},
    {"gallery.nodes", "asset_material", "NodeEditor / NodeDef / PinDef / DrawWire / Navigation / Palette / MiniMap", "nodes graph ノード グラフ"},
    {"gallery.icons", "help.iconGuide", "EditorIcon / EditorIconDefinitions / Icon Library", "icons アイコン"}
};

std::string Fold(std::string_view text) {
    std::string result(text);
    // ASCIIのAPI名とUTF-8の日本語分類を同じ検索欄で扱う。
    for (auto& character : result) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte < 128) {
            character = static_cast<char>(std::tolower(byte));
        }
    }
    return result;
}

bool Matches(std::string_view text, std::string_view foldedQuery) {
    return foldedQuery.empty() || Fold(text).find(foldedQuery) != std::string::npos;
}

float Available() {
    return std::max(1.f, ImGui::GetContentRegionAvail().x);
}

float ButtonWidth(const char* label) {
    return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetFrameHeight() +
        ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemInnerSpacing.x;
}

ItemOptions SampleField(std::string_view id, bool enabled = true) {
    return {.id = ItemId::FromString(id), .enabled = enabled};
}

// Scopeは実Editorと同じTheme変換を使用し、色/寸法/フォントを子Windowだけへ適用。
// SettingsやImGuiフォントAtlasの再構築は行わない。親のDisabled Alphaも維持する。
class PreviewAppearanceScope final {
public:
    PreviewAppearanceScope(WidgetGalleryPanel::Appearance appearance, float scale)
        : saved_(ImGui::GetStyle()) {
        if (appearance == WidgetGalleryPanel::Appearance::Current && scale <= 0.f) {
            return;
        }
        const auto background = saved_.Colors[ImGuiCol_WindowBg];
        const bool currentLight = (background.x + background.y + background.z) / 3.f > .5f;
        const bool light = appearance == WidgetGalleryPanel::Appearance::Current ?
            currentLight : appearance == WidgetGalleryPanel::Appearance::Light;
        ApplyEditorStyle({.light = light, .fontSize = saved_.FontSizeBase,
            .scale = scale > 0.f ? scale : saved_.FontScaleMain});
        auto& style = ImGui::GetStyle();
        if (appearance == WidgetGalleryPanel::Appearance::Current) {
            std::copy(std::begin(saved_.Colors), std::end(saved_.Colors), std::begin(style.Colors));
        }
        style.Alpha = saved_.Alpha;
        style.DisabledAlpha = saved_.DisabledAlpha;
        style.FontScaleDpi = saved_.FontScaleDpi;
        ImGui::PushFont(nullptr, style.FontSizeBase);
        active_ = true;
    }

    ~PreviewAppearanceScope() {
        if (active_) {
            // 元styleを戻した上でFontStackを戻し、次Panelの文字サイズにも漏らさない。
            ImGui::GetStyle() = saved_;
            ImGui::PopFont();
        }
    }
    PreviewAppearanceScope(const PreviewAppearanceScope&) = delete;
    PreviewAppearanceScope& operator=(const PreviewAppearanceScope&) = delete;
private:
    ImGuiStyle saved_;
    bool active_ = false;
};

void ChapterHeading(const Chapter& chapter, const LocalizationService& text) {
    ImGui::Spacing();
    IconSectionHeading(chapter.icon, text.Text(chapter.key));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", chapter.api);
    ImGui::PopStyleColor();
}
}

struct WidgetGalleryPanel::Impl {
    Appearance appearance = Appearance::Current;
    PreviewWidth width = PreviewWidth::Available;
    float scale = 0.f;
    int chapter = -1;
    std::string search, exampleSearch, iconSearch;

    // すべてGalleryの寿命だけ保持するfixture値。Editorのcommand/history/selectionへ接続しない。
    int pressed = 0;
    int transport = 0;
    bool toggle = true, disabledToggle = true;
    int amount = 4, quality = 1;
    float roughness = .35f, speed = 1.25f;
    std::array<float, 3> position{1.f, 2.f, -.5f};
    std::array<float, 4> rotation{0.f, 0.f, 0.f, 1.f}, color{.35f, .64f, .91f, 1.f};
    std::string sampleText = "SM_Example_長い名前";
    int selectedAsset = 0;
    PropertyValue slot = std::string("Gallery/SM_Demo.glb");
    AssetPropertyWidget assetSlot;
    bool folderOpen = true;
    int treeSelected = 1;
    std::array<int, 4> eye{2, 0, 1, 0}, lock{0, 0, 1, 2};
    NodeEditor nodeEditor;
    bool nodeFirstFrame = true;
    float nodeZoom = 1.f, nodeValue = .6f, factor = .4f;
    bool linkA = true, linkB = true;
    int paletteChoice = 0;
    std::array<std::array<float, 2>, 3> nodePositions{{{16.f, 45.f}, {230.f, 95.f}, {445.f, 55.f}}};

    Impl() {
        // 実AssetPropertyWidgetの外見・clear・picker・dropを使う一方、空の
        // 非作成fixture rootだけを渡す。Project内ファイルのload/ID発行は行わない。
        std::error_code error;
        auto root = std::filesystem::temp_directory_path(error);
        if (error) {
            root = std::filesystem::absolute("Generated", error);
        }
        root /= "NexusWidgetGallery-NoAssets-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        assetSlot.Configure(root,
            [](const std::filesystem::path&, bool) -> Result<std::string> {
                return std::unexpected(Error(ErrorCategory::Resource, 130, "Gallery accepts only demo values."));
            },
            [](const std::string&) -> const ModelAssetData* {
                return nullptr;
            },
            [](const std::string&, bool, int) -> ImTextureRef {
                // 借用するのはこのframeの登録済みアイコンだけ。画像生成要求を発行しない。
                if (const auto* icon = ResolveEditorIcon("asset_model")) {
                    return *icon;
                }
                return {};
            });
    }

    void Controls(const LocalizationService& text) {
        bool first = true;
        for (const auto* command : {"file.save", "edit.undo", "edit.redo"}) {
            const auto label = text.Label(command, command);
            if (!first) {
                ContinueToolbarRow(ImGui::GetFrameHeight());
            }
            first = false;
            if (IconButton(command, label.c_str())) {
                ++pressed;
            }
        }
        ContinueToolbarRow(ImGui::GetFrameHeight());
        IconButton("edit.delete", text.Label("gallery.disabled", "DisabledButton").c_str(), false);
        ImGui::TextDisabled("%s: %d", text.Text("gallery.presses").c_str(), pressed);

        // 実Toolbarで同じ工具画像を使用するC++/C#を、ラベルも含めて比較する。
        const auto cpp = text.Label("project.reloadCppShort", "DemoCpp");
        const auto cs = text.Label("project.reloadCSharpShort", "DemoCSharp");
        if (IconTextButton("project.reloadCpp", cpp.c_str())) {
            ++pressed;
        }
        ContinueToolbarRow(ButtonWidth(cs.c_str()));
        if (IconTextButton("project.reloadCSharp", cs.c_str())) {
            ++pressed;
        }
        ImGui::TextDisabled("%s", text.Text("gallery.localCommands").c_str());

        if (IconButton("play.start", text.Label("play.start", "DemoPlay").c_str(), transport == 0)) {
            transport = 1;
        }
        ContinueToolbarRow(ImGui::GetFrameHeight());
        const auto pause = transport == 2 ? "play.resume" : "play.pause";
        if (IconButton(pause, text.Label(pause, "DemoPause").c_str(), transport != 0, transport == 2)) {
            transport = transport == 2 ? 1 : 2;
        }
        ContinueToolbarRow(ImGui::GetFrameHeight());
        if (IconButton("play.stop", text.Label("play.stop", "DemoStop").c_str(), transport != 0)) {
            transport = 0;
        }
        ImGui::TextDisabled("%s", text.Text(transport == 0 ? "gallery.stopped" :
            transport == 1 ? "gallery.playing" : "gallery.paused").c_str());
        SearchBar("DemoSearch", exampleSearch, text.Text("gallery.sampleSearch").c_str());
        if (!exampleSearch.empty()) {
            ImGui::TextWrapped("%s", exampleSearch.c_str());
        }
    }

    void Properties(const LocalizationService& text) {
        InspectorSummary("viewport.translate", "Gallery_Transform_長い名前", text.Text("gallery.fixtureInspector"));
        PropertyTable table("GalleryProperties");
        if (table.Row(text.Text("gallery.toggle"))) {
            PropertyBool(SampleField("toggle"), toggle);
        }
        if (table.Row(text.Text("gallery.disabled"))) {
            PropertyBool(SampleField("locked", false), disabledToggle);
        }
        if (table.Row("Count")) {
            PropertyInt(SampleField("count"), amount);
        }
        if (table.Row("Speed")) {
            PropertyFloat(SampleField("speed"), speed);
        }
        if (table.Row("Roughness")) {
            PropertyRange(SampleField("range"), roughness, 0.f, 1.f);
        }
        if (table.Row("Position XYZ")) {
            PropertyVector(SampleField("xyz"), position, .01f);
        }
        if (table.Row("Rotation XYZ")) {
            PropertyRotation(SampleField("rotation"), rotation);
        }
        if (table.Row("Color RGBA")) {
            PropertyColor(SampleField("color"), color);
        }
        if (table.Row("Quality")) {
            const EnumOption options[]{{0, "Low"}, {1, "Medium"}, {2, "High"}};
            PropertyEnum(SampleField("quality"), quality, options);
        }
        if (table.Row("Name")) {
            PropertyText(SampleField("name"), sampleText, 256);
        }
    }

    void Assets(const LocalizationService& text) {
        struct Sample {
            const char* icon;
            const char* name;
            const char* kind;
            bool missing, dirty, readOnly;
        };
        constexpr Sample samples[]{
            {"asset_model", "SM_Bench_Example_LongName.glb", "asset.model", false, false, false},
            {"asset_material_instance", "MI_Wall_Weathered.nxmatinstance", "asset.material", false, true, false},
            {"asset_model", "SM_Missing.glb", "asset.model", true, false, false},
            {"asset_texture", "Engine_Normal.png", "asset.texture", false, false, true}
        };
        const auto layout = MeasureAssetTiles(Available(), ImGui::GetFontSize() * 5.f);
        const int columns = std::min(layout.columns, static_cast<int>(std::size(samples)));
        if (ImGui::BeginTable("DemoTiles", columns, ImGuiTableFlags_SizingStretchSame)) {
            for (int index = 0; index < static_cast<int>(std::size(samples)); ++index) {
                ImGui::TableNextColumn();
                ImGui::PushID(index);
                const float cell = Available();
                const auto& sample = samples[index];
                const auto start = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##tile", selectedAsset == index, 0, {cell, layout.itemHeight})) {
                    selectedAsset = index;
                }
                DrawAssetItemVisual(start, cell, layout.itemHeight, layout.previewSide,
                    sample.icon, sample.name, text.Text(sample.kind), {}, selectedAsset == index,
                    ImGui::IsItemHovered(), sample.missing, sample.dirty, sample.readOnly);
                ImGui::SetItemTooltip("%s", sample.name);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (IconTextButton("asset_model", text.Label("gallery.assignDemo", "DemoAssign").c_str())) {
            slot = std::string("Gallery/SM_Demo.glb");
        }
        ImGui::PushID("GallerySlot");
        const PropertyDescriptor descriptor{.kind = PropertyKind::MeshAsset};
        const auto label = text.Text("gallery.slot");
        // MeshAssetの非stable参照だけを使う。Drop callbackは外部ファイルを必ず拒否する。
        assetSlot.Draw({.id = ItemId::FromString("GallerySlot"), .label = label},
            slot, descriptor, text, {}, -1);
        ImGui::PopID();
        ImGui::TextWrapped("%s", text.Text("gallery.slotHelp").c_str());
    }

    void Hierarchy(const LocalizationService& text) {
        const auto visible = text.Text("gallery.visibility");
        const auto selection = text.Text("gallery.lock");
        const size_t count = folderOpen ? 4 : 2;
        const int fixtureRows[]{0, 1, 2, 3};
        const int collapsedRows[]{0, 3};
        const char* labels[]{"Sample Collection", "Building_長い名前", "Camera", "Backdrop"};
        std::vector<FlatTreeLineRow> rows(count);
        for (size_t i = 0; i < count; ++i) {
            const auto id = folderOpen ? fixtureRows[i] : collapsedRows[i];
            rows[i].depth = (id == 1 || id == 2) ? 1 : 0;
        }
        PrepareFlatTreeLines(rows);
        if (ImGui::BeginTable("DemoHierarchy", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
            const float control = ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.x * 2;
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Visibility", ImGuiTableColumnFlags_WidthFixed, control);
            ImGui::TableSetupColumn("Lock", ImGuiTableColumnFlags_WidthFixed, control);
            for (size_t i = 0; i < count; ++i) {
                const int id = folderOpen ? fixtureRows[i] : collapsedRows[i];
                ImGui::PushID(id);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                const float origin = ImGui::GetCursorScreenPos().x;
                const float indentation = ImGui::GetStyle().IndentSpacing * static_cast<float>(rows[i].depth);
                if (indentation > 0.f) {
                    ImGui::Indent(indentation);
                }
                if (id == 0) {
                    ImGui::SetNextItemOpen(folderOpen, ImGuiCond_Always);
                }
                auto flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                    ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_DrawLinesNone;
                if (id != 0) {
                    flags |= ImGuiTreeNodeFlags_Leaf;
                }
                if (treeSelected == id) {
                    flags |= ImGuiTreeNodeFlags_Selected;
                }
                bool open;
                {
                    const TableTreeRowStyleScope style;
                    open = ImGui::TreeNodeEx("Node", flags, "%s", labels[id]);
                }
                DrawFlatTreeNodeLines(rows, i, origin);
                const bool hovered = ImGui::IsItemHovered();
                const bool focused = ImGui::IsItemFocused();
                if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                    treeSelected = id;
                }
                // 展開状態は次frameのvisible行へ反映し、このframeの親indexを変えない。
                const bool changeFolder = id == 0 && open != folderOpen;
                HighlightTableTreeRow(treeSelected == id, hovered, focused);
                if (treeSelected == id) {
                    DrawTableTreeRowSelectionIndicator(origin);
                }
                if (indentation > 0.f) {
                    ImGui::Unindent(indentation);
                }
                ImGui::TableSetColumnIndex(1);
                if (RestrictionButton("Eye", visible.c_str(), true, eye[id], true)) {
                    eye[id] = eye[id] == 1 ? 0 : 1;
                }
                ImGui::TableSetColumnIndex(2);
                if (RestrictionButton("Lock", selection.c_str(), false, lock[id], true)) {
                    lock[id] = lock[id] == 1 ? 0 : 1;
                }
                ImGui::PopID();
                if (changeFolder) {
                    // 現在のcountと行IDを最後まで保持する。
                    if (i == 0) {
                        pendingFolder = open;
                    }
                }
            }
            ImGui::EndTable();
        }
        if (pendingFolder.has_value()) {
            folderOpen = *pendingFolder;
            pendingFolder.reset();
        }
    }
    std::optional<bool> pendingFolder;

    void Nodes(const LocalizationService& text) {
        NodeEditorSession session(nodeEditor);
        auto& theme = nodeEditor.Theme();
        theme.types["Scalar"] = {theme.green, PinShape::Circle};
        theme.types["Surface"] = {theme.gold, PinShape::Triangle};
        theme.categories["Input"] = theme.green;
        theme.categories["Math"] = theme.purple;
        theme.categories["Output"] = theme.slate;
        const auto selected = nodeFirstFrame ? std::vector<int>{} : nodeEditor.SelectedNodes();
        const auto actions = nodeEditor.Navigation(nodeZoom, !selected.empty(), text);
        if (IconTextButton("add", text.Label("gallery.nodePalette", "DemoPalette").c_str())) {
            ImGui::OpenPopup("DemoNodePalette");
        }
        if (ImGui::BeginPopup("DemoNodePalette")) {
            const std::vector<PaletteEntry> entries{
                {1, "Scalar", "Input", "number float"},
                {2, "Multiply", "Math", "scalar math"},
                {3, "Surface", "Output", "material"}
            };
            if (const int choice = nodeEditor.Palette(entries, &text); choice > 0) {
                paletteChoice = choice;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (paletteChoice > 0) {
            ImGui::TextDisabled("%s %d", text.Text("gallery.paletteChoice").c_str(), paletteChoice);
        }
        const bool visible = ImGui::BeginChild("DemoNodeCanvas", {0, ImGui::GetFontSize() * 16.f},
            ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        if (visible) {
            const auto origin = ImGui::GetCursorScreenPos();
            const auto available = ImGui::GetContentRegionAvail();
            const std::array<float, 2> size{available.x, available.y};
            const float zoom = nodeZoom;
            {
                NodeEditorCanvas canvas(nodeEditor, zoom);
                for (int id = 1; id <= 3; ++id) {
                    const auto p = nodePositions[id - 1];
                    nodeEditor.SetNodePosition(id, {p[0] * zoom, p[1] * zoom});
                }
                NodeDef first{1, "Scalar", "Input"};
                first.bodyId = 101;
                first.body = [&] {
                    auto options = SampleField("GalleryNodeValue");
                    options.size.x = ImGui::GetFontSize() * 4.5f;
                    PropertyFloat(options, nodeValue);
                };
                first.pins.push_back({11, "Value", "Scalar", PinDirection::Output, linkA, {}});
                nodeEditor.DrawNode(first);

                NodeDef math{2, "Multiply", "Math"};
                math.pins.push_back({21, "A", "Scalar", PinDirection::Input, linkA, {}});
                math.pins.push_back({22, "B", "Scalar", PinDirection::Input, false, [&] {
                    auto options = SampleField("GalleryFactor");
                    options.size.x = ImGui::GetFontSize() * 4.f;
                    PropertyFloat(options, factor);
                }});
                math.pins.push_back({23, "Result", "Scalar", PinDirection::Output, linkB, {}});
                nodeEditor.DrawNode(math);

                NodeDef output{3, "Surface", "Output"};
                output.pins.push_back({31, "Weight", "Scalar", PinDirection::Input, linkB, {}});
                output.bodyId = 301;
                output.body = [&] {
                    ImGui::Text("%.2f", nodeValue * factor);
                };
                nodeEditor.DrawNode(output);
                if (linkA) {
                    nodeEditor.DrawWire({201, 11, 21, "Scalar", true, false});
                }
                if (linkB) {
                    nodeEditor.DrawWire({202, 23, 31, "Scalar", true, false});
                }
                nodeEditor.MiniMap();
            }
            std::vector<NodeEditor::Layout> layouts;
            for (int id = 1; id <= 3; ++id) {
                const auto p = nodeEditor.NodePosition(id);
                nodePositions[id - 1] = {p[0] / zoom, p[1] / zoom};
                layouts.push_back({id, nodePositions[id - 1]});
            }
            int from = 0, to = 0;
            const auto accepts = [](int output, int input) {
                return (output == 11 && input == 21) || (output == 23 && input == 31);
            };
            nodeEditor.ConnectionFeedback(accepts);
            if (nodeEditor.LinkCreated(from, to)) {
                if (from == 11 && to == 21) {
                    linkA = true;
                }
                if (from == 23 && to == 31) {
                    linkB = true;
                }
            }
            int removed = 0;
            if (nodeEditor.LinkDestroyed(removed)) {
                if (removed == 201) {
                    linkA = false;
                }
                if (removed == 202) {
                    linkB = false;
                }
            }
            if (nodeFirstFrame || actions.frameAll) {
                nodeZoom = nodeEditor.FrameAll(layouts, size, zoom);
            } else if (actions.frameSelection) {
                std::erase_if(layouts, [&](const auto& layout) {
                    return std::ranges::find(selected, layout.id) == selected.end();
                });
                nodeZoom = nodeEditor.FrameAll(layouts, size, zoom);
            } else if (actions.requestedZoom != zoom) {
                nodeZoom = nodeEditor.ZoomAt(zoom, actions.requestedZoom, {size[0] * .5f, size[1] * .5f});
            } else {
                nodeZoom = nodeEditor.ZoomFromWheel(zoom, {origin.x, origin.y});
            }
            nodeFirstFrame = false;
        }
        ImGui::EndChild();
        ImGui::TextWrapped("%s", text.Text("gallery.nodeHelp").c_str());
    }

    void Icons(const LocalizationService& text, std::string_view query, bool filterGlobalQuery) {
        SearchBar("GalleryIconSearch", iconSearch, text.Text("gallery.iconSearch").c_str());
        const auto local = Fold(iconSearch);
        std::vector<const EditorIconDefinition*> visible;
        // Iconの画像は登録済みProviderから毎描画時に借用する。パネル所有Textureを作らない。
        for (const auto& icon : EditorIconDefinitions()) {
            if ((Matches(icon.id, local) || Matches(icon.file, local)) &&
                (!filterGlobalQuery || Matches(icon.id, query) || Matches(icon.file, query))) {
                visible.push_back(&icon);
            }
        }
        ImGui::TextDisabled("%zu / %zu", visible.size(), EditorIconDefinitions().size());
        if (ImGui::BeginTable("DemoIconTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
            const float iconSize = ImGui::GetFontSize() * 1.25f;
            ImGui::TableSetupColumn(text.Text("gallery.iconColumn").c_str(), ImGuiTableColumnFlags_WidthFixed,
                iconSize + ImGui::GetStyle().CellPadding.x * 2);
            ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableSetupColumn(text.Text("gallery.iconFile").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.f);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(visible.size()), iconSize + ImGui::GetStyle().CellPadding.y * 2.f);
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    const auto& icon = *visible[i];
                    ImGui::PushID(i);
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    EditorIcon(icon.id, iconSize);
                    ImGui::SetItemTooltip("%.*s", static_cast<int>(icon.id.size()), icon.id.data());
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(icon.id.data(), icon.id.data() + icon.id.size());
                    ImGui::SetItemTooltip("%.*s", static_cast<int>(icon.id.size()), icon.id.data());
                    ImGui::TableSetColumnIndex(2);
                    if (icon.file.empty()) {
                        ImGui::TextDisabled("-");
                    } else {
                        ImGui::TextUnformatted(icon.file.data(), icon.file.data() + icon.file.size());
                        ImGui::SetItemTooltip("%.*s", static_cast<int>(icon.file.size()), icon.file.data());
                    }
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
    }

    void ResetFixtures() {
        pressed = transport = 0;
        toggle = disabledToggle = true;
        amount = 4;
        quality = 1;
        roughness = .35f;
        speed = 1.25f;
        position = {1.f, 2.f, -.5f};
        rotation = {0.f, 0.f, 0.f, 1.f};
        color = {.35f, .64f, .91f, 1.f};
        sampleText = "SM_Example_長い名前";
        exampleSearch.clear();
        iconSearch.clear();
        selectedAsset = 0;
        slot = std::string("Gallery/SM_Demo.glb");
        folderOpen = true;
        treeSelected = 1;
        eye = {2, 0, 1, 0};
        lock = {0, 0, 1, 2};
        nodeFirstFrame = true;
        nodeZoom = 1.f;
        nodePositions = {{{16.f, 45.f}, {230.f, 95.f}, {445.f, 55.f}}};
        linkA = linkB = true;
        paletteChoice = 0;
        nodeValue = .6f;
        factor = .4f;
        // 既存ImNodesコンテキストを破棄せず、fixtureの選択だけを初期化する。
        NodeEditorSession session(nodeEditor);
        nodeEditor.ClearSelection();
        nodeEditor.ClearGroups();
        nodeEditor.SetPanning({0, 0});
    }
};

WidgetGalleryPanel::WidgetGalleryPanel() : impl_(std::make_unique<Impl>()) {
}

WidgetGalleryPanel::~WidgetGalleryPanel() = default;

std::string_view WidgetGalleryPanel::Id() const noexcept {
    return "WidgetGallery";
}

std::string_view WidgetGalleryPanel::TitleKey() const noexcept {
    return "panel.widgetGallery";
}

std::array<float, 2> WidgetGalleryPanel::InitialSize() const noexcept {
    return {900.f, 720.f};
}

void WidgetGalleryPanel::SetPresentation(Appearance appearance, float scale, PreviewWidth width) {
    impl_->appearance = static_cast<Appearance>(std::clamp(static_cast<int>(appearance), 0, 2));
    impl_->scale = std::isfinite(scale) && scale > 0.f ? std::clamp(scale, .75f, 2.f) : 0.f;
    impl_->width = static_cast<PreviewWidth>(std::clamp(static_cast<int>(width), 0, 3));
}

void WidgetGalleryPanel::SetSearch(std::string query) {
    impl_->search = std::move(query);
}

void WidgetGalleryPanel::Draw(const EditorContext& context) {
    auto& state = *impl_;
    const auto& text = context.text;
    ImGui::PushID("WidgetGallery");
    InspectorSummary("help.iconGuide", text.Text("panel.widgetGallery"), text.Text("gallery.safeFixture"));
    SearchBar("GallerySearch", state.search, text.Text("gallery.search").c_str());

    const auto combo = [&](const char* id, std::string_view caption, const std::string& preview, const auto& items) {
        ImGui::PushID(id);
        ImGui::TextDisabled("%.*s", static_cast<int>(caption.size()), caption.data());
        ImGui::SetNextItemWidth(std::min(Available(), ImGui::GetFontSize() * 13.f));
        if (ImGui::BeginCombo("##option", preview.c_str())) {
            items();
            ImGui::EndCombo();
        }
        ImGui::PopID();
    };
    // Galleryの条件変更は全てローカル。小パネルでも折返して表示する。
    ImGui::BeginGroup();
    combo("Category", text.Text("gallery.category"), state.chapter < 0 ? text.Text("gallery.all") :
        text.Text(chapters[state.chapter].key), [&] {
        if (ImGui::Selectable(text.Text("gallery.all").c_str(), state.chapter == -1)) {
            state.chapter = -1;
        }
        for (int i = 0; i < static_cast<int>(std::size(chapters)); ++i) {
            if (ImGui::Selectable(text.Text(chapters[i].key).c_str(), state.chapter == i)) {
                state.chapter = i;
            }
        }
    });
    ImGui::EndGroup();
    ContinueToolbarRow(ImGui::GetFontSize() * 13.f);
    ImGui::BeginGroup();
    constexpr const char* appearances[]{"gallery.current", "gallery.dark", "gallery.light"};
    combo("Theme", text.Text("gallery.theme"), text.Text(appearances[static_cast<int>(state.appearance)]), [&] {
        for (int i = 0; i < static_cast<int>(std::size(appearances)); ++i) {
            if (ImGui::Selectable(text.Text(appearances[i]).c_str(), i == static_cast<int>(state.appearance))) {
                state.appearance = static_cast<Appearance>(i);
            }
        }
    });
    ImGui::EndGroup();
    ContinueToolbarRow(ImGui::GetFontSize() * 13.f);
    ImGui::BeginGroup();
    const auto scaleLabel = state.scale == 0.f ? text.Text("gallery.current") :
        std::to_string(static_cast<int>(state.scale * 100.f)) + "%";
    combo("Scale", text.Text("gallery.scale"), scaleLabel, [&] {
        for (float size : {0.f, 1.f, 1.25f, 1.5f, 2.f}) {
            const auto label = size == 0.f ? text.Text("gallery.current") : std::to_string(static_cast<int>(size * 100.f)) + "%";
            if (ImGui::Selectable(label.c_str(), state.scale == size)) {
                state.scale = size;
            }
        }
    });
    ImGui::EndGroup();
    ContinueToolbarRow(ImGui::GetFontSize() * 13.f);
    ImGui::BeginGroup();
    constexpr const char* widths[]{"gallery.available", "gallery.narrow", "gallery.standard", "gallery.wide"};
    combo("Width", text.Text("gallery.width"), text.Text(widths[static_cast<int>(state.width)]), [&] {
        for (int i = 0; i < static_cast<int>(std::size(widths)); ++i) {
            if (ImGui::Selectable(text.Text(widths[i]).c_str(), i == static_cast<int>(state.width))) {
                state.width = static_cast<PreviewWidth>(i);
            }
        }
    });
    ImGui::EndGroup();

    const auto reset = text.Label("gallery.reset", "ResetFixtures");
    ContinueToolbarRow(ButtonWidth(reset.c_str()));
    if (IconTextButton("window.reset", reset.c_str())) {
        state.ResetFixtures();
    }
    ImGui::Separator();
    const float actualScale = state.scale > 0.f ? state.scale : ImGui::GetStyle().FontScaleMain;
    constexpr float logicalWidths[]{0.f, 280.f, 500.f, 760.f};
    const auto requested = logicalWidths[static_cast<int>(state.width)];
    const float pixels = requested > 0.f ? std::min(Available(), requested * actualScale) : Available();
    ImGui::TextDisabled("%s: %.0f px | %.0f%%", text.Text("gallery.canvas").c_str(), pixels, actualScale * 100.f);

    {
        PreviewAppearanceScope style(state.appearance, state.scale);
        if (ImGui::BeginChild("GalleryPreview", {pixels, 0.f}, ImGuiChildFlags_Borders)) {
            const auto query = Fold(state.search);
            bool submitted = false;
            for (int index = 0; index < static_cast<int>(std::size(chapters)); ++index) {
                if (state.chapter >= 0 && state.chapter != index) {
                    continue;
                }
                const auto& chapter = chapters[index];
                const bool sectionMatch = Matches(text.Text(chapter.key), query) || Matches(chapter.api, query) ||
                    Matches(chapter.key, query) || Matches(chapter.aliases, query);
                const bool iconMatch = index == 5 && std::ranges::any_of(EditorIconDefinitions(), [&](const auto& icon) {
                    return Matches(icon.id, query) || Matches(icon.file, query);
                });
                if (!sectionMatch && !iconMatch) {
                    continue;
                }
                submitted = true;
                ImGui::PushID(index);
                ChapterHeading(chapter, text);
                switch (index) {
                case 0:
                    state.Controls(text);
                    break;
                case 1:
                    state.Properties(text);
                    break;
                case 2:
                    state.Assets(text);
                    break;
                case 3:
                    state.Hierarchy(text);
                    break;
                case 4:
                    state.Nodes(text);
                    break;
                case 5:
                    state.Icons(text, query, !sectionMatch);
                    break;
                default:
                    break;
                }
                ImGui::PopID();
                ImGui::Spacing();
            }
            if (!submitted) {
                ImGui::TextWrapped("%s", text.Text("gallery.noResults").c_str());
            }
        }
        ImGui::EndChild();
    }
    ImGui::PopID();
}
}
