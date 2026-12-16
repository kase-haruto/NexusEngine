#pragma once
#include "IEditorPanel.h"
#include "Editor/Services/AnimationStudioDocument.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include "ThirdParty/imgui/imgui.h"
#include <set>

namespace NexusEngine {
class AnimationControllerPlayer;

/** アセット選択とテキスト入力を提供する共通ウィジェット。 */
class AnimationStudioWidgets final {
public:
    /** \brief アセット参照の選択欄を描画する。
     * \param context 現在のEditorセッションとサービス。
     * \param document 編集中のドキュメント。
     * \param label 欄の表示名。
     * \param value 編集対象の参照。
     * \param extension 選択可能な種別。
     * \return 参照が変わった場合は true。
     */
    bool AssetField(const EditorContext& context, const AnimationStudioDocument& document, const char* label, std::string& value, const char* extension);
    /** \brief 文字列入力欄を描画する。
     * \param label 欄の表示名。
     * \param value 編集対象の文字列。
     * \param flags ImGuiの入力フラグ。
     * \return 入力が確定した場合は true。
     */
    static bool TextField(const char* label, std::string& value, ImGuiInputTextFlags flags = 0);
private:
    std::array<char, 256> clipSearch_{}; //< Clip選択ポップアップの検索入力
};

/** 編集モードと保留中のアセット操作を管理する。 */
class AnimationStudioToolbar final {
public:
    /** \brief 描画前にフォーカスとアセット切り替えを反映する。
     * \param context 現在のEditorセッションとサービス。
     * \param document 編集中のドキュメント。
     */
    void BeginFrame(const EditorContext& context, AnimationStudioDocument& document);
    /** \brief 編集モードとアセット操作を描画する。
     * \param context 現在のEditorセッションとサービス。
     * \param document 編集中のドキュメント。
     * \return 選択モードに編集中のアセットがある場合は true。
     */
    bool Draw(const EditorContext& context, AnimationStudioDocument& document);
private:
    int pendingNew_ = -1; //< 次フレームに作成するアセット種別
    int mode_ = 0; //< 選択中の編集モード
    std::string saveAsPath_; //< Save Asの確定前の入力パス
};

/** 編集ショートカットとプレビューカメラの入力を処理する。 */
class AnimationStudioInput final {
public:
    /** \brief 編集領域の保存とUndo／Redoを処理する。
     * \param document 編集中のドキュメント。
     */
    static void HandleShortcuts(AnimationStudioDocument& document);
    /** \brief 直前に描画したプレビュー画像へのマウス操作を反映する。
     * \param document 編集中のドキュメント。
     */
};

/** ドキュメントとプレビューの診断表示に必要な情報を扱う。 */
class AnimationStudioDiagnostics final {
public:
    /** \brief ドキュメントの状態とアニメーション警告を描画する。
     * \param document 編集中のドキュメント。
     */
    static void DrawDocument(AnimationStudioDocument& document);
    /** \brief プレビューの抽出や資源準備で発生した診断を描画する。
     * \param context 現在のEditorセッションとサービス。
     */
    static void DrawPreview(const EditorContext& context);
    /** \brief 編集中のControllerに対応する実行時プレイヤーを探す。
     * \param context 現在のEditorセッションとサービス。
     * \param document 編集中のドキュメント。
     * \return 対応するプレイヤー。該当なしの場合は nullptr。
     */
    static const AnimationControllerPlayer* ControllerInputs(const EditorContext& context, const AnimationStudioDocument& document);
};

/** 専用プレビューの画像、再生設定、一時的なController入力を描画する。 */
class AnimationStudioPreview final {
public:
    /** \brief プレビュー画像と再生設定を描画する。
     * \param context 現在のEditorセッションとサービス。
     * \param document 編集中のドキュメント。
     * \param widgets 編集領域と共有するアセット選択欄。
     */
    void Draw(const EditorContext& context, AnimationStudioDocument& document, AnimationStudioWidgets& widgets);
    /** \brief 名前や型が変わったパラメータの一時入力を解除する。
     * \param document 編集中のドキュメント。
     * \param name 変更前のパラメータ名。
     */
    void ClearParameter(AnimationStudioDocument& document, const std::string& name);
private:
    /** \brief Controllerの一時入力を編集する。
     * \param document 編集中のドキュメント。
     * \param controller 操作対象のController。
     */
    void DrawParameters(AnimationStudioDocument& document, const AnimatorDocument& controller);
    std::map<std::string, float> previewInputs_; //< 保存対象から独立したプレビュー入力
};

/** プレビューと編集領域を配置し、Clip、Controller、Timelineの描画を担当する。 */
class AnimationStudioView final {
public:
    /** \brief 編集中のドキュメントに接続する。
     * \param document 編集中のドキュメント。
     */
    explicit AnimationStudioView(AnimationStudioDocument& document);
    /** \brief プレビューと編集領域を描画する。
     * \param context 現在のEditorセッションとサービス。
     */
    void Draw(const EditorContext& context);
private:
    /** \brief 対象の編集領域を描画する。 */
    void DrawClip(const EditorContext& context, AnimationClipDocument& clip, bool& changed);
    /** \brief 対象の編集領域を描画する。 */
    void DrawController(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief Controllerのパラメータと選択項目を編集する。 */
    void DrawControllerDetails(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief Motionの値とRuntimeのブレンド評価を同じ座標で表示する。 */
    void DrawBlendEditor(const EditorContext& context, const AnimatorDocument& controller, AnimatorState& state, bool& changed);
    /** \brief 対象の編集領域を描画する。 */
    void DrawControllerGraph(const EditorContext& context, AnimatorDocument& controller, bool& changed);
    /** \brief パラメータの値を編集する。削除が選ばれた場合に true。 */
    bool DrawParameterDetails(const EditorContext& context, AnimatorDocument& controller, AnimatorParameter& parameter, bool& changed);
    /** \brief グラフと一覧で同じ遷移編集欄を使用する。 */
    void DrawTransitionSettings(AnimatorTransition& transition, bool& changed);
    /** \brief 対象の編集領域を描画する。 */
    void DrawTimeline(const EditorContext& context, TimelineDocument& timeline, bool& changed);
    /** \brief 対象の編集領域を描画する。 */
    void DrawKeys(AnimationClipDocument& clip, bool& changed);
    /** \brief 対象の編集領域を描画する。 */
    void DrawCurve(const AnimationTrack& track, float duration);
    AnimationStudioDocument& document_; //< パネルが参照する編集中のドキュメント
    AnimationStudioWidgets widgets_; //< 編集領域とプレビューで共有する入力欄
    AnimationStudioToolbar toolbar_; //< 編集モードとアセット操作
    AnimationStudioPreview preview_; //< プレビュー描画と一時入力
    bool previewPaneOpen_ = true; //< Studio左列の表示
    float zoom_ = 1; //< キーフレームの拡大率
    int morphChannelStart_ = 0; //< 大きなweight配列も4channelずつ編集・描画する
    UI::NodeEditor nodeEditor_; //< グラフの表示と選択状態
    float nodeZoom_ = 1; //< グラフの拡大率
    bool controllerDetailsOpen_ = true; //< ControllerのDetailsを表示する
    bool narrowDetailsActive_ = false; //< 幅が足りないときのGraph／Details切り替え
    bool parametersTab_ = false; //< 選択項目とController全体の設定を切り替える
    bool controllerSelection_ = false; //< 未選択時は概要を表示する
    bool clearGraphSelection_ = false; //< Detailsで遷移順を変えた後に古いLink IDを解除する
    int draggedMotion_ = -1; //< Blendキャンバスでドラッグ中のMotion
    bool parameterDetailsOpen_ = false; //< グラフの操作からParametersを展開する
    struct ControllerGraphState {
        int contextState_ = -1, contextTransition_ = -1; //< 右クリック時点のグラフ上の対象
        int dragPin_ = 0;
        std::vector<AnimatorState> stateClipboard_;
        std::vector<AnimatorTransition> transitionClipboard_;
        std::optional<AnimatorState> pendingState_; //< 名前の確定までグラフに追加しないステート
        std::array<float, 2> contextGraphPosition_{}; //< ノードの配置先となる論理座標
        std::string graphReference_; //< グラフのアセット参照
        std::vector<std::string> graphStateNames_; //< 選択同期に使う状態名
    } controllerGraph_;
    std::set<std::string> collapsedTracks_; //< timelineのComponent階層。assetには保存しない
};
} // namespace NexusEngine
