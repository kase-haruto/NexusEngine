#pragma once
#include "IEditorPanel.h"
#include "Runtime/Input/InputAssets.h"
namespace NexusEngine {
/** 独立Input AssetとProjectのContext参照を編集する。実行状態はLevelが所有する。 */
class InputConfigurationPanel final : public IEditorPanel {
public:
    explicit InputConfigurationPanel(std::filesystem::path file, std::filesystem::path assets = {});
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    void Draw(const EditorContext& context) override;
    bool HasUnsavedChanges() const;
    Result<void> SaveDraft();
    Result<void> RequestOpen(const std::filesystem::path& file);
    const std::filesystem::path& EditedPath() const noexcept;
private:
    void Reload();
    void RefreshAssets();
    void DrawAction();
    void DrawContext();
    void DrawProject();
    std::filesystem::path file_, assets_, edited_;
    std::string savedProject_, savedAsset_, error_;
    std::vector<InputContextReference> references_, savedReferences_;
    InputActionAsset action_, savedAction_;
    InputMappingContextAsset context_, savedContext_;
    std::vector<std::filesystem::path> actions_, contexts_;
    bool actionMode_ = false;
};
}
