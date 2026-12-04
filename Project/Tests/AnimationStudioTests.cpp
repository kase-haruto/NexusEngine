#include "Editor/Services/AnimationStudioDocument.h"
#include "Editor/Services/CurveEditDocument.h"
#include "Editor/Services/AnimationCurvePreview.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Rendering/RenderSceneExtractor.h"
#include "Runtime/Gameplay/GameComponentAccess.h"
#include "Runtime/Reflection/TypeRegistry.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Core/EditorWorkspace.h"
#include "Editor/Gui/Panels/AnimationStudioPanel.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace NexusEngine::Tests {
namespace {
void StudioExpect(bool result, const char* message) {
    if(!result) {
        throw std::runtime_error(message);
    }
}
template<class T> void StudioCheck(const Result<T>& result) {
    if(!result) {
        throw std::runtime_error(result.error().GetMessageText());
    }
}
}
void RunAnimationStudioTests() {

    const auto project = std::filesystem::absolute("Generated/AnimationStudioTests");
    const auto assets = project/"Assets";
    std::filesystem::create_directories(assets);
    AnimationStudioDocument document;
    document.Initialize(assets);
    document.New(0);
    document.reference = "Animations/Move.nxanim";
    auto& clip = std::get<AnimationClipDocument>(document.value);
    AnimationTrack track;
    track.keys = {{0,{0,0,0},{},{}},{1,{10,0,0},{},{}}};
    clip.tracks.push_back(track);
    clip.events.push_back({.25f, "Footstep", ""});
    const auto before = document.value;
    clip.tracks[0].keys[1].value[0] = 20;
    document.Changed(before,false);
    document.Undo();
    StudioExpect(std::get<AnimationClipDocument>(document.value).tracks[0].keys[1].value[0] == 10,"Asset Undo failed.");
    document.Redo();

    StudioCheck(document.Save());
    StudioExpect(!document.dirty,"Asset Save did not clear dirty state.");
    StudioCheck(document.Open(assets/"Animations/Move.nxanim"));
    StudioExpect(std::get<AnimationClipDocument>(document.value).tracks[0].keys[1].value[0] == 20,"Asset open failed.");

    // モードとファイル間で、未保存内容とアセットごとのUndo履歴を維持する。
    const auto savedClip = document.value;
    std::get<AnimationClipDocument>(document.value).duration = 2;
    document.Changed(savedClip, false);
    document.New(2);
    const auto timelinePath = assets / document.reference;
    StudioExpect(document.HasUnsaved() && document.RestoreMode(0), "Clip draft was lost during mode switch.");
    StudioExpect(std::get<AnimationClipDocument>(document.value).duration == 2, "Clip draft was reloaded from disk.");
    document.Undo();
    StudioExpect(std::get<AnimationClipDocument>(document.value).duration == 1, "Clip undo history was lost.");
    StudioCheck(document.SwitchTo(timelinePath));
    StudioExpect(document.value.index() == 2 && document.dirty, "Unsaved Timeline could not be reopened.");
    StudioCheck(document.SaveAll());
    StudioExpect(!document.HasUnsaved(), "Save All left an unsaved draft.");
    StudioExpect(document.RestoreMode(0), "Could not restore Clip after Save All.");
    StudioExpect(!document.SaveAs("Animations/Move.nxanim"), "Save As accepted an existing asset.");

    KeyframeAnimationComponent scripted;
    scripted.controllerAsset = "Animations/Actor.nxcontroller";
    AnimatorDocument definition;
    definition.states = {AnimatorState{}};
    StudioCheck(scripted.PlayState(definition, "Idle"));
    StudioExpect(scripted.controller.State() == "Idle" && !scripted.directPlayback, "Explicit state selection failed.");
    StudioExpect(!scripted.PlayState(definition, "Missing"), "Unknown state was accepted.");
    scripted.PlayClip("Animations/Move.nxanim");
    scripted.playbackSpeed = -2;
    StudioCheck(scripted.SeekNormalized(.25f, 2));
    StudioExpect(scripted.directPlayback && scripted.elapsed == .75f, "Reverse normalized seek failed.");
    scripted.Pause();
    StudioExpect(scripted.IsPaused(), "Pause did not preserve paused state.");
    scripted.Stop();
    StudioExpect(!scripted.IsPaused(), "Stop retained paused state.");

    EditorSession session;
    StudioCheck(session.Create());
    StudioCheck(session.SetResourceRoot(project));
    auto entity = session.GetLevel()->CreateEntity("Actor");
    StudioExpect(entity.AddComponent<PrimitiveRenderComponent>() != nullptr,"Cannot create preview actor.");
    const auto id = entity.GetComponent<PersistentIdComponent>()->value;
    entity.GetComponent<TransformComponent>()->translation.x = 7;
    session.Select(id);
    document.preview = true;
    document.time = .5f;

    StudioCheck(document.Preview(session,0));
    StudioExpect(document.PreviewLevel() != nullptr,"Preview World was not created.");
    StudioExpect(document.PreviewLevel()->FindEntity(document.PreviewTarget()).GetComponent<TransformComponent>()->translation.x == 10,"Preview did not sample draft.");
    StudioExpect(session.GetLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 7,"Preview changed the editing World.");
    // 選択し直して編集用Entityを変更しても、独立した1体の再生を継続する。
    auto* previewLevel = document.PreviewLevel();
    const auto previewId = document.PreviewTarget();
    StudioExpect(previewLevel->GetScene()->GetEntityCount() == 1 && session.GetPreviewLevel() == session.GetLevel() &&
        !session.HasAnimationPreview(), "Studio preview took over the editable scene.");
    session.Select({});
    StudioExpect(session.SetTransform(id, {9, 0, 0}, Quaternion::Identity(), Vector3::One()), "Scene transform edit failed.");
    StudioCheck(document.Preview(session, 0));
    StudioExpect(document.PreviewLevel() == previewLevel && document.PreviewTarget() == previewId &&
        session.GetLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 9,
        "Scene editing interrupted the preview or failed to persist.");
    StudioExpect(session.SetTransform(id, {7, 0, 0}, Quaternion::Identity(), Vector3::One()), "Scene transform reset failed.");
    session.Select(id);
    document.StopPreview(session);
    StudioExpect(!document.PreviewLevel() && session.GetLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 7,"Preview cleanup failed.");

    const auto sceneCount = session.GetLevel()->GetScene()->GetEntityCount();
    session.Select({});
    document.previewMesh = "Models/Preview.gltf";
    document.preview = true;
    StudioCheck(document.Preview(session, 0));
    auto* meshPreview = document.PreviewLevel();
    RenderScene previewSnapshot;
    StudioCheck(RenderSceneExtractor{}.ExtractInto(*meshPreview->GetScene(), 16.0f / 9, previewSnapshot, true));
    document.PreparePreviewCamera(*meshPreview, previewSnapshot);
    StudioExpect(previewSnapshot.camera.has_value() && previewSnapshot.primitives.size() == 1 &&
        previewSnapshot.primitives.front().meshAsset == document.previewMesh, "Standalone preview mesh or camera missing.");
    document.previewGrid = false;
    document.PreparePreviewCamera(*meshPreview, previewSnapshot);
    StudioExpect(previewSnapshot.grid.enabled && previewSnapshot.grid.previewFloor &&
        !previewSnapshot.grid.showFloorLines && previewSnapshot.grid.IsValid(),
        "Turning off preview grid lines removed the preview floor.");
    document.previewGrid = true;
    StudioExpect(session.GetLevel()->GetScene()->GetEntityCount() == sceneCount, "Preview mesh was added to the editing scene.");
    document.StopPreview(session);
    document.previewMesh.clear();
    session.Select(id);

    StudioCheck(document.Attach(session));
    StudioCheck(session.UpdatePreview(0));
    StudioExpect(session.GetLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 7,"Attached clip overwrote saved edit values.");

    StudioExpect(session.StartPlay(),"PIE failed to start.");
    StudioCheck(session.UpdatePreview(.5f));
    StudioExpect(session.GetPlayLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 10,"PIE did not evaluate authored clip.");
    // Managed購読の境界を通り、対象Entityの通知が評価順で見えることを確認する。
    auto& playLevel = *session.GetPlayLevel();
    const auto actorId = playLevel.FindEntity(id).GetId();
    const std::string type = "SkeletalAnimation", operation = "Notifies";
    NexusComponentRequestV1 header{};
    header.operation = NEXUS_COMPONENT_ANIMATION_READ;
    header.typeLength = static_cast<uint32_t>(type.size());
    header.propertyLength = static_cast<uint32_t>(operation.size());
    std::vector<uint8_t> request(sizeof(header) + type.size() + operation.size());
    std::memcpy(request.data(), &header, sizeof(header));
    std::memcpy(request.data() + sizeof(header), type.data(), type.size());
    std::memcpy(request.data() + sizeof(header) + type.size(), operation.data(), operation.size());
    TypeRegistry types;
    RegisterSceneTypes(types);
    playLevel.GetReflectionRegistration().RegisterInspector(types);
    std::array<uint8_t, 128> response{};
    uint32_t responseSize = 0;
    const auto status = InvokeGameComponent(playLevel, types, 1, {1, actorId.index, actorId.generation},
        {request.data(), static_cast<uint32_t>(request.size())}, response.data(), static_cast<uint32_t>(response.size()), &responseSize);
    StudioExpect(status == NEXUS_GAME_OK && responseSize == 28 &&
        std::memcmp(response.data() + 20, "Footstep", 8) == 0, "Animation Notify bridge lost the event.");
    session.StopPlay();

    CurveEditDocument curve;
    curve.Initialize(assets);
    curve.New();
    StudioCheck(curve.Save("Curves/Speed.curve"));
    document.previewSpeedCurve = "Curves/Speed.curve";
    ConnectAnimationCurvePreview(curve, document, session);
    curve.changed = [&](const auto& reference, auto snapshot) {
        if(document.PreviewLevel() != nullptr && snapshot) {
            StudioCheck(document.PreviewLevel()->Animations().Curves().Override(reference, *snapshot));
        }
    };
    document.preview = true;
    document.time = .5f;
    StudioCheck(document.Preview(session, 0));
    StudioExpect(curve.preview.input().has_value(), "Curve preview context did not connect");
    StudioCheck(curve.SetKeys({{0, .5}, {1, .5}}));
    curve.EndEdit();
    StudioCheck(document.Preview(session, 0));
    StudioExpect(document.PreviewLevel()->FindEntity(document.PreviewTarget()).GetComponent<TransformComponent>()->translation.x == 5,
        "Unsaved speed curve did not reevaluate paused preview");
    StudioExpect(session.GetLevel()->FindEntity(id).GetComponent<TransformComponent>()->translation.x == 7,
        "Curve draft modified edit World");
    StudioExpect(LoadFloatCurve(assets / "Curves/Speed.curve")->Evaluate(.5) == 1,
        "Curve draft overwrote saved asset");
    StudioExpect(curve.Undo(), "Curve preview undo failed");
    StudioCheck(document.Preview(session, 0));
    StudioExpect(document.PreviewLevel()->FindEntity(document.PreviewTarget()).GetComponent<TransformComponent>()->translation.x == 10,
        "Curve undo did not restore preview");
    curve.preview.seek(.25);
    StudioCheck(document.Preview(session, 0));
    StudioExpect(document.PreviewLevel()->FindEntity(document.PreviewTarget()).GetComponent<TransformComponent>()->translation.x == 5,
        "Curve context seek failed");
    document.StopPreview(session);
    StudioExpect(!curve.preview.input(), "Curve preview context retained a closed World");

    ImGui::CreateContext();
    ImGui::GetIO().DisplaySize = {1600,1000};
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().DeltaTime = 1.0f/60;
    unsigned char* pixels = nullptr;
    int width = 0,height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    ImGui::GetIO().Fonts->SetTexID(1);
    {
        class PreviewTextures final : public UI::ITextureProvider {
        public:
            std::optional<UI::ResolvedTexture> Resolve(UI::TextureHandle) const noexcept override {
                return UI::ResolvedTexture{12, 640, 360};
            }
        } textures;
        ViewportSession viewport;
        StudioExpect(viewport.AttachLocalPreview(textures, {1}, [](uint32_t, uint32_t) { return true; }),
            "Could not attach test preview texture.");
        viewport.SetCameraPreviewTexture({2});
        viewport.SetStudioPreviewRendering(true);
        PropertyEditService properties(types);
        PropertyDrawerRegistry drawers;
        LocalizationService text;
        EditorCommandRegistry commands;
        SceneEditService sceneEdits(session, properties);
        EditorContext context{session, session.Selection(), properties, types, drawers, text, commands, sceneEdits};
        context.viewport = &viewport;
        AnimationStudioPanel panel(document);
        document.preview = true;
        float testWidth = 940;
        float testHeight = 260;
        const auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({testWidth, testHeight});
            ImGui::Begin("StudioLayoutTest", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            panel.Draw(context);
            ImGui::End();
            ImGui::Render();
        };
        frame();
        const auto child = [](std::string_view suffix) -> ImGuiWindow* {
            for(auto* window : ImGui::GetCurrentContext()->Windows) {
                const std::string_view name(window->Name);
                if(name.starts_with("StudioLayoutTest/") && name.find(suffix) != std::string_view::npos) {
                    return window;
                }
            }
            return nullptr;
        };
        const auto* left = child("/StudioPreview_");
        const auto* right = child("/StudioEditor_");
        const auto* canvas = child("/PreviewCanvas_");
        StudioExpect(left && right && canvas && left->Pos.x + left->Size.x <= right->Pos.x,
            "The Studio preview and editor are not side by side.");
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(canvas->Pos.x + 20, canvas->Pos.y + 20);
        frame();
        const float scroll = left->Scroll.y;
        const float distance = document.previewDistance;
        io.AddMouseWheelEvent(0, -1);
        frame();
        StudioExpect(document.previewDistance > distance && left->Scroll.y == scroll,
            "Preview wheel scrolled the editor or did not change the camera zoom.");
        const float yaw = document.previewYaw;
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frame();
        io.AddMousePosEvent(canvas->Pos.x + 60, canvas->Pos.y + 20);
        frame();
        StudioExpect(document.previewYaw != yaw && left->Scroll.y == scroll,
            "Preview drag scrolled the editor or did not rotate the camera.");
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frame();
        document.StopPreview(session);

        document.New(1);
        auto& controller = std::get<AnimatorDocument>(document.value);
        controller.parameters.push_back({"Speed", "Float", 1, std::array<float, 2>{110, 70}});
        StudioCheck(document.Save());
        const auto controllerPath = assets / document.reference;
        const auto loadedController = LoadAnimatorDocument(controllerPath);
        StudioExpect(loadedController && loadedController->parameters.size() == 1 &&
            loadedController->parameters.front().position == controller.parameters.front().position,
            "Parameter node position did not round-trip.");
        document.pendingOpen = assets / document.reference;
        frame();
        const auto* graph = child("/AnimatorCanvas_");
        StudioExpect(graph && graph->ScrollMax.y > 0 && !(right->Flags & ImGuiWindowFlags_NoScrollWithMouse),
            "Graph wheel isolation or wheel scrolling outside the canvas is missing.");
        io.AddMousePosEvent(graph->Pos.x + 20, graph->Pos.y + 20);
        frame();
        const float controllerScroll = right->Scroll.y;
        io.AddMouseWheelEvent(0, -1);
        frame();
        StudioExpect(right->Scroll.y == controllerScroll, "Controller wheel scrolled its parent.");
        StudioExpect(graph->Scroll.y == 0 && !document.dirty, "Controller zoom moved saved nodes or the canvas scroll position.");
        io.AddMousePosEvent(right->Pos.x + 16, right->Pos.y + 12);
        frame();
        io.AddMouseWheelEvent(0, -1);
        frame();
        StudioExpect(right->Scroll.y > controllerScroll, "The wheel did not scroll outside the Controller canvas.");
        testHeight = 500;
        frame();
        const auto count = std::get<AnimatorDocument>(document.value).states.size();
        io.AddMousePosEvent(graph->Pos.x + graph->Size.x - 55, graph->Pos.y + 65);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        frame();
        const auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        StudioExpect(!popups.empty() && popups.back().Window, "Right-click did not open the Controller context menu.");
        const auto popup = popups.back().Window;
        io.AddMousePosEvent(popup->Pos.x + popup->WindowPadding.x + 10, popup->Pos.y + popup->WindowPadding.y + 5);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        frame();
        StudioExpect(std::get<AnimatorDocument>(document.value).states.size() == count + 1,
            "The canvas context menu did not add a State.");
        // 狭い表示からDetailsを横に開き、同じStateのBlendグラフを描画する。
        auto& editedController = std::get<AnimatorDocument>(document.value);
        auto& selectedState = editedController.states.back();
        selectedState.blend = "2D";
        selectedState.motions = {{"Animations/Move.nxanim", 0, 0, 1}, {"Animations/Move.nxanim", 1, 1, 1}};
        editedController.parameters.push_back({"Direction", "Float", .5f});
        testWidth = 1420;
        frame();
        StudioExpect(child("/ControllerDetails_") != nullptr, "Wide Controller layout did not display Details.");
        AnimationControllerPlayer evaluator;
        evaluator.SetFloat("Speed", 1);
        evaluator.SetFloat("Direction", 1);
        const auto weights = evaluator.Weights(selectedState);
        StudioExpect(weights.size() == 2 && weights[1] == 1, "Editor blend evaluation did not match the 2D sample.");
        StudioExpect(document.RestoreMode(0), "Could not restore the clip after testing Controller input.");
    }
    {
        EditorWorkspace workspace(session);

        workspace.Initialize(project,{},std::filesystem::absolute("Project"));
        document.preview = true;
        StudioCheck(document.Preview(session, 0));
        RenderScene previewFrame;
        StudioCheck(RenderSceneExtractor{}.ExtractInto(*document.PreviewLevel()->GetScene(), 1, previewFrame, true));
        document.PreparePreviewCamera(*document.PreviewLevel(), previewFrame);
        StudioExpect(previewFrame.camera.has_value() && previewFrame.grid.previewFloor,
            "Standalone preview lost its camera or stage.");
        document.StopPreview(session);
        workspace.Panels().Open("AnimationStudio");
        workspace.Panels().Open("CurveEditor");
        for(int kind = 0; kind < 3; ++kind) {
            workspace.AnimationStudio().New(kind);
            for(int frame = 0; frame < 2; ++frame) {
                workspace.PrepareFrame();
                ImGui::NewFrame();

                workspace.Draw();
                ImGui::Render();
                StudioExpect(ImGui::GetDrawData()->TotalVtxCount > 0,"Studio panel produced no UI.");
            }
        }

        workspace.Shutdown();
    }
    ImGui::DestroyContext();
    std::cout << "PASS: Animation Studio, Curve panels, asset history, isolated unsaved speed preview, seek/disconnect and PIE\n";
}
}
