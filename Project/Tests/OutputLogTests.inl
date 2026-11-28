void OutputLogSearchAndCopy() {
    Fixture f;
    auto buffer = std::make_shared<BufferedLogBuffer>();
    const auto append = [&](LogLevel level, const char* category, const char* message) {
        buffer->Append({level, category, message, std::chrono::system_clock::now(), std::source_location::current()});
    };
    append(LogLevel::Error, "Compiler", "Player.cs(12,7): error CS1002\n詳細: セミコロンが必要です。\n##literal");
    append(LogLevel::Info, "Startup", "startup ready");
    OutputLogPanel panel(buffer);
    LocalizationService text;
    assert(text.Load(std::filesystem::absolute("Project/Resources/Editor/Localization")));
    text.SetLanguage("en");
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    EditorCommandRegistry commands;
    const EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1400, 1000};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    // OSのclipboardを変更せず、実ImGuiボタンの配送結果を検証する。
    std::string clipboard;
    auto& platform = ImGui::GetPlatformIO();
    platform.Platform_ClipboardUserData = &clipboard;
    platform.Platform_SetClipboardTextFn = [](ImGuiContext*, const char* value) {
        *static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData) = value;
    };
    platform.Platform_GetClipboardTextFn = [](ImGuiContext*) -> const char* {
        return static_cast<std::string*>(ImGui::GetPlatformIO().Platform_ClipboardUserData)->c_str();
    };
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({1200, 900});
        ImGui::Begin("Output Log Test");
        panel.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    const auto click = [&](const char* id) {
        auto* window = ImGui::FindWindowByName("Output Log Test");
        assert(window);
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(ImHashStr(id, 0, window->ID));
        frame();
        frame();
    };
    frame();
    frame();
    click("###copyAll");
    assert(clipboard.find("startup ready") != std::string::npos && clipboard.find("Player.cs") != std::string::npos);
    // Ctrl+Fで実際のSearchBarへfocusし、大文字入力で小文字のfile名を検索する。
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_F, true);
    frame();
    io.AddKeyEvent(ImGuiKey_F, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    io.AddInputCharactersUTF8("PLAYER.CS");
    frame();
    frame();
    click("###copyFiltered");
    assert(clipboard.find("Player.cs") != std::string::npos && clipboard.find("startup ready") == std::string::npos);
    assert(clipboard.find("セミコロン") != std::string::npos && clipboard.find("##literal") != std::string::npos);
    click("###copyAll");
    assert(clipboard.find("startup ready") != std::string::npos);
    click("###matchCase");
    click("###copyFiltered");
    assert(clipboard.empty());
    click("###matchCase");
    auto* window = ImGui::FindWindowByName("Output Log Test");
    assert(!window->DC.ChildWindows.empty());
    auto* records = window->DC.ChildWindows[0];
    const int row = 0;
    ImGui::ActivateItemByID(ImHashStr("##logRow", 0, ImHashData(&row, sizeof(row), records->ID)));
    frame();
    frame();
    click("###copySelected");
    assert(clipboard.find("Player.cs") != std::string::npos && clipboard.find("startup ready") == std::string::npos);
    const auto selected = clipboard;
    append(LogLevel::Info, "Startup", "new log while selected");
    frame();
    click("###copySelected");
    assert(clipboard == selected);
    click("###clearSearch");
    click("###copyFiltered");
    assert(clipboard.find("new log while selected") != std::string::npos);
    click("###clear");
    click("###copyFiltered");
    assert(clipboard.empty());
    ImGui::DestroyContext();
    std::cout << "PASS: Output Log Ctrl+F search, case toggle, multiline context, all/results/selection clipboard, stable selection and clear\n";
}
