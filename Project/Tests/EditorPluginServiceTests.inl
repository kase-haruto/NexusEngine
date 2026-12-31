#include "Editor/Services/EditorPluginService.h"

// Run against an actual separately-built Debug plugin, not a linked fake DLL.
void EditorPluginFixtureIntegration(const std::filesystem::path& root) {
    Fixture f;
    const auto a = Id(f.session.GetLevel()->CreateEntity("Plugin entity A"));
    const auto b = Id(f.session.GetLevel()->CreateEntity("Plugin entity B"));
    f.session.Select(a);
    f.properties.MarkSaved();
    const auto translation = [&](PersistentId id) {
        return std::get<std::array<float, 3>>(*f.properties.Read({id, "Transform", "translation"}));
    };
    const auto initialA = translation(a), initialB = translation(b);
    PanelRegistry panels;
    EditorCommandRegistry commands;
    MainMenuBar menu;
    EditorToolbarRegistry toolbar;
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    ImGui::CreateContext();
    auto* const originalContext = ImGui::GetCurrentContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.DeltaTime = 1.f / 60.f;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int atlasWidth = 0, atlasHeight = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle();
    bool editAllowed = true;
    {
        EditorPluginService plugins(root, f.session, f.properties, panels, commands, menu, toolbar, [&] { return editAllowed; });
        plugins.RegisterManager();
        plugins.Refresh();
        assert(plugins.Discovery().candidates.size() == 1 && plugins.LoadedCount() == 0);
        assert(!commands.CanExecute("EditorPlugin.counterexample.openCounter"));
        auto changed = plugins.Discovery().candidates.front();
        changed.librarySha256 = "unapproved";
        assert(!plugins.QueueApproved(changed));
        auto incompatible = EditorPluginService::ImGuiLayout();
        ++incompatible.textureIdSize;
        assert(!EditorPluginLoader::LoadApproved(root, plugins.Discovery().candidates.front(), incompatible));
        assert(plugins.QueueApproved(plugins.Discovery().candidates.front()));
        assert(plugins.LoadedCount() == 0);
        ImGui::NewFrame();
        plugins.ProcessPending();
        ImGui::Render();
        if (plugins.LoadedCount() != 1) {
            std::cerr << plugins.Status() << '\n';
        }
        assert(plugins.LoadedCount() == 1);
        assert(!plugins.QueueApproved(plugins.Discovery().candidates.front()));
        assert(ImGui::GetCurrentContext() == originalContext);
        const auto foundPanel = std::ranges::find_if(panels.Entries(), [](const auto& entry) {
            return entry.id == "EditorPlugin.counterexample.counter";
        });
        assert(foundPanel != panels.Entries().end() && foundPanel->panel && commands.CanExecute("EditorPlugin.counterexample.openCounter"));
        foundPanel->isOpen = false;
        ImGui::NewFrame();
        assert(commands.Execute("EditorPlugin.counterexample.openCounter"));
        ImGui::Render();
        ImGui::NewFrame();
        plugins.ProcessPending();
        ImGui::Render();
        assert(foundPanel->isOpen);
        // Use the actual registry wrapper around the DLL's Draw. The last item
        // is its shared Translate X +1 button; input events follow normal ImGui.
        const auto frame = [&](ImVec2 mouse, bool down) {
            io.AddMousePosEvent(mouse.x, mouse.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({550, 550});
            ImGui::Begin("External plugin fixture", nullptr, ImGuiWindowFlags_NoSavedSettings);
            const auto before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
            foundPanel->panel->Draw(context);
            const auto after = ImGui::GetWindowDrawList()->VtxBuffer.Size;
            const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            assert(after > before && ImGui::GetCurrentContext() == originalContext);
            ImGui::End();
            ImGui::Render();
            return ImVec2{(min.x + max.x) * .5f, (min.y + max.y) * .5f};
        };
        frame({-10, -10}, false);
        const auto button = frame({-10, -10}, false);
        frame(button, false);
        frame(button, true);
        frame(button, false);
        assert(translation(a)[0] == initialA[0] + 1.0f && translation(b) == initialB);
        assert(f.properties.CanUndo() && f.properties.Undo());
        assert(translation(a) == initialA && !f.properties.CanUndo() && !f.properties.IsDirty());
        assert(f.properties.Redo() && translation(a)[0] == initialA[0] + 1.0f);
        assert(f.properties.Undo() && translation(a) == initialA);
        editAllowed = false;
        frame(button, false);
        frame(button, true);
        frame(button, false);
        assert(translation(a) == initialA && translation(b) == initialB);
        editAllowed = true;
        assert(f.session.StartPlay());
        assert(!commands.CanExecute("EditorPlugin.counterexample.openCounter"));
        frame(button, false);
        f.session.StopPlay();
        assert(translation(a) == initialA && translation(b) == initialB);
        plugins.Shutdown();
        assert(plugins.LoadedCount() == 0 && ImGui::GetCurrentContext() == originalContext);
        assert(!commands.CanExecute("EditorPlugin.counterexample.openCounter") && panels.Entries().empty());
    }
    ImGui::DestroyContext();
    std::cout << "PASS: external DLL approval, ABI mismatch, panel and command lifecycle, actual shared ImGui click, selected translation/Undo/Redo, edit and Play guard, callback removal and shutdown.\n";
}
