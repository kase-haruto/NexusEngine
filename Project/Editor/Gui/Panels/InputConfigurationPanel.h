#pragma once
#include "IEditorPanel.h"
#include "Runtime/Input/InputAssets.h"
#include <optional>
#include <unordered_map>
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
    /** @brief 保存前の入力編集をまとめて取り消すための状態。 */
    struct Draft {
        InputActionAsset action;
        InputMappingContextAsset context;
        std::vector<InputContextReference> references;
        friend bool operator==(const Draft&, const Draft&) = default;
    };
    /** @brief 現在の編集状態を取得する。 */
    Draft SnapshotDraft() const;
    /** @brief 履歴の編集状態をパネルへ復元する。 */
    void RestoreDraft(Draft draft);
    /** @brief 操作中の連続変更を一つの履歴にまとめる。 */
    void FinishDraftEdit();
    void Reload();
    void RefreshAssets();
    void DrawAction(const LocalizationService& text);
    void DrawContext(const EditorContext& context);
    /** @brief バインディングを編集し、配列の要素順または個数が変わったときにtrueを返す。 */
    bool DrawMapping(size_t index, const char* title, const EditorContext& context);
    /** @brief モーダルを開いて次に押されたキー、マウスボタン、またはパッドボタンを登録する。 */
    void DrawBindingCapture(InputBinding& binding, const EditorContext& context);
    /** @brief 選択したAxis2D ActionへWASDの4方向を追加する。
     *  @param reference Actionのアセット参照。
     */
    void AddWasd(std::string reference);
    void DrawProject(const LocalizationService& text);
    /** @brief 参照先の表示情報を取得し、次の更新まで保持する。 */
    const std::optional<InputActionAsset>& DescribeAction(const std::string& reference);
    std::filesystem::path file_, assets_, edited_;
    std::string savedProject_, savedAsset_, error_;
    std::vector<InputContextReference> references_, savedReferences_;
    InputActionAsset action_, savedAction_;
    InputMappingContextAsset context_, savedContext_;
    std::vector<std::filesystem::path> actions_, contexts_;
    std::unordered_map<std::string, std::optional<InputActionAsset>> actionReferences_; //< 作業中の参照表示。
    std::string mappingSearch_; //< Context内のMapping表示フィルター。
    std::vector<Draft> undo_, redo_; //< 開いている文書の編集履歴。
    std::optional<Draft> editStart_; //< ImGuiの編集中アイテムを操作する前の状態。
    int captureOpenedFrame_ = 0; //< モーダルを開いたクリックを登録しないためのframe。
    bool captureCommitted_ = false; //< 登録した入力が離れるまでモーダルを維持する。
    bool actionMode_ = false;
};
}
