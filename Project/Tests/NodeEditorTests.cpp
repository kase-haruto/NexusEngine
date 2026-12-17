#include "Editor/Gui/Nodes/NodeEditor.h"
#include "Graphics/Material/MaterialGraphDefaults.h"
#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "ThirdParty/imnodes/imnodes.h"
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
    CheckSharedPreviewCamera(io);
    ImGui::DestroyContext();
    std::cout << "PASS: shared preview right drag, middle drag, wheel zoom and focus\n";
    std::cout << "PASS: shared ImNodes wrapper context/selection/view isolation, nested restoration and cursor anchored zoom\n";
}
}
