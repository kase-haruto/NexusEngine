#include "Editor/Services/ContentBrowserState.h"
#include "Editor/Services/MaterialCustomHlslEdit.h"
#include "Editor/Services/ContentBrowserActions.h"
#include "Editor/Services/ContentFileTransaction.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include <thread>

void ContentBrowserServiceTests() {
    const auto root = std::filesystem::absolute("Generated/ContentBrowserTests") /
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(root / "Characters");
    std::filesystem::create_directories(root / "Destination");
    std::ofstream(root / "Dynamic.custom") << "custom";
    std::ofstream(root / "Player.png") << "texture fixture";
    std::ofstream(root / "Enemy.cs") << "class Enemy {}";
    AssetCatalog catalog(root);
    const auto initial = catalog.Snapshot(root);
    const auto scans = catalog.ScanCount();
    std::ofstream(root / "External.curve") << "external";
    // 旧TTLを超えても、外部追加を勝手に走査しない。
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    assert(catalog.Snapshot(root) == initial && catalog.ScanCount() == scans);
    // 128folderを超えた際のcache退役も、表示中の再走査を発生させない。
    for (int i = 0; i < 130; ++i) {
        const auto folder = root / ("Folder" + std::to_string(i));
        std::filesystem::create_directory(folder);
        catalog.Snapshot(folder);
    }
    const auto afterFolders = catalog.ScanCount();
    assert(catalog.Snapshot(root) == initial && catalog.ScanCount() == afterFolders);
    catalog.Refresh();
    const auto refreshed = catalog.Snapshot(root);
    assert(refreshed != initial);
    assert(std::ranges::any_of(*refreshed, [](const auto &entry) {
        return entry.name == "External.curve";
    }));
    assert(catalog.Types().Register({"Custom", "asset.custom", "custom_icon", {".custom"}}));
    assert(catalog.Types().Classify(root / "X.CUSTOM", false).icon == "custom_icon");
    const auto reclassified = catalog.Snapshot(root);
    const auto dynamicType = std::ranges::find(*reclassified, std::string("Dynamic.custom"), &AssetEntry::name);
    assert(dynamicType != reclassified->end() && dynamicType->typeKey == "asset.custom");
    assert(!catalog.Types().Register({"Custom", "asset.other", "other", {}}));
    const auto query = ContentSearchParser::Parse("type:Texture ext:.PNG path:Player");
    const auto texture = std::ranges::find(*refreshed, std::string("Player.png"), &AssetEntry::name);
    assert(texture != refreshed->end() && ContentSearchParser::Matches(query, *texture, catalog.Types()));
    assert(ContentSearchParser::Parse("size:>4MB").error.empty());
    assert(!ContentSearchParser::Parse(R"(type:"Texture)").error.empty());
    ContentBrowserState state;
    state.filters.insert("asset.texture");
    assert(state.Visible(*refreshed, catalog.Types()).size() == 1);
    state.filters.clear();
    const auto visible = state.Visible(*refreshed, catalog.Types());
    state.Select(visible, 0, false, false);
    state.Select(visible, 2, false, true);
    assert(state.selection.size() == 3);
    state.Select(visible, 1, true, false);
    assert(state.selection.size() == 2);
    state.history.Visit({0, root});
    state.history.Visit({0, root / "Characters"});
    assert(state.history.Back()->path == root && state.history.Forward()->path == root / "Characters");
    state.history.Back();
    state.history.Visit({1, root / "Destination"});
    assert(!state.history.CanForward());
    assert(ContentBrowserActions::CreateFolder(catalog, root, "New Folder"));
    assert(!ContentBrowserActions::CreateFolder(catalog, root, "../Escape"));
    EditorHistory history;
    auto revision = std::make_shared<size_t>(0);
    const auto id = catalog.StableReference(root / "Player.png");
    assert(id);
    const std::vector<std::filesystem::path> selection{root / "Player.png", root / "External.curve"};
    assert(ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Move, root / "Destination",
                                           history, revision));
    assert(!std::filesystem::exists(root / "Player.png"));
    const auto movedPath = ResolveAssetReference(root, *id);
    assert(movedPath && *movedPath == root / "Destination/Player.png");
    assert(history.Undo() && std::filesystem::exists(root / "Player.png"));
    assert(history.Redo() && std::filesystem::exists(root / "Destination/Player.png"));
    assert(history.Undo());
    assert(ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Duplicate, {}, history, revision));
    assert(std::filesystem::exists(root / "Player_Copy1.png"));
    const auto copyId = catalog.StableReference(root / "Player_Copy1.png");
    assert(copyId && *copyId != *id);
    assert(history.Undo() && !std::filesystem::exists(root / "Player_Copy1.png"));
    assert(history.Redo());
    const auto restoredCopyId = catalog.StableReference(root / "Player_Copy1.png");
    assert(restoredCopyId && *restoredCopyId == *copyId);
    // 別folderへの貼付けは元の名前を使い、UUIDを新規発行してUndo/Redoで維持する。
    assert(ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Duplicate, root / "Destination", history, revision));
    const auto pastedId = catalog.StableReference(root / "Destination/Player.png");
    assert(pastedId && *pastedId != *id);
    assert(history.Undo() && !std::filesystem::exists(root / "Destination/Player.png"));
    assert(history.Redo());
    const auto pastedAfterRedo = catalog.StableReference(root / "Destination/Player.png");
    assert(pastedAfterRedo && *pastedAfterRedo == *pastedId);
    assert(ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Duplicate, root / "Destination", history, revision));
    assert(std::filesystem::exists(root / "Destination/Player_Copy1.png"));
    assert(history.Undo());
    assert(history.Undo());
    assert(ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Archive, {}, history, revision));
    assert(!std::filesystem::exists(root / "Player.png"));
    assert(ResolveAssetReference(root, *id));
    assert(history.Undo() && std::filesystem::exists(root / "Player.png"));
    const std::vector<std::filesystem::path> source{root / "Enemy.cs"};
    assert(!ContentFileTransaction::Execute(catalog, source, ContentFileOperation::Archive, {}, history, revision));
    std::ofstream(root / "Destination/Player.png") << "do not replace";
    assert(!ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Move, root / "Destination",
                                            history, revision));
    assert(std::filesystem::exists(root / "External.curve"));
    std::ofstream(root / "Scene.gltf") << R"({"buffers":[{"uri":"Scene.bin"}]})";
    const std::vector<std::filesystem::path> model{root / "Scene.gltf"};
    assert(!ContentFileTransaction::Execute(catalog, model, ContentFileOperation::Move, root / "Destination", history,
                                            revision));
    assert(!ContentFileTransaction::Execute(catalog, model, ContentFileOperation::Duplicate, root / "Destination", history, revision));
    assert(ContentFileTransaction::Rename(catalog, root / "Scene.gltf", "SceneRenamed.gltf", history, revision));
    assert(history.Undo() && std::filesystem::exists(root / "Scene.gltf"));
    std::filesystem::create_directory(root / "Rollback");
    {
        std::ifstream locked(root / "External.curve");
        assert(locked);
        const auto result = ContentFileTransaction::Execute(catalog, selection, ContentFileOperation::Move,
                                                            root / "Rollback", history, revision);
        assert(!result);
        assert(std::filesystem::exists(root / "Player.png") && std::filesystem::exists(root / "External.curve"));
        assert(!std::filesystem::exists(root / "Rollback/Player.png"));
    }

    std::cout << "PASS: Content Browser no-polling cache, registry/search/history/multi-selection, safe folder "
                 "creation, UUID batch move/duplicate/archive and shared Undo/Redo.\n";
}

void CustomHlslPortEditorTests() {
    using nlohmann::json;
    auto legacy = json::parse(R"({"id":9,"type":"CustomHlsl","body":"return tint;","fallback":0,"aName":"tint","aType":"float3","a":7,"bName":"strength","bType":"float","b":8,"outputType":"float3"})");
    const auto saved = legacy;
    auto draft = UI::CustomHlslInputDraft(legacy);
    assert(draft.size() == 2 && !legacy.contains("customInputs"));
    assert(draft[0]["name"] == "tint" && draft[0]["type"] == "float3" && draft[0]["node"] == 7);
    assert(draft[1]["name"] == "strength" && draft[1]["node"] == 8);
    UI::CustomHlslCanvasPins canvas;
    const int a = canvas.Pin(9, 1), b = canvas.Pin(9, 2);
    assert(a != b && a >= UI::kCustomHlslFirstCanvasPin && canvas.Pin(10, 1) != a);
    std::swap(draft[0], draft[1]);
    draft[1]["name"] = "renamedTint";
    const auto port = UI::NextCustomHlslInputId(draft);
    assert(port == 3);
    draft.push_back({{"id",port},{"name","offset"},{"type","float2"}});
    // A connection change during the same edit frame must be reconciled by ID,
    // not by index or the renamed parameter string.
    legacy["a"] = 11;
    assert(UI::CommitCustomHlslInputDraft(legacy, draft));
    assert(!legacy.contains("a") && !legacy.contains("b") && !legacy.contains("aName") && !legacy.contains("bType"));
    assert(legacy["customInputs"][0]["id"] == 2 && legacy["customInputs"][0]["node"] == 8);
    assert(legacy["customInputs"][1]["id"] == 1 && legacy["customInputs"][1]["node"] == 11 &&
        legacy["customInputs"][1]["name"] == "renamedTint");
    assert(!legacy["customInputs"][2].contains("node"));
    assert(canvas.Pin(9, 1) == a && canvas.Pin(9, 2) == b);
    const auto after = json::parse(legacy.dump());
    assert(after == legacy);
    // A document snapshot undo/redo must keep input IDs, width and links.
    auto restored = saved;
    assert(!restored.contains("customInputs") && restored["a"] == 7);
    restored = after;
    assert(restored["customInputs"][1]["node"] == 11 && restored["customInputs"][0]["id"] == 2);
    auto copied = restored;
    UI::RewriteCustomHlslLinks(copied, [](int source) { return source == 11 ? 21 : 0; });
    assert(copied["customInputs"][1]["node"] == 21 && !copied["customInputs"][0].contains("node"));
    std::vector<int> links;
    UI::VisitCustomHlslLinks(copied, [&](const json& link) { links.push_back(link.get<int>()); });
    assert(links == std::vector<int>{21});
    auto remove = UI::CustomHlslInputDraft(restored);
    remove.erase(remove.begin());
    assert(UI::CommitCustomHlslInputDraft(restored, remove));
    assert(restored["customInputs"].size() == 2 && restored["customInputs"][0]["id"] == 1 &&
        restored["customInputs"][0]["node"] == 11);
    canvas.Prune({{9,1},{9,3}});
    assert(canvas.Pin(9,1) == a && canvas.Pin(9,2) != b);
    auto invalid = UI::CustomHlslInputDraft(restored);
    invalid.push_back(invalid.front());
    const auto before = restored;
    assert(!UI::CommitCustomHlslInputDraft(restored, invalid) && restored == before);
    // Legacy inline expression semantics remain float4 upon explicit port migration.
    auto expr = json::parse(R"({"type":"CustomHlsl","expression":"a+b","fallback":0,"a":4,"aName":"old","aType":"float2","outputType":"float2"})");
    auto exprDraft = UI::CustomHlslInputDraft(expr);
    assert(exprDraft[0]["name"] == "a" && exprDraft[0]["type"] == "float4");
    exprDraft.push_back({{"id",3},{"name","extra"},{"type","float"}});
    assert(UI::CommitCustomHlslInputDraft(expr, exprDraft) && expr["outputType"] == "float4" &&
        expr["customInputs"][0]["node"] == 4 && expr["expression"] == "a+b");
    assert(IsCustomHlslInputName("texel") && !IsCustomHlslInputName("uv") && !IsCustomHlslInputName("float4"));
    std::cout << "PASS: Custom HLSL editor input migration, reorder, same-frame edge reconciliation, snapshot undo/redo, clipboard and stable canvas IDs.\n";
}

void ContentBrowserIconTests() {
    CustomHlslPortEditorTests();
    ImGui::CreateContext();
    assert(UI::EditorIconDefinitions().size() >= 56);
    LocalizationService iconText;
    assert(iconText.Load("Project/Resources/Editor/Localization"));
    for(const auto* language : {"en", "ja"}) {
        iconText.SetLanguage(language);
        const auto label = iconText.Label("project.reloadCSharpShort", "button");
        assert(std::string_view(label.data(), static_cast<size_t>(ImGui::FindRenderedTextEnd(label.c_str()) - label.data())) == "C# ");
        // Four adjacent # characters gave the broken legacy label a stray # in its hash.
        assert(ImHashStr(label.c_str()) != ImHashStr("C####button"));
        assert(ImHashStr(label.c_str()) == ImHashStr("###button"));
        const auto cpp = iconText.Label("project.reloadCppShort", "button");
        assert(std::string_view(cpp.data(), static_cast<size_t>(ImGui::FindRenderedTextEnd(cpp.c_str()) - cpp.data())) == "C++");
        assert(ImHashStr(cpp.c_str()) == ImHashStr("###button"));
    }
    UI::SetEditorIcon("edit.undo", ImTextureRef{static_cast<ImTextureID>(123)});
    assert(UI::ResolveEditorIcon("back") && UI::ResolveEditorIcon("back")->GetTexID() == 123);
    UI::SetEditorIcon("back", ImTextureRef{static_cast<ImTextureID>(124)});
    assert(UI::ResolveEditorIcon("back")->GetTexID() == 124);
    UI::SetEditorIcon("asset.folder", ImTextureRef{static_cast<ImTextureID>(125)});
    UI::SetEditorIcon("folder", ImTextureRef{static_cast<ImTextureID>(126)});
    assert(UI::ResolveEditorIcon("folder")->GetTexID() == 125);
    // Build/reload glyph is shared between languages, never with runtime status.
    UI::SetEditorIcon("play.start", ImTextureRef{static_cast<ImTextureID>(130)});
    UI::SetEditorIcon("play.pause", ImTextureRef{static_cast<ImTextureID>(131)});
    UI::SetEditorIcon("project.reloadCpp", ImTextureRef{static_cast<ImTextureID>(133)});
    assert(UI::ResolveEditorIcon("runtime.play")->GetTexID() == 130);
    assert(UI::ResolveEditorIcon("runtime.pause")->GetTexID() == 131);
    assert(UI::ResolveEditorIcon("project.reloadCSharp")->GetTexID() == 133);
    assert(UI::ResolveEditorIcon("project.reloadCpp")->GetTexID() == 133);
    assert(!UI::ResolveEditorIcon("unplaced_icon"));
    UI::ClearEditorIcons();
    ImGui::DestroyContext();
}

void ContentBrowserViewIntegration() {
    wchar_t *previous = nullptr;
    size_t length = 0;
    _wdupenv_s(&previous, &length, L"LOCALAPPDATA");
    const auto root = std::filesystem::absolute("Generated/ContentBrowserViewTests") /
                      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(root / "Assets/Sub");
    std::ofstream(root / "Assets/Texture.png") << "fixture";
    std::ofstream(root / "Assets/Readme.txt") << "fixture";
    _wputenv_s(L"LOCALAPPDATA", (root / "User").c_str());
    EditorSettingsStore settings;
    settings.Load(root);
    ContentBrowserState preference;
    preference.view = ContentViewMode::List;
    preference.filters.insert("asset.texture");
    preference.hiddenTypes.insert("asset.csharp");
    preference.ToggleFavorite(root / "Assets/Sub");
    assert(preference.Save(&settings, "Persistence"));
    EditorSettingsStore reloaded;
    reloaded.Load(root);
    ContentBrowserState restored;
    restored.Load(&reloaded, "Persistence");
    assert(restored.filters == preference.filters && restored.hiddenTypes == preference.hiddenTypes &&
           restored.favorites == preference.favorites);
    Fixture fixture;
    AssetCatalog catalog(root / "Assets");
    ContentBrowserPanel browser(catalog, {}, nullptr, nullptr, &settings);
    LocalizationService text;
    assert(text.Load(std::filesystem::absolute("Project/Resources/Editor/Localization")));
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    EditorCommandRegistry commands;
    const EditorContext context{
        fixture.session, fixture.session.Selection(), fixture.properties, fixture.types, drawers, text, commands,
        fixture.edits};
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.DisplaySize = {1200, 800};
    io.DeltaTime = .1f;
    io.IniFilename = nullptr;
    unsigned char *pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1100, 700});
        ImGui::Begin("Content Browser View Test");
        browser.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    frame();
    frame();
    const auto activate = [&](const char *id) {
        auto *window = ImGui::FindWindowByName("Content Browser View Test");
        assert(window);
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(ImHashStr(id, 0, window->ID));
        frame();
        frame();
    };
    activate("view_grid");
    ContentBrowserState grid;
    grid.Load(&settings, AssetCatalog::Utf8(catalog.Root()));
    assert(grid.view == ContentViewMode::Grid);
    const auto scans = catalog.ScanCount();
    for (int i = 0; i < 100; ++i) {
        frame();
    }
    assert(catalog.ScanCount() == scans);
    activate("view_details");
    ContentBrowserState details;
    details.Load(&settings, AssetCatalog::Utf8(catalog.Root()));
    assert(details.view == ContentViewMode::Details);
    UI::ClearEditorIcons();
    ImGui::DestroyContext();
    _wputenv_s(L"LOCALAPPDATA", previous ? previous : L"");
    std::free(previous);
    std::cout << "PASS: Content Browser actual view buttons, grid/details rendering, preferences persistence and 100 "
                 "idle frames without directory scans.\n";
}

void ContentBrowserPrefabDropTest() {
    const auto id = CreateUuid();
    assert(id);
    const auto assets = std::filesystem::absolute("Generated/ContentBrowserPrefabDrop") / *id / "Assets";
    std::filesystem::create_directories(assets);
    Fixture fixture;
    const auto entity = Id(fixture.session.GetLevel()->CreateEntity("Test Prop"));
    const auto child = Id(fixture.session.GetLevel()->CreateEntity("Child Prop"));
    assert(fixture.edits.Reparent(child, entity));
    AssetCatalog catalog(assets);
    ContentBrowserPanel browser(catalog, {});
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    PropertyDrawerRegistry drawers;
    EditorCommandRegistry commands;
    const EditorContext context{fixture.session, fixture.session.Selection(), fixture.properties, fixture.types,
        drawers, text, commands, fixture.edits, nullptr, nullptr, nullptr, &catalog};

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1000, 700};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    const auto frame = [&](bool drag = false) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({20, 20});
        ImGui::SetNextWindowSize({840, 570});
        ImGui::Begin("Prefab drop test");
        if (drag && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern | ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            ImGui::SetDragDropPayload("NEXUS_ENTITY", &entity, sizeof(entity));
            ImGui::EndDragDropSource();
        }
        browser.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    frame();
    frame();
    const auto* host = ImGui::FindWindowByName("Prefab drop test");
    assert(host);
    const auto view = std::ranges::find_if(host->DC.ChildWindows, [](const auto* window) {
        return std::string_view(window->Name).find("/asset-list_") != std::string_view::npos;
    });
    assert(view != host->DC.ChildWindows.end());
    const auto listId = (*view)->ChildId;
    const auto [x, y] = (*view)->InnerClipRect.GetCenter();
    io.AddMousePosEvent(x, y);
    frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    frame(true);
    frame(true);
    const auto* imgui = ImGui::GetCurrentContext();
    assert(imgui->DragDropAcceptIdCurr == listId);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    frame();
    const auto file = assets / "DroppedProp.nxprefab";
    assert(!std::filesystem::exists(file));
    frame();
    auto* dialog = ImGui::FindWindowByName("###CreateNamedAsset");
    assert(dialog && dialog->Active);
    io.AddInputCharactersUTF8("DroppedProp");
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    assert(std::filesystem::is_regular_file(file));
    assert(fixture.session.GetLevel()->FindEntity(entity).HasComponent<PrefabInstanceComponent>());
    assert(fixture.session.GetLevel()->FindEntity(child).HasComponent<PrefabInstanceComponent>());
    ImGui::DestroyContext();
    std::cout << "PASS: drag into blank Content Browser, confirm name, and retain prefab hierarchy.\n";
}

// 実Toolbar/検索/カードの入力IDを使い、狭幅でも選択・操作が到達可能なことを確認。
void ContentBrowserResponsiveIntegration() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/ContentBrowserResponsive") / *uuid;
    const auto assetRoot = root / "Assets";
    std::filesystem::create_directories(assetRoot / "Sub");
    const auto japanese = assetRoot / L"選択確認_とても長いファイル名_012345678901234567890123456789.txt";
    const auto texture = assetRoot / "AAA_Texture.png";
    std::ofstream(japanese) << "Japanese fixture";
    std::ofstream(texture) << "Texture fixture";
    for (int index = 0; index < 30; ++index) {
        std::ofstream(assetRoot / ("ManyAsset_" + std::to_string(index) + ".txt")) << index;
    }
    Fixture fixture;
    wchar_t* previous = nullptr;
    size_t length = 0;
    _wdupenv_s(&previous, &length, L"LOCALAPPDATA");
    _wputenv_s(L"LOCALAPPDATA", (root / "User").c_str());
    EditorSettingsStore settings;
    settings.Load(root);
    AssetCatalog catalog(assetRoot);
    auto services = std::make_shared<ContentBrowserServices>();
    services->AddRoot("Content", "browser.assets", "folder", catalog);
    services->library.Initialize(&settings, AssetCatalog::Utf8(assetRoot), root);
    std::filesystem::path opened;
    ContentBrowserPanel browser(catalog, [&](const auto& file) { opened = file; },
        nullptr, nullptr, &settings, nullptr, services);
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    PropertyDrawerRegistry drawers;
    EditorCommandRegistry commands;
    const EditorContext context{fixture.session, fixture.session.Selection(), fixture.properties, fixture.types,
        drawers, text, commands, fixture.edits};

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1200, 900};
    io.DeltaTime = 1.f / 60.f;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int atlasWidth, atlasHeight;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    io.Fonts->SetTexID(1);
    float width = 900.f;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.f, 0.f});
        ImGui::SetNextWindowSize({width, 730.f});
        ImGui::Begin("Responsive Browser", nullptr, ImGuiWindowFlags_NoSavedSettings);
        browser.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    UI::ApplyEditorStyle();
    frame();
    frame();
    auto* host = ImGui::FindWindowByName("Responsive Browser");
    assert(host);
    const auto assetList = [&]() -> ImGuiWindow* {
        for (auto* child : ImGui::GetCurrentContext()->Windows) {
            if (child->Active && std::string_view(child->Name).find("/asset-list_") != std::string_view::npos) {
                return child;
            }
        }
        assert(false);
        return nullptr;
    };
    const auto activate = [&](ImGuiWindow* window, ImGuiID id) {
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(id);
        frame();
        frame();
    };
    const auto activateToolbar = [&](const char* id) {
        activate(host, ImHashStr(id, 0, host->ID));
    };
    const auto preferences = [&] {
        ContentBrowserState state;
        state.Load(&settings, AssetCatalog::Utf8(catalog.Root()));
        return state;
    };
    const auto assetId = [&](const std::filesystem::path& path, ContentViewMode mode) {
        auto* list = assetList();
        const ImGuiID seed = mode == ContentViewMode::List ? list->ID : ImHashStr("ContentItems", 0, list->ID);
        return ImHashStr("###ContentItem", 0, ImHashStr(AssetCatalog::Utf8(path).c_str(), 0, seed));
    };
    // 既存の実Viewボタンを変更した言語/Themeでも同じIDから操作する。
    for (bool light : {false, true}) {
        text.SetLanguage(light ? "ja" : "en");
        UI::ApplyEditorStyle({light, 18.f, 1.5f});
        for (float panelWidth : {420.f, 900.f}) {
            width = panelWidth;
            frame();
            frame();
            activateToolbar("view_grid");
            assert(preferences().view == ContentViewMode::Grid);
            activateToolbar("view_details");
            assert(preferences().view == ContentViewMode::Details);
            activateToolbar("view_list");
            assert(preferences().view == ContentViewMode::List);
            // 狭いパネルでもSettingsを含む行内操作が横スクロールなしで可視。
            assert(host->ScrollMax.x < 1.f);
            for (const char* action : {"back", "forward", "add", "refresh", "folder", "filter",
                "view_grid", "view_list", "view_details", "settings"}) {
                const auto id = ImHashStr(action, 0, host->ID);
                ImGui::FocusWindow(host);
                ImGui::SetFocusID(id, host);
                frame();
                frame();
                const auto rect = ImGui::WindowRectRelToAbs(host, host->NavRectRel[ImGuiNavLayer_Main]);
                assert(host->NavLastIds[ImGuiNavLayer_Main] == id && rect.Max.x <= host->InnerRect.Max.x + 1.f);
            }
        }
    }
    // Sourcesのオン/オフは即時、設定も同期し、選択を巻き戻さない。
    width = 900.f;
    UI::ApplyEditorStyle();
    text.SetLanguage("en");
    frame();
    frame();
    activateToolbar("folder");
    assert(!preferences().showSources);
    activateToolbar("folder");
    assert(preferences().showSources);

    // 実検索入力にUnicodeを渡す。結果へ移動後、表示形式を変えても同じfileを選べる。
    const auto searchId = ImHashStr("##SearchInput", 0, ImHashStr("ContentBrowserSearch", 0, host->ID));
    ImGui::FocusWindow(host);
    ImGui::ActivateItemByID(searchId);
    frame();
    frame();
    assert(ImGui::GetInputTextState(searchId));
    io.AddInputCharactersUTF8("選択確認");
    frame();
    assert(std::string(ImGui::GetInputTextState(searchId)->GetText()) == "選択確認");
    // SearchBarのInputTextを閉じてから、一覧の本物のSelectableをアクティブ化する。
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    frame();
    activate(assetList(), assetId(japanese, ContentViewMode::List));
    assert(services->Selected().size() == 1 && services->Selected().front() == japanese);
    for (const auto mode : {ContentViewMode::Grid, ContentViewMode::Details}) {
        activateToolbar(mode == ContentViewMode::Grid ? "view_grid" : "view_details");
        assert(services->Selected().size() == 1 && services->Selected().front() == japanese);
        activate(assetList(), assetId(japanese, mode));
        assert(services->Selected().front() == japanese);
    }
    activateToolbar("ClearContentQuery");
    activateToolbar("view_list");
    // 解除されると検索に含まれないTextureもまた選択可能。同じAssetサービスへ渡す。
    auto* list = assetList();
    activate(list, assetId(texture, ContentViewMode::List));
    assert(services->Selected().size() == 1 && services->Selected().front() == texture);
    const auto second = assetRoot / "ManyAsset_0.txt";
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    frame();
    activate(list, assetId(second, ContentViewMode::List));
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    assert(services->Selected().size() == 2 && services->Selected().back() == second);

    // Recent一覧からSourcesを閉じても、Returnボタンだけで元のフォルダへ戻る。
    const auto reference = services->Reference(japanese);
    assert(reference && services->library.Opened(*reference));
    ImGuiWindow* sources = nullptr;
    for (auto* window : ImGui::GetCurrentContext()->Windows) {
        if (window->Active && std::string_view(window->Name).find("/ContentSources_") != std::string_view::npos) {
            sources = window;
        }
    }
    assert(sources);
    activate(sources, ImHashStr(text.Text("cb.recentOpened").c_str(), 0, sources->ID));
    activate(assetList(), assetId(japanese, ContentViewMode::List));
    assert(services->Selected().size() == 1 && services->Selected().front() == japanese);
    activateToolbar("folder");
    assert(!preferences().showSources);
    activateToolbar("ReturnContentFolder");
    activate(assetList(), assetId(texture, ContentViewMode::List));
    assert(services->Selected().size() == 1 && services->Selected().front() == texture);
    activateToolbar("folder");
    assert(preferences().showSources);
    assert(std::filesystem::is_regular_file(texture) && std::filesystem::is_regular_file(japanese));
    UI::ApplyEditorStyle();
    ImGui::DestroyContext();
    _wputenv_s(L"LOCALAPPDATA", previous ? previous : L"");
    std::free(previous);
    std::cout << "PASS: Responsive Content Browser actual toolbar, UTF-8 search, asset selection, visual modes and Sources.\n";
}

// ContentBrowserの実Open resolverと既存DocumentServiceの未保存保護を通す。
void ContentBrowserNestedLevelOpenIntegration() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto project = std::filesystem::absolute("Generated/ContentBrowserNestedLevelTests") / *uuid;
    const auto levels = project / "Levels";
    const auto nested = levels / L"確認用" / "Blockout";
    std::filesystem::create_directories(nested);
    Fixture f;
    assert(f.edits.Create("Entity"));
    const auto entity = f.session.GetSelection();
    const auto modern = nested / "Nested.LEVEL";
    assert(f.documents.Save(modern) && !f.documents.IsDirty());
    const auto legacy = nested / "Legacy.JSON";
    const auto external = project / "Outside.level";
    std::filesystem::copy_file(modern, legacy);
    std::filesystem::copy_file(modern, external);
    const auto settings = nested / "Settings.JSON";
    const auto falseSignature = nested / "False.json";
    const auto malformed = nested / "Malformed.json";
    std::ofstream(settings) << R"({"format":"NEXUS_LEVEL"})";
    std::ofstream(falseSignature) << "NEXUS_LEVEL_EXTRA 20";
    std::ofstream(malformed) << "NEXUS_LEVEL 999999";
    const auto resolve = [&](const auto& path) {
        return ContentBrowserActions::ResolveLevelForOpen(levels, path);
    };
    assert(resolve(modern) && resolve(legacy));
    assert(!resolve(settings) && !resolve(falseSignature) && !resolve(external));
    assert(!resolve(levels / ".." / "Outside.level"));
    assert(!resolve(nested / "Missing.level") && !resolve(nested));
    assert(!resolve(nested / "Normal.nxmat")); // 通常のfallback dispatch契約
    // 旧形式が識別された場合も、無効なversionは既存documentによって拒否される。
    assert(resolve(malformed));
    f.documents.Request(EditorDocumentService::Action::Open, *resolve(malformed));
    assert(!f.documents.Error().empty());
    assert(f.session.GetLevel()->FindEntity(entity).IsAlive());
    f.documents.Request(EditorDocumentService::Action::Open, *resolve(legacy));
    assert(f.documents.Error().empty() && f.session.GetLevel()->FindEntity(entity).IsAlive());
    assert(f.session.GetLevelDocument()->GetFilePath() == *resolve(legacy));
    assert(f.edits.Create("Entity"));
    f.documents.Request(EditorDocumentService::Action::Open, *resolve(modern));
    assert(f.documents.ConfirmationRequired());
    f.documents.Cancel();
    assert(f.documents.IsDirty() && f.session.GetLevelDocument()->GetFilePath() == *resolve(legacy));

    // symlink作成権限があるWindowsでは、Levels外へのリンクもresolverで拒否する。
    std::error_code error;
    const auto escape = nested / "Escape.level";
    std::filesystem::create_symlink(external, escape, error);
    if (!error) {
        assert(!resolve(escape));
    }
    std::cout << "PASS: Nested Level open, case-insensitive extensions, legacy signature, containment and document confirmation.\n";
}
