

// 固定ボタン・実Details入力・Component popup・Source payload・Asset文書を通す統合確認。
void DetailsPinIntegration() {
    Fixture f;
    // 実Editorと同じ生成Reflection登録を適用し、Camera等の解除callbackを使用する。
    f.session.GetReflectionRegistration().RegisterInspector(f.types);
    assert(f.types.Find("Camera")->remove);
    auto* level = f.session.GetLevel();
    const auto a = Id(level->CreateEntity("Entity A"));
    const auto b = Id(level->CreateEntity("Entity B"));
    const auto c = Id(level->CreateEntity("Entity C"));
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/EditorTests/InspectorPin") / *uuid;
    const auto assetRoot = root / "Assets", sourceRoot = root / "Source";
    std::filesystem::create_directories(assetRoot);
    std::filesystem::create_directories(sourceRoot);
    const auto assetA = assetRoot / "A.nxmattemplate", assetB = assetRoot / "B.nxmattemplate";
    const auto sourceFile = sourceRoot / "PinLight.cpp";
    const std::string originalA = R"({"version":1,"name":"Asset A","material":{}})";
    const std::string originalB = R"({"version":1,"name":"Asset B","material":{}})";
    { std::ofstream file(assetA, std::ios::binary); file << originalA; }
    { std::ofstream file(assetB, std::ios::binary); file << originalB; }
    { std::ofstream file(sourceFile); file << "// Inspector pin test fixture"; }
    auto sourceType = *f.types.Find("DirectionalLight");
    sourceType.id = "PinSourceLight";
    sourceType.sourceFiles = {AssetCatalog::Utf8(sourceFile)};
    assert(f.types.Register(std::move(sourceType)));
    AssetCatalog assets(assetRoot), sources(sourceRoot);
    ContentBrowserServices service;
    service.AddRoot("Content", "Content", "folder", assets);
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    EditorCommandRegistry commands;
    PropertyCategoryRegistry categories;
    RegisterPropertyPages(categories);
    DetailsPanel panel(categories);
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands,
        f.edits, nullptr, &sources, nullptr, &assets};
    context.browser = &service;
    f.session.Select(a);
    const auto readName = [&](PersistentId id) {
        return std::get<std::string>(*f.properties.Read({id, "Name", "name"}));
    };

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1000, 850};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int atlasWidth, atlasHeight;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle();
    const auto sourcePath = AssetCatalog::Utf8(sourceFile);
    const auto frame = [&](bool dragging = false, bool down = false, ImVec2 pos = {-10, -10}) {
        io.AddMousePosEvent(pos.x, pos.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({560, 800});
        ImGui::Begin("Pinned Details Test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        if (dragging && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            ImGui::SetDragDropPayload("NEXUS_SOURCE_PATH", sourcePath.c_str(), sourcePath.size() + 1);
            ImGui::TextUnformatted("PinLight.cpp");
            ImGui::EndDragDropSource();
        }
        panel.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    frame(); frame();
    auto* window = ImGui::FindWindowByName("Pinned Details Test");
    assert(window);
    const auto entitySeed = [&](PersistentId id) {
        const auto key = std::to_string(id.high) + ":" + std::to_string(id.low);
        return ImHashStr(key.c_str(), 0, window->ID);
    };
    const auto activate = [&](ImGuiWindow* target, ImGuiID id) {
        ImGui::FocusWindow(target);
        ImGui::ActivateItemByID(id);
        frame(); frame();
    };
    const auto togglePin = [&] { activate(window, ImHashStr("###PinDetails", 0, window->ID)); };
    const auto replaceActive = [&](const char* value) {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_A, true);
        frame();
        io.AddKeyEvent(ImGuiKey_A, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        io.AddInputCharactersUTF8(value);
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frame();
    };
    const auto entityNameTable = [&](PersistentId id) {
        const auto seed = ImHashStr("name", 0, ImHashStr("Name", 0, entitySeed(id)));
        return ImGui::GetCurrentContext()->Tables.GetByKey(ImHashStr("##PropertyRow", 0, seed));
    };
    const auto editEntityName = [&](PersistentId primary, const char* value) {
        const auto* table = entityNameTable(primary);
        assert(table && table->RowPosY2 > table->RowPosY1);
        const ImVec2 pos{table->Columns[1].WorkMinX + ImGui::GetFontSize() * .5f,
            (table->RowPosY1 + table->RowPosY2) * .5f};
        frame(false, false, pos);
        frame(false, true, pos);
        frame(false, false, pos);
        assert(ImGui::GetIO().WantTextInput || ImGui::GetCurrentContext()->ActiveId != 0);
        replaceActive(value);
        f.properties.Commit();
    };

    // Entity Aを固定した後、OutlinerのBとContent Browser Bを実際に選択してもAへのReflection入力を維持。
    togglePin();
    f.session.Select(b);
    service.Select({assetB}, f.session.Selection().Revision());
    frame(); frame();
    const auto revision = f.session.Selection().Revision();
    editEntityName(a, "Pinned A edited");
    assert(readName(a) == "Pinned A edited" && readName(b) == "Entity B");
    assert(f.session.GetSelection() == b && f.session.Selection().Revision() == revision);
    assert(service.SelectionActive(revision) && service.Selected().back() == assetB);
    assert(f.properties.Undo() && readName(a) == "Entity A" && readName(b) == "Entity B");
    assert(f.properties.Redo() && readName(a) == "Pinned A edited");

    // 実Component Browserを開き、固定Aのみへ追加・解除。Undo/Redo後も固定の論理IDは有効。
    activate(window, ImHashStr("###AddComponentButton", 0, window->ID));
    ImGuiWindow* cards = nullptr;
    for (auto* candidate : ImGui::GetCurrentContext()->Windows) {
        if (candidate->Active && std::string_view(candidate->Name).find("ComponentCards") != std::string_view::npos) {
            cards = candidate;
        }
    }
    assert(cards);
    activate(cards, ImHashStr("##ComponentCard", 0, ImHashStr("Camera", 0, cards->ID)));
    assert(level->FindEntity(a).HasComponent<CameraComponent>() && !level->FindEntity(b).HasComponent<CameraComponent>());
    assert(f.session.GetSelection() == b && f.session.Selection().Revision() == revision);
    activate(window, ImHashStr("###RemoveComponentButton", 0, entitySeed(a)));
    auto& gui = *ImGui::GetCurrentContext();
    assert(gui.OpenPopupStack.Size > 0);
    assert(gui.OpenPopupStack.back().PopupId == ImHashStr("RemoveComponent", 0, entitySeed(a)));
    auto* removeWindow = gui.OpenPopupStack.back().Window;
    assert(removeWindow);
    const int firstEntry = 0;
    const auto removeSeed = ImHashData(&firstEntry, sizeof(firstEntry), ImHashStr("Camera", 0, removeWindow->ID));
    const auto removeEntry = ImHashStr("###RemoveEntry", 0, removeSeed);
    activate(removeWindow, removeEntry);
    assert(!level->FindEntity(a).HasComponent<CameraComponent>() && !level->FindEntity(b).HasComponent<CameraComponent>());
    assert(f.properties.Undo() && level->FindEntity(a).HasComponent<CameraComponent>());
    assert(f.properties.Redo() && !level->FindEntity(a).HasComponent<CameraComponent>());
    assert(f.session.GetSelection() == b && f.session.Selection().Revision() == revision);

    // 固定中も実Source Attachment itemを描いていることをナビゲーション矩形で確認し、payloadを配送する。
    frame(); frame();
    const auto dropId = ImHashStr("###SourceAttachment", 0, entitySeed(a));
    ImGui::FocusWindow(window);
    ImGui::SetFocusID(dropId, window);
    frame(); frame();
    const auto dropRect = ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]);
    assert(window->NavLastIds[ImGuiNavLayer_Main] == dropId && dropRect.Max.y > dropRect.Min.y);
    const ImVec2 dropPoint = dropRect.GetCenter();
    frame(false, false, dropPoint);
    frame(true, true, dropPoint);
    frame(true, true, dropPoint);
    frame(true, false, dropPoint);
    assert(level->FindEntity(a).HasComponent<DirectionalLightComponent>() && !level->FindEntity(b).HasComponent<DirectionalLightComponent>());
    assert(f.session.GetSelection() == b);
    assert(f.properties.Undo() && !level->FindEntity(a).HasComponent<DirectionalLightComponent>());
    assert(f.properties.Redo() && level->FindEntity(a).HasComponent<DirectionalLightComponent>());

    // 複数Entityを固定した時も主選択Cと集合A/Cを保持し、Bを編集しない。
    togglePin();
    service.ClearSelection();
    f.session.Selection().Replace(std::vector<PersistentId>{a, c});
    frame(); frame();
    togglePin();
    f.session.Select(b);
    service.Select({assetB}, f.session.Selection().Revision());
    frame(); frame();
    editEntityName(c, "Pinned pair");
    assert(readName(a) == "Pinned pair" && readName(c) == "Pinned pair" && readName(b) == "Entity B");
    assert(f.properties.Undo() && readName(a) == "Pinned A edited" && readName(c) == "Entity C");
    assert(f.properties.Redo() && readName(a) == "Pinned pair" && readName(c) == "Pinned pair");
    assert(level->DestroyEntity(level->FindEntity(a)));
    frame(); frame();
    // 固定集合の一部が消えたら全解除し、最新Asset Bを描画する。
    assert(service.Selected().back() == assetB && service.materialDocuments.contains(assetB));

    // Asset Aの文書を固定し、Bを別に選択した後も実Name input/Saveの書込み先はA。
    service.Select({assetA}, f.session.Selection().Revision());
    frame(); frame();
    togglePin();
    service.Select({assetB}, f.session.Selection().Revision());
    frame(); frame();
    const auto assetSeed = ImHashStr(AssetCatalog::Utf8(assetA).c_str(), 0, window->ID);
    activate(window, ImHashStr("Name", 0, assetSeed));
    replaceActive("Pinned Asset A edited");
    activate(window, ImHashStr("Save Template", 0, assetSeed));
    const auto readBytes = [](const auto& file) {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    assert(readBytes(assetA).find("Pinned Asset A edited") != std::string::npos);
    assert(readBytes(assetB) == originalB && service.Selected().back() == assetB);
    const auto moved = assetRoot / "MovedA.nxmattemplate";
    assert(assets.Rename(assetA, moved));
    frame(); frame();
    // 移動した旧pathは自動解除。最新のBを再び固定・解除できる。
    togglePin();
    togglePin();

    InspectorPinState state;
    f.session.Select(c);
    service.ClearSelection();
    assert(state.Capture(context, false) && state.Validate(context));
    assert(f.session.StartPlay());
    assert(!state.Validate(context) && state.Kind() == InspectorPinKind::None);
    f.session.StopPlay();
    assert(state.Capture(context, false));
    assert(f.session.Create());
    assert(!state.Validate(context) && state.Kind() == InspectorPinKind::None);
    ImGui::DestroyContext();
    std::cout << "PASS: Details entity/asset pin with actual Name input, Add/Remove, Source drop, multi-selection, Undo/Redo, asset save and invalidation.\n";
}
