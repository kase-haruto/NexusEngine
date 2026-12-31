#include "ThirdParty/imnodes/imnodes_internal.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include "Graphics/Material/MaterialGraphDefaults.h"
#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Editor/Services/LocalizationService.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace NexusEngine::Tests {
namespace {
void ExpectNodes(bool value, const char* message) {
    if(!value) {
        throw std::runtime_error(message);
    }
}
void DrawNode(UI::NodeEditor& editor) {
    editor.BeginNode(1);
    editor.BeginTitle();
    ImGui::TextUnformatted("Shared node");
    editor.EndTitle();
    editor.BeginInput(3);
    ImGui::TextUnformatted("Input");
    editor.EndInput();
    editor.BeginOutput(4);
    ImGui::TextUnformatted("Output");
    editor.EndOutput();
    editor.EndNode();
}
// カメラ入力はNative Windowに依存させず、本番と同じImGui itemへ右・中ボタンを送る。
void CheckSharedPreviewCamera(ImGuiIO& io) {
    float yaw = 0.f, pitch = 0.f, distance = 4.f;
    Vector3 pan{};
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({30.f, 30.f});
        ImGui::SetNextWindowSize({400.f, 260.f});
        ImGui::SetNextWindowFocus();
        ImGui::Begin("Preview input");
        const bool focused = UI::DrawPreviewOrbitSurface(2, {340.f, 192.f}, {}, yaw, pitch, distance, pan, .15f, 1000.f);
        ImGui::End();
        ImGui::Render();
        return focused;
    };
    io.AddMousePosEvent(120.f, 120.f);
    frame();
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
    frame();
    io.AddMousePosEvent(150.f, 144.f);
    frame();
    ExpectNodes(yaw > .3f && pitch > .2f && pan.LengthSquared() == 0.f,
        "Preview right drag did not orbit independently of pan.");
    io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, true);
    frame();
    io.AddMousePosEvent(190.f, 165.f);
    frame();
    ExpectNodes(pan.LengthSquared() > .01f && yaw < .4f && pitch < .32f,
        "Preview middle drag changed the orbit or did not pan.");
    io.AddMouseButtonEvent(ImGuiMouseButton_Middle, false);
    frame();
    io.AddMouseWheelEvent(0.f, 1.f);
    frame();
    ExpectNodes(distance < 4.f, "Preview did not zoom on the wheel.");
    io.AddKeyEvent(ImGuiKey_F, true);
    ExpectNodes(frame(), "Preview focus shortcut was not handled over the image.");
    UI::FocusPreviewOrbit(distance, pan, 4.f);
    ExpectNodes(distance == 4.f && pan.LengthSquared() == 0.f && yaw > .3f,
        "Preview focus did not restore framing while retaining the orbit.");
}
}

void CheckNodeUtilities(ImGuiIO& io) {
    LocalizationService text;
    ExpectNodes(text.Load("Project/Resources/Editor/Localization"), "Node localization not loaded.");
    const std::vector<UI::PaletteEntry> entries{
        {1, "Vector Multiply", "Math", "multiply 乗算"},
        {2, "Multiply", "Math", "mul 乗算"},
        {3, "Scale", "Math", "multiply 乗算"},
        {4, "Multiply Texture", "Texture", "画像"},
        {5, "Blend", "Texture", "画像 合成"}
    };
    const auto hits = UI::RankPaletteEntries(entries, "MULTI math");
    ExpectNodes(hits == std::vector<size_t>{1,0,2}, "Palette case/AND/prefix ranking changed.");
    ExpectNodes(UI::RankPaletteEntries(entries, "乗算　MATH") == std::vector<size_t>{0,1,2},
        "Japanese alias and full-width separator were not matched.");
    ExpectNodes(UI::RankPaletteEntries(entries, "not present").empty(), "Unknown query produced a fake result.");
    ExpectNodes(UI::RankPaletteEntries(entries, "").size() == entries.size(), "Empty palette query hid items.");

    UI::NodeEditor first, second;
    first.AddComment({2,1,2}, "Test");
    first.AddComment({1,2}, "Duplicate");
    first.AddComment({}, "");
    first.AddComment({2,3}, "Prune");
    ExpectNodes(first.CommentCount() == 2 && second.CommentCount() == 0, "Comment duplicate/context isolation failed.");
    first.PruneComments({2});
    ExpectNodes(first.CommentCount() == 1, "Comment prune did not remove duplicate survivors.");
    first.PruneComments({});
    ExpectNodes(first.CommentCount() == 0, "Empty comments survived prune.");
    first.AddComment({1}, "Old graph");
    first.ClearGroups();
    ExpectNodes(first.CommentCount() == 0, "Replacing graph did not clear comments.");

    const auto checkFrame = [&](bool light, bool small) {
        UI::ApplyEditorStyle({light, 18.f, 1.5f});
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({20,20});
        ImGui::SetNextWindowSize({small ? 340.f : 820.f, 620.f});
        ImGui::Begin("Navigation controls", nullptr, ImGuiWindowFlags_NoSavedSettings);
        UI::NodeEditorSession session(first);
        const auto actions = first.Navigation(1.f, true, text);
        ImGui::BeginChild("NavCanvas", {0, small ? 100.f : 400.f});
        {
            UI::NodeEditorCanvas canvas(first);
            const auto accent = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
            ExpectNodes(first.Theme().selection == accent, "Node selection does not match editor accent.");
            const auto grid = ImGui::ColorConvertFloat4ToU32(ImGui::GetStyleColorVec4(ImGuiCol_ChildBg));
            ExpectNodes(first.Theme().grid == grid, "Node grid did not follow the editor theme.");
            first.SetNodePosition(1,{40.f,40.f});
            DrawNode(first);
            first.MiniMap();
            const bool enabled = first.NativeContext()->EditorCtx->MiniMapEnabled;
            ExpectNodes(enabled == (first.MiniMapVisible() && !small), "Minimap toggle/size restriction failed.");
            canvas.Close();
        }
        ImGui::EndChild();
        ImGui::End();
        ImGui::Render();
        return actions;
    };
    checkFrame(false, false);
    checkFrame(false, false);
    auto* window = ImGui::FindWindowByName("Navigation controls");
    ExpectNodes(window != nullptr, "Node navigation window unavailable.");
    const void* context = first.NativeContext();
    const auto seed = ImHashData(&context, sizeof(context), window->ID);
    const auto activate = [&](const char* id) {
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(ImHashStr(id, 0, seed));
        return checkFrame(false, false);
    };
    const auto fitAll = activate("###NodeFitAll");
    ExpectNodes(fitAll.frameAll && !fitAll.frameSelection, "Frame-all control not routed.");
    const auto fitSelection = activate("###NodeFitSelection");
    ExpectNodes(fitSelection.frameSelection, "Frame-selection control not routed.");
    const auto zoomIn = activate("###NodeZoomIn");
    ExpectNodes(zoomIn.requestedZoom > 1.f, "Zoom-in control not routed.");
    activate("###NodeMiniMap");
    ExpectNodes(!first.MiniMapVisible() && second.MiniMapVisible(), "Minimap toggle leaked to another editor.");
    checkFrame(true, true);
    checkFrame(true, true);
    ExpectNodes(window->ScrollMax.x < 1.f, "Narrow navigation caused horizontal overflow.");
    activate("###NodeMiniMap");
    ExpectNodes(first.MiniMapVisible(), "Minimap toggle could not be restored.");
    UI::ApplyEditorStyle();

    // 実Popupの検索欄に文字を入力し、IME/検索Enterが直接ノード作成しないことを確認する。
    const auto previousFlags = io.ConfigFlags;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    const auto paletteFrame = [&](bool open = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({20,20});
        ImGui::SetNextWindowSize({640,520});
        ImGui::Begin("Palette input test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        UI::NodeEditorSession session(first);
        int result = -1;
        if (open) {
            ImGui::OpenPopup("Palette input");
        }
        if (ImGui::BeginPopup("Palette input")) {
            result = first.Palette(entries, &text);
            ImGui::EndPopup();
        }
        ImGui::End();
        ImGui::Render();
        return result;
    };
    ExpectNodes(paletteFrame(true) < 0 && paletteFrame() < 0, "Opening a palette created an item.");
    io.AddInputCharactersUTF8("MULTI math");
    ExpectNodes(paletteFrame() < 0, "Typing a node query created a node.");
    io.AddKeyEvent(ImGuiKey_Enter, true);
    ExpectNodes(paletteFrame() < 0, "Search Enter activated a node before explicit result selection.");
    io.AddKeyEvent(ImGuiKey_Enter, false);
    ExpectNodes(paletteFrame() < 0, "Search key release created a node.");
    // 検索を抜けてから実Selectableの明示的なnavigation activateを送る。
    ImGuiWindow* paletteRows = nullptr;
    for (auto* candidate : ImGui::GetCurrentContext()->Windows) {
        if (candidate->Active && std::string_view(candidate->Name).find("Node palette") != std::string_view::npos) {
            paletteRows = candidate;
        }
    }
    ExpectNodes(paletteRows != nullptr, "Palette result child not found.");
    const int key = 2;
    const auto itemSeed = ImHashData(&key, sizeof(key), paletteRows->ID);
    ImGui::FocusWindow(paletteRows);
    ImGui::ActivateItemByID(ImHashStr("###PaletteItem", 0, itemSeed));
    auto picked = paletteFrame();
    if (picked < 0) {
        picked = paletteFrame();
    }
    ExpectNodes(picked == key, "Explicit palette result activation did not choose the matched node.");
    io.ConfigFlags = previousFlags;
}

void RunNodeEditorTests() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1400,900};
    io.DeltaTime = 1.0f/60;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    io.Fonts->SetTexID(1);
    {
        UI::NodeEditor first, second;
        const auto multiplier = MaterialGraphDefault("Multiply", 1);
        const auto vector = MaterialGraphDefault("Dot", 0);
        ExpectNodes(multiplier && multiplier->width == 1 && multiplier->values[0] == 1 &&
            vector && vector->width == 3 && !MaterialGraphDefault("TextureSample", 0),
            "Operand controls must follow the graph evaluator.");
        first.AddComment({1, 2}, "Group");
        auto& theme = first.Theme();
        theme.types["flow"] = {theme.white, UI::PinShape::Triangle};
        theme.categories["custom"] = theme.purple;
        ExpectNodes(theme.Pin("flow").shape == UI::PinShape::Triangle && theme.Header("custom") == theme.purple,
            "Node theme registration failed.");
        ExpectNodes(second.Theme().Pin("flow").color == theme.neutral && second.Theme().Header("custom") == theme.slate,
            "Theme registration leaked across canvases.");
        int values = 0, bodies = 0;
        UI::NodeDef def{2, "Descriptor", "custom"};
        def.pins = {{6, "Value", "flow"}, {7, "Out", "flow", UI::PinDirection::Output}};
        def.pins.front().drawDefault = [&] {
            ++values;
            ImGui::TextUnformatted("0");
        };
        def.pins.back().drawDefault = def.pins.front().drawDefault;
        def.bodyId = 8;
        def.body = [&] {
            ++bodies;
            ImGui::TextUnformatted("Custom");
        };
        for(int frame = 0; frame < 3; ++frame) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize({1200,800});
            ImGui::Begin("Node wrapper tests");
            const auto padding = ImGui::GetStyle().WindowPadding;
            auto* previous = ImNodes::GetCurrentContext();
            {
                UI::NodeEditorSession session(first);
                {
                    ImGui::BeginChild("first canvas",{550,300});
                    UI::NodeEditorCanvas canvas(first,.5f);
                    first.SetNodePosition(1,{20,20});
                    DrawNode(first);
                    first.SetNodePosition(2, {180, 45});
                    first.Align({1, 2}, UI::NodeEditor::Alignment::Top);
                    def.pins.front().connected = frame > 0;
                    first.DrawNode(def);
                    if (frame > 0) {
                        first.DrawWire({9, 4, 6, "flow", true});
                    }
                    ExpectNodes(values == 1 && bodies == frame + 1, "Default editor visibility or body lifetime is wrong.");
                    canvas.Close();
                    ExpectNodes(first.NodePosition(2)[1] == 20, "Alignment was lost before document sync.");
                    ImGui::EndChild();
                }
                ExpectNodes(ImGui::GetStyle().WindowPadding.x == padding.x,"Node zoom leaked into ImGui style.");
                first.SelectNode(1);
                first.SetPanning({30,20});
                ExpectNodes(first.ZoomAt(1,2,{100,100}) == 2,"Shared zoom failed.");
                const auto pan = first.Panning();
                ExpectNodes(std::abs(pan[0]+40)<.001f && std::abs(pan[1]+60)<.001f,"Cursor anchored zoom moved its logical point.");
                {
                    UI::NodeEditorSession nested(second);
                    ImGui::BeginChild("second canvas",{550,300});
                    UI::NodeEditorCanvas canvas(second,1.5f);
                    second.SetNodePosition(1,{70,20});
                    DrawNode(second);
                    canvas.Close();
                    ImGui::EndChild();
                    ExpectNodes(first.NativeContext() != second.NativeContext(),"Editors shared their native context.");
                    ExpectNodes(second.SelectedNodes().empty(),"Selection leaked into another node editor.");
                }
                ExpectNodes(ImNodes::GetCurrentContext() == first.NativeContext(),"Nested editor did not restore its previous context.");
                ExpectNodes(first.NodeSelected(1),"Another editor changed the first selection.");
                ExpectNodes(first.Panning() == pan,"Another editor changed the first view.");
            }
            ExpectNodes(ImNodes::GetCurrentContext() == previous,"Session leaked the current context.");
            ExpectNodes(ImGui::GetStyle().WindowPadding.x == padding.x,"Canvas did not restore style.");
            ImGui::End();
            ImGui::Render();
        }
    }
    CheckNodeUtilities(io);
    CheckSharedPreviewCamera(io);
    ImGui::DestroyContext();
    std::cout << "PASS: shared preview right drag, middle drag, wheel zoom and focus\n";
    std::cout << "PASS: shared ImNodes wrapper context/selection/view isolation, nested restoration and cursor anchored zoom\n";
}
}
