#pragma once
#include "IEditorPanel.h"
#include "Runtime/Input/InputAssets.h"
#include <optional>
#include <unordered_map>

namespace NexusEngine {
/** 入力文書の下書きと履歴を保持し、一覧・詳細・Play診断を独立ワークスペースに配置する。 */
class InputConfigurationPanel final : public IEditorPanel {
public:
    explicit InputConfigurationPanel(std::filesystem::path file, std::filesystem::path assets = {});
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    bool IsScrollable() const noexcept override;
    void Draw(const EditorContext& context) override;
    bool HasUnsavedChanges() const;
    Result<void> SaveDraft();
    Result<void> RequestOpen(const std::filesystem::path& file);
    void DiscardAndReload();
    const std::filesystem::path& EditedPath() const noexcept;
private:
    struct Draft {
        InputActionAsset action;
        InputMappingContextAsset context;
        std::vector<InputContextReference> references;
        friend bool operator==(const Draft&, const Draft&) = default;
    };
    Draft SnapshotDraft() const;
    void RestoreDraft(Draft draft);
    void FinishDraftEdit();
    void Reload();
    void RefreshAssets();
    void DrawToolbar(const EditorContext& context);
    void DrawNavigation(const EditorContext& context);
    void DrawAssetCreation(const EditorContext& context, bool action);
    void DrawProject(const EditorContext& context);
    void DrawAction(const EditorContext& context);
    void DrawContext(const EditorContext& context);
    void DrawPreview(const EditorContext& context);
    void DrawValidation(const EditorContext& context);
    void DrawLiveInput(const EditorContext& context);
    /** 行の描画を完了してから挿入か削除を行い、イテレーションの終了を呼出側へ伝える。 */
    bool DrawMapping(size_t index, const char* title, const EditorContext& context);
    void DrawBindingCapture(InputBinding& binding, const EditorContext& context);
    void AddWasd(std::string reference);
    void OpenFromUi(const std::filesystem::path& path);
    void OpenProject();
    bool MatchesBinding(const InputAssetMapping& mapping);
    const InputActionAsset* DescribeAction(const std::string& reference);
    const std::filesystem::path& AssetPath(const std::string& reference);
    std::optional<size_t> Registration(const std::filesystem::path& path);
    std::vector<size_t> PriorityOrder() const;
    void MovePriority(size_t index, size_t neighbor);
    std::filesystem::path file_, assets_, edited_;
    std::string savedProject_, savedAsset_, error_;
    std::vector<InputContextReference> references_, savedReferences_;
    InputActionAsset action_, savedAction_;
    InputMappingContextAsset context_, savedContext_;
    std::vector<std::filesystem::path> actions_, contexts_;
    // アセットの読み込みは一覧更新時に行い、描画時は選択中の下書きを優先する。
    std::unordered_map<std::filesystem::path, InputActionAsset> actionCatalog_;
    std::unordered_map<std::filesystem::path, InputMappingContextAsset> contextCatalog_;
    std::unordered_map<std::string, std::filesystem::path> pathsByReference_;
    std::string search_;
    std::string newAssetName_;
    std::string previewAction_;
    std::optional<size_t> expandedBinding_;
    std::optional<std::filesystem::path> detailOpen_; //< 詳細描画と履歴の確定後に開く使用先。
    std::vector<Draft> undo_, redo_;
    std::optional<Draft> editStart_; //< スライダー等の連続操作を一回の編集として扱う。
    int captureOpenedFrame_ = 0;
    bool captureCommitted_ = false;
    bool actionMode_ = false;
};
}
