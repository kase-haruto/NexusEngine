void ViewportInteractionTests() {
    Fixture f;
    auto* level = f.session.GetLevel();
    auto first = level->CreateEntity("Left camera");
    auto second = level->CreateEntity("Right camera");
    first.GetComponent<TransformComponent>()->translation = {-3, 2, 10};
    second.GetComponent<TransformComponent>()->translation = {3, 2, 10};
    first.AddComponent<CameraComponent>()->primary = false;
    second.AddComponent<CameraComponent>()->primary = false;
    const auto firstId = Id(first), secondId = Id(second);
    assert(level->Update(0));
    RenderScene render;
    ViewportTools tools(f.session, f.properties);
    tools.SetGizmoVisible(false);
    tools.Prepare(render, 1.25f);
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(1);
    ImVec2 origin;
    const auto frame = [&](ImVec2 mouse, bool right, bool left = false, bool blocked = false) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, right);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, left);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({650, 500});
        ImGui::Begin("Viewport interaction test");
        origin = ImGui::GetCursorScreenPos();
        ImGui::Image(static_cast<ImTextureID>(1), {500, 400});
        tools.DrawOverlay(origin.x, origin.y, 500, 400, blocked);
        ImGui::End();
        ImGui::Render();
    };
    frame({-100, -100}, false);
    frame({-100, -100}, false);
    const auto project = [&](Entity entity) {
        const auto& m = render.camera->viewProjectionMatrix;
        const auto& world = entity.GetComponent<TransformComponent>()->worldMatrix;
        const float x = world.At(3, 0), y = world.At(3, 1), z = world.At(3, 2);
        const float cw = x * m.At(0, 3) + y * m.At(1, 3) + z * m.At(2, 3) + m.At(3, 3);
        return ImVec2{(x * m.At(0, 0) + y * m.At(1, 0) + z * m.At(2, 0) + m.At(3, 0)) / cw * .5f + .5f,
            .5f - (x * m.At(0, 1) + y * m.At(1, 1) + z * m.At(2, 1) + m.At(3, 1)) / cw * .5f};
    };
    const auto left = project(first), right = project(second);
    const auto revision = f.session.Selection().Revision();
    assert(tools.HitTest(left.x, left.y) == firstId);
    assert(f.session.Selection().Revision() == revision);
    assert(tools.Pick(left.x, left.y, false));
    assert(tools.Pick(right.x, right.y, false, true));
    assert(tools.Pick(left.x, left.y, false, true));
    assert(f.session.Selection().All().size() == 2);
    assert(tools.SelectRectangle(0, 0, 1, 1, false, true));
    assert(f.session.Selection().All().empty());
    assert(tools.SelectRectangle(0, 0, 1, 1));
    assert(f.session.Selection().Contains(firstId) && f.session.Selection().Contains(secondId));

    const ImVec2 middle{origin.x + 250, origin.y + 200};
    frame(middle, false);
    frame(middle, true);
    assert(!tools.TakeContextClick());
    frame(middle, false);
    assert(tools.TakeContextClick());
    frame(middle, true);
    const ImVec2 dragged{middle.x + 40, middle.y + 10};
    frame(dragged, true);
    frame(dragged, false);
    assert(!tools.TakeContextClick());
    frame(middle, true, false, true);
    frame(middle, false);
    assert(!tools.TakeContextClick());

    const ImVec2 start{origin.x + 10, origin.y + 10};
    const ImVec2 end{origin.x + 490, origin.y + 390};
    frame(start, false, false);
    frame(start, false, true);
    frame(end, false, true);
    frame(end, false, false);
    assert(f.session.Selection().Contains(firstId) && f.session.Selection().Contains(secondId));
    ImGui::DestroyContext();
    std::cout << "PASS: pure hit query, Shift-add, rectangle replace/toggle, RMB click/drag separation and overlay blocking.\n";
}
void OutlinerRowScopeTests() {
    Fixture f;
    assert(f.session.GetLevel()->CreateEntity("First row").IsAlive());
    assert(f.session.GetLevel()->CreateEntity("Second row").IsAlive());
    OutlinerPanel panel;
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    PropertyDrawerRegistry drawers;
    EditorCommandRegistry commands;
    const EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    for (int frame = 0; frame < 3; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({500, 400});
        ImGui::Begin("Outliner row scope test");
        panel.Draw(context);
        assert(ImGui::GetCurrentWindow()->IDStack.Size == 1);
        ImGui::End();
        ImGui::Render();
    }
    ImGui::DestroyContext();
    std::cout << "PASS: Outliner multi-row ID scopes remain balanced across Name and Type columns.\n";
}
