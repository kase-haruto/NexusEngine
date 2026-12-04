#pragma once
#include "IEditorPanel.h"
#include "Editor/Services/AnimationStudioDocument.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include <set>

namespace NexusEngine {
/** 同じアセットをClip/Animator/Timelineの各編集画面から扱う。 */
class AnimationStudioPanel final : public IEditorPanel {
public:
    explicit AnimationStudioPanel(AnimationStudioDocument& document);
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    bool IsScrollable() const noexcept override;
    void Draw(const EditorContext& context) override;
private:
    /** \brief 左列のプレビュー画像と入力、再生設定を描画する。 */
    void DrawPreview(const EditorContext& context);
    /** \brief 保存対象と独立したControllerの操作値を描画する。 */
    void DrawPreviewParameters(const AnimatorDocument& controller);
    void DrawClip(const EditorContext& context, AnimationClipDocument& clip, bool& changed);
    void DrawController(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief Controllerのパラメータと選択項目を編集する。 */
    void DrawControllerDetails(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief Motionの値とRuntimeのブレンド評価を同じ座標で表示する。 */
    void DrawBlendEditor(const EditorContext& context, const AnimatorDocument& controller, AnimatorState& state, bool& changed);
    void DrawControllerGraph(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief パラメータの値を編集する。削除が選ばれた場合に true。 */
    bool DrawParameterDetails(const EditorContext& context, AnimatorDocument& controller, AnimatorParameter& parameter, bool& changed);
    /** \brief グラフと一覧で同じ遷移編集欄を使用する。 */
    void DrawTransitionSettings(AnimatorTransition& transition, bool& changed);
    void DrawTimeline(const EditorContext& context, TimelineDocument& timeline, bool& changed);
    void DrawKeys(AnimationClipDocument& clip, bool& changed);
    void DrawCurve(const AnimationTrack& track, float duration);
    bool AssetField(const EditorContext& context, const char* label, std::string& value, const char* extension);
    AnimationStudioDocument& document_;
    int pendingNew_ = -1;
    int mode_ = 0;
    std::string saveAsPath_; //< Save Asダイアログの入力。確定まで編集中の参照を変更しない
    std::array<char, 256> clipSearch_{}; //< 開いているClip選択ポップアップだけで使用する検索入力
    std::map<std::string, float> previewInputs_;
    float zoom_ = 1;
    int morphChannelStart_ = 0; //< 大きなweight配列も4channelずつ編集・描画する
    UI::NodeEditor nodeEditor_;
    float nodeZoom_ = 1;
    bool controllerDetailsOpen_ = true; //< ControllerのDetailsを表示する
    bool narrowDetailsActive_ = false; //< 幅が足りないときのGraph／Details切り替え
    bool previewPaneOpen_ = true; //< Studio左列の表示
    bool parametersTab_ = false; //< 選択項目とController全体の設定を切り替える
    bool controllerSelection_ = false; //< 未選択時は概要を表示する
    bool clearGraphSelection_ = false; //< Detailsで遷移順を変えた後に古いLink IDを解除する
    int draggedMotion_ = -1; //< Blendキャンバスでドラッグ中のMotion
    bool parameterDetailsOpen_ = false; //< グラフの操作からParametersを展開する
    int contextState_ = -1, contextTransition_ = -1; //< 右クリック時点のグラフ上の対象
    std::array<float, 2> contextGraphPosition_{}; //< ノードの配置先となる論理座標
    std::string graphReference_;
    std::vector<std::string> graphStateNames_;
    std::set<std::string> collapsedTracks_; //< timelineのComponent階層。assetには保存しない
};
}
