#include "Editor/Gui/Panels/InputConfigurationPanel.h"
#include "Runtime/Input/InputAssets.h"
#include "Platform/FileSystem/AtomicFile.h"
void InputConfigurationPanelIntegration() {
    Fixture f;
    const auto token = CreateUuid();
    assert(token);
    const auto root = std::filesystem::absolute("Generated/EnhancedInputPanelTests") / *token;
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
    const auto click = [&](const char* label, std::string_view child = {}) {
        auto* window = ImGui::FindWindowByName("Enhanced Input Test");
        if (!child.empty()) {
            window = nullptr;
            for (auto* candidate : ImGui::GetCurrentContext()->Windows) {
                if (candidate->WasActive && std::string_view(candidate->Name).find(child) != std::string_view::npos) {
                    window = candidate;
                    break;
                }
            }
        }
        assert(window);
        ImGui::FocusWindow(window);
        ImGui::ActivateItemByID(ImHashStr(label, 0, window->ID));
        frame();
        frame();
    };
    frame();
    frame();
    click("Add Modifier", "/ActionTrigger_");
    assert(panel.HasUnsavedChanges());
    click("###Undo Input Edit");
    assert(!panel.HasUnsavedChanges());
    click("###Redo Input Edit");
    assert(panel.HasUnsavedChanges());
    // 実際の編集draftがある状態でも外部変更を上書きせず、別Assetへ切り替えない。
    action.name = "ExternalJump";
    assert(InputAssets::Save(file, action));
    assert(!panel.SaveDraft());
    assert(!panel.RequestOpen(file));
    assert(InputAssets::LoadAction(file)->name == "ExternalJump");
    click("###Discard and Reload");
    assert(!panel.HasUnsavedChanges());
    assert(f.session.StartPlay());
    click("Add Modifier", "/ActionTrigger_");
    assert(!panel.HasUnsavedChanges());
    f.session.StopPlay();
    assert(!panel.RequestOpen(root.parent_path() / "Outside.inputaction"));
    InputMappingContextAsset mapping;
    mapping.name = "PanelContext";
    mapping.mappings.push_back({"IA_Jump.inputaction", {InputBindingSource::Key, 'J', 0, {1, 0, 0}}, {}});
    const auto contextFile = root / "Assets/IM_Panel.inputcontext";
    assert(InputAssets::Save(contextFile, mapping));
    assert(panel.RequestOpen(contextFile));
    assert(panel.SaveDraft()); // 読込直後の既存Bindingは変更を伴わない。
    frame();
    frame();
    click("###RegisterContext", "/ContextSettings_");
    assert(panel.HasUnsavedChanges());
    assert(panel.SaveDraft());
    const auto refs = InputAssets::LoadProjectReferences(root / "Config/Input.settings");
    assert(refs && refs->size() == 1 && refs->front().active);
    const auto loaded = InputAssets::LoadContext(contextFile);
    assert(loaded && *loaded == mapping);
    click("###Undo Input Edit");
    assert(panel.HasUnsavedChanges());
    click("###Redo Input Edit");
    assert(!panel.HasUnsavedChanges());
    ImGui::DestroyContext();
    std::cout << "PASS: Enhanced Input workspace ImGui editing, context registration, history, external-change protection and Play edit lock\n";
}
