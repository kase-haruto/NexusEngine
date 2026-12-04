void BoolWidgetInteraction() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {500, 300};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    bool value = false, enabled = true;
    ImVec2 origin;
    const auto frame = [&](ImVec2 mouse, bool down) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({400, 200});
        ImGui::Begin("Toggle test");
        origin = ImGui::GetCursorScreenPos();
        UI::ItemOptions options;
        options.id = UI::ItemId::FromString("toggle");
        options.size.x = 180;
        options.enabled = enabled;
        const auto result = UI::PropertyBool(options, value);
        ImGui::End();
        ImGui::Render();
        return result;
    };
    frame({-100, -100}, false);
    frame({-100, -100}, false);
    const ImVec2 mouse{origin.x + 80, origin.y + ImGui::GetFrameHeight() * .5f};
    frame(mouse, false);
    assert(UI::HasStatus(frame(mouse, true).status, UI::ItemStatus::Activated));
    const auto toggled = frame(mouse, false);
    assert(value && toggled.Changed() && toggled.EditFinished());
    enabled = false;
    frame(mouse, true);
    assert(!frame(mouse, false).Changed() && value);
    ImGui::DestroyContext();
}

void PropertyWidgetPreview() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {760, 670};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    io.Fonts->AddFontFromFileTTF("C:/Windows/Fonts/segoeui.ttf", 18);
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle();
    for (int frame = 0; frame < 2; ++frame) {
        ImGui::NewFrame();
        for (int panel = 0; panel < 2; ++panel) {
            ImGui::SetNextWindowPos({panel == 0 ? 8.f : 432.f, 8});
            ImGui::SetNextWindowSize({panel == 0 ? 410.f : 320.f, 654});
            ImGui::Begin(panel == 0 ? "Details / Wide" : "Details / Narrow", nullptr,
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8, 5});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8, 8});
            ImGui::TextUnformatted("Transform");
            ImGui::Separator();
            UI::ItemOptions options;
            const auto prepare = [&](const char* label) {
                ImGui::TextUnformatted(label);
                options.id = UI::ItemId::FromString(label);
                options.size.x = ImGui::GetContentRegionAvail().x;
            };
            std::array<float, 3> position{12.5f, 2, -4.25f};
            prepare("Position");
            UI::PropertyVector(options, position);
            std::array<float, 3> rotation{0, 45, 0};
            prepare("Rotation");
            UI::PropertyVector(options, rotation, .25f);
            std::array<float, 3> scale{1, 1, 1};
            prepare("Scale");
            UI::PropertyVector(options, scale);
            ImGui::Separator();
            prepare("Visible");
            bool visible = true;
            UI::PropertyBool(options, visible);
            prepare("Cast shadows");
            bool shadows = false;
            UI::PropertyBool(options, shadows);
            prepare("Intensity");
            float intensity = 1.25f;
            UI::PropertyFloat(options, intensity);
            prepare("Tint / RGBA");
            std::array<float, 4> color{.95f, .49f, .18f, 1};
            UI::PropertyColor(options, color);
            prepare("Name");
            std::string name = "Directional Light";
            UI::PropertyText(options, name);
            ImGui::PopStyleVar(2);
            ImGui::End();
        }
        ImGui::Render();
    }
    // 実際のWidgetのDrawDataを保存し、GPUなしでも横幅別の見た目を確認できるようにする。
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    std::ofstream file("Generated/PropertyWidgetPreview.bin", std::ios::binary);
    const auto write = [&](const auto& value) {
        file.write(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    const auto* data = ImGui::GetDrawData();
    const uint32_t header[]{760, 670, static_cast<uint32_t>(width), static_cast<uint32_t>(height), static_cast<uint32_t>(data->CmdListsCount)};
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    file.write(reinterpret_cast<const char*>(pixels), static_cast<std::streamsize>(width) * height * 4);
    static_assert(sizeof(ImDrawVert) == 20 && sizeof(ImDrawIdx) == 2);
    for (const auto* list : data->CmdLists) {
        write(list->VtxBuffer.Size);
        write(list->IdxBuffer.Size);
        write(list->CmdBuffer.Size);
        file.write(reinterpret_cast<const char*>(list->VtxBuffer.Data), static_cast<std::streamsize>(list->VtxBuffer.Size) * sizeof(ImDrawVert));
        file.write(reinterpret_cast<const char*>(list->IdxBuffer.Data), static_cast<std::streamsize>(list->IdxBuffer.Size) * sizeof(ImDrawIdx));
        for (const auto& command : list->CmdBuffer) {
            write(command.ClipRect);
            write(command.IdxOffset);
            write(command.VtxOffset);
            const uint32_t elements = command.UserCallback ? 0 : command.ElemCount;
            write(elements);
        }
    }
    ImGui::DestroyContext();
    std::cout << "PASS: custom bool interaction, responsive axis drag lifecycle and Widget preview.\n";
}
