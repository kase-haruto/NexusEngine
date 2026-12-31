#include "Editor/Gui/Panels/WidgetGalleryPanel.h"
#include "Editor/Gui/Panels/PanelRegistry.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "ThirdParty/imnodes/imnodes.h"

// Exercise the same panel and registry entry used by Window/Help. Fixture values
// must never mutate the Editor scene, property history, command or asset service.
void WidgetGalleryIntegration() {
    Fixture f;
    auto* level = f.session.GetLevel();
    assert(level && level->GetScene());
    const auto entity = Id(level->CreateEntity("Gallery untouched entity"));
    f.session.Select(entity);
    f.properties.MarkSaved();
    const auto count = level->GetScene()->GetEntityCount();
    const auto sessionDirty = f.session.IsDirty();
    const auto propertiesDirty = f.properties.IsDirty();

    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    assert(text.Text("panel.widgetGallery") != "panel.widgetGallery");
    text.SetLanguage("ja");
    assert(text.Text("gallery.theme") != "gallery.theme");
    EditorCommandRegistry commands;
    size_t commandsExecuted = 0, assetsAccessed = 0;
    for (const auto* key : {"play.start", "play.pause", "play.stop", "project.reloadCpp", "project.reloadCSharp", "file.save"}) {
        assert(commands.Register(key, {[&] { ++commandsExecuted; }, {}}));
    }
    AssetPropertyWidget externalAssets;
    externalAssets.Configure(std::filesystem::absolute("Generated/WidgetGalleryExternalUnused"),
        [&](const std::filesystem::path&, bool) -> Result<std::string> {
            ++assetsAccessed;
            return std::unexpected(Error(ErrorCategory::Resource, 130, "Gallery must not use workspace assets."));
        },
        [&](const std::string&) -> const ModelAssetData* {
            ++assetsAccessed;
            return nullptr;
        },
        [&](const std::string&, bool, int) -> ImTextureRef {
            ++assetsAccessed;
            return {};
        });
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits,
        &externalAssets};

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1100, 820};
    io.DeltaTime = 1.f / 60.f;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int atlasWidth, atlasHeight;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle({.light = false, .fontSize = 18.f, .scale = 1.25f});
    auto* previousNodes = ImNodes::GetCurrentContext();
    {
        WidgetGalleryPanel panel;
        assert(panel.Id() == "WidgetGallery" && panel.TitleKey() == "panel.widgetGallery");
        const auto frame = [&](float width) {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({width, 780});
            ImGui::Begin("Gallery Test", nullptr, ImGuiWindowFlags_NoSavedSettings);
            auto& gui = *ImGui::GetCurrentContext();
            const auto snapshot = ImGui::GetStyle();
            const auto font = ImGui::GetFontSize();
            auto* window = ImGui::GetCurrentWindow();
            const int ids = window->IDStack.Size;
            const int colors = gui.ColorStack.Size, vars = gui.StyleVarStack.Size, fonts = gui.FontStack.Size;
            panel.Draw(context);
            assert(ImGui::GetCurrentWindow() == window && ImGui::GetCurrentWindow()->IDStack.Size == ids);
            assert(gui.ColorStack.Size == colors && gui.StyleVarStack.Size == vars && gui.FontStack.Size == fonts);
            assert(std::abs(ImGui::GetFontSize() - font) < .001f);
            const auto& style = ImGui::GetStyle();
            assert(style.FontScaleMain == snapshot.FontScaleMain && style.FontScaleDpi == snapshot.FontScaleDpi);
            assert(style.FramePadding.x == snapshot.FramePadding.x && style.FramePadding.y == snapshot.FramePadding.y);
            assert(style.WindowPadding.x == snapshot.WindowPadding.x && style.WindowPadding.y == snapshot.WindowPadding.y);
            assert(style.ItemSpacing.x == snapshot.ItemSpacing.x && style.ItemSpacing.y == snapshot.ItemSpacing.y);
            for (int index = 0; index < ImGuiCol_COUNT; ++index) {
                const auto& a = snapshot.Colors[index];
                const auto& b = style.Colors[index];
                assert(a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w);
            }
            assert(ImNodes::GetCurrentContext() == previousNodes);
            ImGui::End();
            ImGui::Render();
            assert(ImGui::GetDrawData() && ImGui::GetDrawData()->TotalVtxCount > 0);
        };
        using Appearance = WidgetGalleryPanel::Appearance;
        using Width = WidgetGalleryPanel::PreviewWidth;
        // Real table inputs plus narrower 150% and light-theme stress. Search is
        // deliberately an API word and a Japanese alias, through the same UI path.
        panel.SetSearch("PropertyVector");
        panel.SetPresentation(Appearance::Dark, 1.5f, Width::Narrow);
        frame(420.f);
        panel.SetPresentation(Appearance::Light, 1.5f, Width::Narrow);
        frame(330.f);
        panel.SetSearch("アセット");
        panel.SetPresentation(Appearance::Light, 1.f, Width::Standard);
        frame(760.f);
        panel.SetSearch("階層");
        panel.SetPresentation(Appearance::Dark, 2.f, Width::Narrow);
        frame(350.f);
        panel.SetSearch("NodeEditor");
        panel.SetPresentation(Appearance::Light, 1.f, Width::Wide);
        frame(1000.f);
        frame(1000.f);
        panel.SetSearch("play");
        panel.SetPresentation(Appearance::Current, 0.f, Width::Available);
        frame(740.f);
        // Activate the actual demo Play control by its translated-independent
        // ImGui ID. A same-named workspace command must not execute.
        ImGuiWindow* preview = nullptr;
        for (auto* window : ImGui::GetCurrentContext()->Windows) {
            if (window->Active && std::string_view(window->Name).find("GalleryPreview") != std::string_view::npos) {
                preview = window;
                break;
            }
        }
        assert(preview);
        const int controls = 0;
        const ImGuiID seed = ImHashData(&controls, sizeof(controls), preview->ID);
        const auto playLabel = "##" + text.Label("play.start", "DemoPlay");
        ImGui::FocusWindow(preview);
        ImGui::ActivateItemByID(ImHashStr(playLabel.c_str(), 0, seed));
        frame(740.f);
        assert(!f.session.IsPlaying() && commandsExecuted == 0 && assetsAccessed == 0);

        // Empty search result and all widget groups (including icon list).
        panel.SetSearch("UnmatchedGalleryFixtureCategory");
        frame(320.f);
        panel.SetSearch("");
        frame(950.f);

        PanelRegistry registry;
        assert(registry.RegisterFactory("WidgetGallery", "panel.widgetGallery", [] {
            return std::make_unique<WidgetGalleryPanel>();
        }, false));
        registry.Open("WidgetGallery");
        ImGui::NewFrame();
        registry.Draw(context, false, "MaterialEditor");
        ImGui::Render();
        assert(registry.Entries().front().panel && registry.Entries().front().isOpen);
        assert(ImGui::FindWindowByName(text.Label("panel.widgetGallery", "WidgetGallery").c_str()));
        registry.Clear();
    }
    ImGui::DestroyContext();
    assert(f.session.GetSelection() == entity && level->GetScene()->GetEntityCount() == count);
    assert(f.session.IsDirty() == sessionDirty && f.properties.IsDirty() == propertiesDirty);
    assert(!f.session.IsPlaying() && commandsExecuted == 0 && assetsAccessed == 0);
}
