#pragma once
#include "Runtime/Animation/AnimationDocument.h"
#include "Runtime/Scene/Components/PersistentIdComponent.h"
#include "Foundation/Math/Vector3.h"
#include <variant>
#include <optional>
#include <memory>

namespace NexusEngine {
class EditorSession;
class Level;
struct RenderScene;
/** アセットごとの編集内容と履歴。プレビューの状態は含まない。 */
struct AnimationStudioDraft {
    using Value = std::variant<AnimationClipDocument, AnimatorDocument, TimelineDocument>;
    Value value = AnimationClipDocument{}; //< 保存対象
    std::string reference = "Animations/NewAnimation.nxanim"; //< 現在の保存先
    bool dirty = false; //< 保存が必要な変更の有無
    int selected = 0, key = 0, selectedTransition = -1; //< 最後の選択
protected:
    std::vector<Value> undo_, redo_; //< アセット専用の編集履歴
    std::string identity_, identityPath_; //< アセットの移動追従用
};
/** アクティブなアセットと、切り替え中のアセットを所有する。 */
class AnimationStudioDocument final : public AnimationStudioDraft {
public:
    AnimationStudioDocument();
    ~AnimationStudioDocument();
    /** \brief 専用プレビューのLevelと対象IDを描画・診断に公開する。 */
    Level* PreviewLevel() const noexcept;
    PersistentId PreviewTarget() const noexcept;
    /** \brief 編集中のプレビューClipを元アセットから分離する内部参照。 */
    static const std::string& PreviewClipReference();
    void Initialize(const std::filesystem::path& root);
    void New(int kind);
    Result<void> Open(const std::filesystem::path& file);
    /** \brief ディスクまたは既存のドラフトから開き、現在のアセットを保持する。 */
    Result<void> SwitchTo(const std::filesystem::path& file);
    /** \brief 各モードで最後に編集したドラフトを復元する。 */
    bool RestoreMode(size_t kind);
    /** \brief 非表示のドラフトを含む未保存状態を調べる。 */
    bool HasUnsaved() const;
    /** \brief 未保存ドラフトすべてを現在の参照先へ保存する。 */
    Result<void> SaveAll();
    /** \brief 終了時に未保存ドラフトを破棄する。 */
    void DiscardOnExit();
    bool DraftDirty(const std::string& path) const;
    void CloseActive();
    Result<void> Save();
    /** \brief 既存ファイルや別ドラフトを上書きせず、新しい参照先へ保存する。 */
    Result<void> SaveAs(const std::string& destination);
    void RefreshLocation();
    void Changed(const Value& before, bool continuous);
    void EndEdit();
    void Undo();
    void Redo();
    Result<void> ImportModel(const std::filesystem::path& model);
    Result<void> MakeEditable();
    Result<void> Attach(EditorSession& session);
    Result<void> Preview(EditorSession& session, float deltaTime);
    void StopPreview(EditorSession& session);
    /** \brief Studio専用のカメラを、複製Levelの対象を中心に計算する。 */
    void PreparePreviewCamera(Level& level, RenderScene& scene) const;
    std::vector<std::string> Assets(const std::string& extension) const;
    /** \brief ディスク上のアセットとセッション内のドラフトを列挙する。 */
    std::vector<std::string> OpenableAssets(const std::string& extension) const;
    void Report(const Result<void>& result);
    std::string status;
    std::filesystem::path root;
    bool error = false, focused = false, preview = false, playing = false, recording = false;
    std::map<std::string, float> previewParameterChanges;
    float time = 0;
    float previewSpeed = 1; //< プレビュー時計の倍率。アセットには保存しない
    bool previewLoop = true; //< プレビュー再生ヘッドのループ設定
    bool previewGrid = true; //< Studioの背景グリッド
    bool previewBones = false; //< 描画時に評価済み姿勢のボーンを表示
    bool previewImageVisible = false; //< 二次レンダーターゲットを使用する要求
    std::string previewMesh; //< プレビュー用モデルのアセット参照
    std::string previewSpeedCurve; //< 選択シーンから独立した速度カーブ
    std::string previewTimelineTarget; //< 1体に割り当てるTimelineの相対ターゲット
    float previewYaw = .55f, previewPitch = .2f, previewDistance = 4; //< Studio専用のカメラ状態
    Vector3 previewPan; //< 対象からのカメラ中心オフセット
    size_t revision = 1, savedRevision = 0;
    std::optional<std::filesystem::path> pendingOpen;
    bool pendingPreview = false; //< コンポーネントのプレビューコマンドからの要求
    bool exitRequested = false, exitReady = false;
private:
    /** \brief アクティブなドラフトを退避し、指定のドラフトに切り替える。 */
    void Activate(AnimationStudioDraft draft);
    std::vector<AnimationStudioDraft> parked_; //< 最終使用順の非表示ドラフト
    bool editing_ = false;
    std::unique_ptr<Level> previewLevel_; //< Studio専用の空Levelから作成した1インスタンス
    PersistentId previewTarget_; //< 専用Level内の対象
    std::string activePreviewMesh_; //< メッシュ変更時の複製Level再作成判定
    std::string previewReference_;
    size_t previewKind_ = 0;
};
}
