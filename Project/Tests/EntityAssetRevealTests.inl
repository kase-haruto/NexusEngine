
#include "Editor/Gui/Widgets/EntityAssetReveal.h"
#include "Graphics/Model/ModelAssetData.h"

// 固定Detailsの実メニューとBrowserの遅延Revealを同じfixtureで検証。
void EntityAssetRevealIntegration() {
    Fixture f;
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/EditorTests/EntityAssetReveal") / *uuid;
    const auto assets = root / "Assets";
    std::filesystem::create_directories(assets / "Models");
    const auto model = assets / "Models/Z_ActualModel.glb";
    const auto material = assets / "Models/Chosen.nxmat";
    const auto other = assets / "Models/Other.glb";
    std::ofstream(model) << "asset locator fixture";
    std::ofstream(material) << "{}";
    std::ofstream(other) << "other";
    for (int index = 0; index < 80; ++index) {
        std::ofstream(assets / "Models" / ("A" + std::to_string(index) + ".txt")) << index;
    }
    AssetCatalog catalog(assets);
    auto browser = std::make_shared<ContentBrowserServices>();
    browser->AddRoot("Content", "browser.assets", "folder", catalog);
    const auto materialId = catalog.StableReference(material);
    assert(materialId);
    auto a = f.session.GetLevel()->CreateEntity("Pinned model");
    const auto aId = Id(a);
    auto* source = a.AddComponent<PrimitiveRenderComponent>();
    source->shape = PrimitiveShape::Asset;
    source->meshAsset = "Models/Z_ActualModel.glb";
    source->materialAsset = *materialId;
    auto b = f.session.GetLevel()->CreateEntity("Other model");
    const auto bId = Id(b);
    b.AddComponent<PrimitiveRenderComponent>()->meshAsset = "Models/Other.glb";

    // 保存済みIDと旧pathを実Runtime resolverから解決。未使用の組込形状meshは表示しない。
    const auto* actual = f.session.GetLevel()->FindEntity(aId).GetComponent<PrimitiveRenderComponent>();
    assert(actual);
    const auto locations = UI::EntityAssetLocations(*browser, *actual, nullptr);
    assert(locations.size() == 2 && locations[0].file == model && locations[1].file == material);
    auto copy = *actual;
    copy.shape = PrimitiveShape::Cube;
    const auto primitive = UI::EntityAssetLocations(*browser, copy, nullptr);
    assert(primitive.size() == 1 && primitive.front().file == material);
    auto sourceGeometry = PrimitiveMeshBuilder::Build(PrimitiveShape::Cube);
    assert(sourceGeometry && !sourceGeometry->materials.empty());
    sourceGeometry->materials.front().name = "Unique";
    copy = *actual;
    copy.materialSlotName = "Unique";
    assert(UI::EntityAssetLocations(*browser, copy, &*sourceGeometry).size() == 2);
    sourceGeometry->materials.push_back(sourceGeometry->materials.front());
    const auto duplicateSlot = UI::EntityAssetLocations(*browser, copy, &*sourceGeometry);
    assert(duplicateSlot.size() == 1 && duplicateSlot.front().file == model);
    copy.materialSlotName.clear();
    copy.meshAsset = "Models/Chosen.nxmat";
    const auto wrongType = UI::EntityAssetLocations(*browser, copy, nullptr);
    assert(!wrongType.empty() && wrongType.front().file.empty());
    assert(ReadAssetIdentity(assets, model).empty());

    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    EditorCommandRegistry commands;
    PropertyCategoryRegistry categories;
    RegisterPropertyPages(categories);
    DetailsPanel details(categories);
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands,
        f.edits, nullptr, nullptr, nullptr, &catalog};
    context.browser = browser.get();
    f.session.Select(aId);

    // 型フィルターが有効な状態から、深い一覧の最終fileを明示Reveal。
    const auto settingsRoot = root / "Settings";
    std::filesystem::create_directories(settingsRoot);
    wchar_t* previous = nullptr;
    size_t length = 0;
    _wdupenv_s(&previous, &length, L"LOCALAPPDATA");
    _wputenv_s(L"LOCALAPPDATA", (root / "User").c_str());
    EditorSettingsStore settings;
    settings.Load(settingsRoot);
    ContentBrowserState prefs;
    prefs.filters = {"asset.texture"};
    assert(prefs.Save(&settings, AssetCatalog::Utf8(catalog.Root())));
    ContentBrowserPanel panel(catalog, {}, nullptr, nullptr, &settings, nullptr, browser);
    bool browserVisible = false;
    int showCalls = 0;
    browser->showBrowser = [&] {
        ++showCalls;
        browserVisible = true;
    };

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1400, 900};
    io.IniFilename = nullptr;
    io.DeltaTime = 1.f / 60.f;
    unsigned char* pixels = nullptr;
    int atlasWidth, atlasHeight;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle();
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({500, 800});
        ImGui::Begin("Reveal Details", nullptr, ImGuiWindowFlags_NoSavedSettings);
        details.Draw(context);
        ImGui::End();
        if (browserVisible) {
            ImGui::SetNextWindowPos({520, 0});
            ImGui::SetNextWindowSize({840, 730});
            ImGui::Begin("Reveal Browser", nullptr, ImGuiWindowFlags_NoSavedSettings);
            panel.Draw(context);
            ImGui::End();
        }
        ImGui::Render();
    };
    frame();
    frame();
    auto* inspector = ImGui::FindWindowByName("Reveal Details");
    assert(inspector);
    const auto activate = [&](ImGuiWindow* window, ImGuiID id) {
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(id);
        frame();
        frame();
    };
    activate(inspector, ImHashStr("###PinDetails", 0, inspector->ID));
    f.session.Select(bId);
    browser->Select({other}, f.session.Selection().Revision());
    const auto revision = f.session.Selection().Revision();
    frame();
    frame();
    activate(inspector, ImHashStr("###RevealEntityAssets", 0, inspector->ID));
    auto& g = *ImGui::GetCurrentContext();
    assert(g.OpenPopupStack.Size > 0);
    auto* menu = g.OpenPopupStack.back().Window;
    assert(menu);
    const int row = 0;
    activate(menu, ImHashStr("###EntityAssetLocation", 0, ImHashData(&row, sizeof(row), menu->ID)));
    assert(showCalls == 1 && browserVisible && catalog.Current() == model.parent_path());
    assert(!browser->revealAsset && ReadAssetIdentity(assets, model).empty());
    assert(f.session.GetSelection() == bId && f.session.Selection().Revision() == revision);
    assert(browser->Selected().size() == 1 && browser->Selected().front() == other);
    frame();
    frame();
    ImGuiWindow* list = nullptr;
    for (auto* window : g.Windows) {
        if (window->Active && std::string_view(window->Name).find("Reveal Browser/asset-list_") != std::string_view::npos) {
            list = window;
        }
    }
    assert(list && list->Scroll.y > 0.f);
    // 固定Aの材質と異なるBの選択は変更せず、同じ実メニューで材質fileへ移動する。
    activate(inspector, ImHashStr("###RevealEntityAssets", 0, inspector->ID));
    menu = g.OpenPopupStack.back().Window;
    const int materialRow = 1;
    activate(menu, ImHashStr("###EntityAssetLocation", 0, ImHashData(&materialRow, sizeof(materialRow), menu->ID)));
    assert(showCalls == 2 && browser->Selected().front() == other && f.session.GetSelection() == bId);
    assert(ReadAssetIdentity(assets, material) == *materialId);
    assert(!UI::RequestAssetReveal(*browser, root / "Outside.glb"));
    ImGui::DestroyContext();
    _wputenv_s(L"LOCALAPPDATA", previous ? previous : L"");
    std::free(previous);
    std::cout << "PASS: pinned entity model/material Reveal, actual Browser scope/scroll, no GUID or global selection mutation.\n";
}
