#include "Editor/Gui/Panels/InputConfigurationPanel.h"
#include "Runtime/Input/InputAssets.h"
void InputConfigurationPanelIntegration() {
    Fixture f;
    const auto root = std::filesystem::absolute("Generated/EnhancedInputPanelTests");
    std::filesystem::create_directories(root / "Assets");
    std::filesystem::create_directories(root / "Config");
    InputActionAsset action;
    action.name = "PanelJump";
    const auto file = root / "Assets/IA_Jump.inputaction";
    assert(InputAssets::Save(file, action));
    InputConfigurationPanel panel(root / "Config/Input.settings", root / "Assets");
    assert(panel.RequestOpen(file));
    assert(panel.EditedPath() == file && !panel.HasUnsavedChanges());
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1200, 900};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    LocalizationService text;
    assert(text.Load(std::filesystem::absolute("Project/Resources/Editor/Localization")));
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    EditorCommandRegistry commands;
    const EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({1100, 850});
        ImGui::Begin("Enhanced Input Test");
        panel.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    const auto click = [&](const char* label) {
        auto* window = ImGui::FindWindowByName("Enhanced Input Test");
        assert(window);
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(ImHashStr(label, 0, window->ID));
        frame();
        frame();
    };
    frame();
    frame();
    click("Add Modifier");
    assert(panel.HasUnsavedChanges());
    click("Undo Input Edit");
    assert(!panel.HasUnsavedChanges());
    click("Redo Input Edit");
    assert(panel.HasUnsavedChanges());
    // 実際の編集draftがある状態でも外部変更を上書きせず、別Assetへ切り替えない。
    action.name = "ExternalJump";
    assert(InputAssets::Save(file, action));
    assert(!panel.SaveDraft());
    assert(!panel.RequestOpen(file));
    assert(InputAssets::LoadAction(file)->name == "ExternalJump");
    click("Discard and Reload");
    assert(!panel.HasUnsavedChanges());
    assert(f.session.StartPlay());
    click("Add Modifier");
    assert(!panel.HasUnsavedChanges());
    f.session.StopPlay();
    assert(!panel.RequestOpen(root.parent_path() / "Outside.inputaction"));
    ImGui::DestroyContext();
    std::cout << "PASS: separate Input Asset ImGui editing, external-change protection, discard and Play edit lock\n";
}
