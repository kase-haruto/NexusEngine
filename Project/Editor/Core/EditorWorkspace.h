#pragma once
#include "Editor/Services/CollisionLayerEditor.h"
#include "Editor/Gui/DockingLayout.h"
#include "Editor/Gui/EditorToolbarRegistry.h"
#include "Editor/Gui/MainMenuBar.h"
#include "Editor/Gui/Panels/PanelRegistry.h"
#include "Editor/Gui/Properties/PropertyCategoryRegistry.h"
#include "Editor/Gui/PropertyDrawerRegistry.h"
#include "Editor/Gui/ViewportTools.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Services/AssetCatalog.h"
#include "Editor/Services/ConsoleService.h"
#include "Editor/Services/EditorDocumentService.h"
#include "Editor/Services/EditorSettings.h"
#include "Editor/Services/NotificationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/PostProcessGraphDocument.h"
#include "Editor/Services/AnimationStudioDocument.h"
#include "Editor/Services/CurveEditDocument.h"
#include "Editor/Services/AnimationRigDocument.h"
#include "Editor/Services/SceneEditService.h"
#include "EditorSession.h"
#include "Foundation/Logging/BufferedLogSink.h"
#include <array>
#include <vector>
#include <map>

namespace NexusEngine {
    class SourceCreationService;
    class ContentBrowserServices;
    class EditorPluginService;
    /*-----------------------------------------------------------------------------------------
     * EditorWorkspace
     * - 既存EditorSessionと独立したPanel・Command・Settingsサービスを組み立てる
     * - RenderingとRuntime processの実装は所有しない
     *---------------------------------------------------------------------------------------*/
    class EditorWorkspace final {
      public:
        explicit EditorWorkspace(EditorSession &session);
        ~EditorWorkspace() noexcept;
        /** \brief ImGui初期化後にPanelとサービスを接続する */
        void Initialize(const std::filesystem::path &root,
                        const std::vector<std::function<void(EditorWorkspace &)>> &extensions = {},
                        const std::filesystem::path &engineRoot = {}, const ProjectContext *project = nullptr,
                        std::function<bool()> readVSync = {}, std::function<void(bool)> writeVSync = {});
        /** \brief OSとメニューから同じ未保存確認を要求する */
        void RequestExit();
        /** \brief OSのDPI変更を次frameのStyleへ反映する */
        void SetDpiScale(float scale) {
            if (dpiScale_ != scale) {
                dpiScale_ = scale;
                settingsChanged_ = true;
            }
        }
        /** \brief ImGui NewFrame前にStyle・font・scaleの変更を反映する */
        void PrepareFrame();
        /** \brief 共通Menu、DockSpace、登録Panelを描画する */
        void Draw(const InputFrame* editorInput = nullptr);
        /** \brief Context破棄前に設定と配置を保存する */
        void Shutdown();
        /** 編集値と表示状態だけを保存し、旧レイアウトのクロージャは持ち越さない。 */
        ReflectionValue CaptureForReinstancing();
        void ReleaseForReinstancing() noexcept;
        void RestoreAfterReinstancing(const ReflectionValue &snapshot);
        PanelRegistry &Panels() {
            return panels_;
        }
        PostProcessGraphDocument& RenderGraph() noexcept { return renderGraph_; }
        AnimationStudioDocument& AnimationStudio() noexcept;
        CurveEditDocument& CurveDocument() noexcept;
        AnimationRigDocument& AnimationRig() noexcept;
		void SetRenderingSettingsDrawer(std::function<void(const LocalizationService&)> drawer);
        const EditorSettingsStore::Editor& EditorPreferences() const { return settings_.editor; }
        [[nodiscard]] bool SaveRayQualityPreset(const EditorRayQuality& value) {
            const auto previous = settings_.editor.rayQualityPreset;
            settings_.editor.rayQualityPreset = value;
            if(settings_.SaveEditor()) return true;
            settings_.editor.rayQualityPreset = previous;
            return false;
        }
		MainMenuBar&					   Menu() { return menu_; }
		EditorCommandRegistry&			   Commands() { return commands_; }
		/** \brief 拡張commandの失敗も既存のログと通知へ表示する */
		void Report(const Result<void>& result, bool notify = true);
        /** \brief 候補Registryを事前検証し、Reload成功後に履歴と型情報を差し替える */
        [[nodiscard]] Result<void> StartPreparedCSharp(CSharpRuntimeSettings settings);
        [[nodiscard]] Result<void> ReloadCSharp(const std::filesystem::path& assembly, ManagedReloadState* outcome = nullptr);
        SourceCreationService& SourceCreation();
        std::shared_ptr<ContentBrowserServices> ContentServices();
        EditorSession& Session() noexcept { return session_; }
        /** \brief 非同期Compileの監視を描画から分離し、ImGui開始前の所有Threadへ接続する */
        void SetReloadPoller(std::function<void()> poller) { reloadPoller_ = std::move(poller); }
        /** \brief 起動時の拡張から所有Threadの完了監視を追加する。描画を省略しても毎frame処理する
         * \param poller Workspaceより短い寿命のcallback。監視中の追加・Workspace破棄・再入は禁止する
         */
        bool AttachGeneratedScript(std::string_view type, std::span<const PersistentId> targets, size_t generation);
        void AddFramePoller(std::function<void()> poller) { if(poller) framePollers_.push_back(std::move(poller)); }
        /** \brief 既存Commandの継続状態からBuildと両Reloadの競合を判定する。UI Thread専用 */
        [[nodiscard]] bool IsProjectOperationActive() const {
            return commands_.IsChecked("project.development") || commands_.IsChecked("project.reloadCpp") || commands_.IsChecked("project.reloadCSharp");
        }
		/** 機能の初期化時に、共通ツールバーへボタンや専用UIを登録するための窓口。 */
		EditorToolbarRegistry& Toolbar() {
			return toolbar_;
		}
		ViewportSession&	 Viewport() { return viewport_; }
        /** \brief 保存・終了の確定状態を描画側へ伝える */
        EditorDocumentService& Documents() noexcept;
		ViewportTools&		 ViewportEditor() { return viewportTools_; }
		AssetPropertyWidget& AssetEditor() { return assetEditor_; }
		/** \brief 起動時のEditor拡張から専門ページを登録する */
		PropertyCategoryRegistry& PropertyCategories() { return categories_; }

	private:
          void InitializeContentServices(const std::filesystem::path &root, const std::filesystem::path &engineRoot,
                                         const ProjectContext *project);
          size_t rigSavedRevision_ = 0;
          enum class PlayMode { Editor, SeparateWindow };
          PlayMode playMode_ = PlayMode::Editor;  //< 実行中は変更しないEditorセッション内の選択
          std::unique_ptr<AssetCatalog> levels_;  //< Asset Rootと独立したLevel保存先の一覧
          std::unique_ptr<AssetCatalog> sources_; //< Source一覧。Panelより長寿命で同じAssetCatalogの範囲検証を使う
          void RegisterCommands();
          void RegisterToolbar();
          void DrawFileDialog();
          void DrawUnsavedDialog();
          void RequestPlayStop();
          void DrawRuntimeChanges(const EditorContext& context);
          void FinishPlayStop();
          void ReportDocumentError();
          void OpenLevel(const std::filesystem::path &path);
          void RememberLevel(const std::filesystem::path &path);
          void ApplyUserSettings();
          void SynchronizeDocument();
          EditorSession &session_;              //< Application所有
          TypeRegistry types_;                  //< Runtime型情報
          PropertyDrawerRegistry drawers_;      //< UI型別描画
          PropertyCategoryRegistry categories_; //< Panelより長寿命の専門ページ登録情報
          AssetPropertyWidget assetEditor_;     //< Asset PickerとプレビューUI
          PropertyEditService runtimeProperties_;
          bool showRuntimeChanges_ = false, confirmPlayStop_ = false, resumePlayOnCancel_ = false;
          bool exitAfterPlay_ = false;
          size_t runtimeEpoch_ = 0;
          std::string runtimeChangeSearch_;
          PropertyEditService properties_;      //< 操作履歴
          SceneEditService sceneEdits_;         //< 原子的な構造編集
          EditorDocumentService documents_;     //< 保存・切替・終了の進行
          NotificationService notifications_;   //< 操作結果の表示
          ViewportTools viewportTools_;         //< 編集CameraとGizmo、CPU picking
          LocalizationService text_;            //< UTF-8辞書
          EditorSettingsStore settings_;        //< scope別設定
        std::function<void(const LocalizationService&)> renderingSettingsDrawer_;
          EditorCommandRegistry commands_;      //< Menuの操作窓口
          EditorToolbarRegistry toolbar_;       //< コマンドボタンと機能別UIの登録先
          ConsoleService console_;              //< 登録済みConsoleのみ
          AnimationStudioDocument animationStudio_;
          CurveEditDocument curveDocument_;  //< Curve draftはpanelを閉じても保持する
          AnimationRigDocument rigDocument_; //< Rig/Layer draftと共通履歴
          bool rigExitRequested_ = false, rigExitApproved_ = false;
          std::optional<std::filesystem::path> pendingCurve_;           //< 内容を破棄せずpanelへ開く要求を渡す
          bool switchNotified_ = false;
          std::optional<std::filesystem::path> pendingPrefab_; //< Panel描画を終えてから開くPrefab
          // 空キーをSceneに予約し、無名の新規Sceneもファイルに書かずに退避する。
          struct ParkedWorld {
              std::unique_ptr<LevelDocument> document;
              SelectionService selection;
              EditorHistory history;
              PersistentId previewCamera;
              bool dirty = false;
              Vector3 eye;
              float yaw = 0, pitch = 0;
          };
          std::map<std::filesystem::path, ParkedWorld> worlds_;
          std::vector<std::filesystem::path> prefabTabs_;
          std::filesystem::path currentWorld_, closePrefab_;
          bool exitAfterPrefabs_ = false;
          void SwitchWorld(const std::filesystem::path& key);
          std::optional<std::filesystem::path> pendingInputAsset_; //< Panel描画後に開き、Browser走査中のdocument交換を避ける。
          bool curveExitRequested_ = false, curveExitApproved_ = false; //< hidden panelの未保存も確認する
          bool componentPreview_ = false;                               //< Crossfade専用previewも複製Worldを使用する
          PostProcessGraphDocument renderGraph_;
          std::shared_ptr<ContentBrowserServices> contentBrowser_; //< 共有する文書・Collection・index。Panelより長寿命
          std::shared_ptr<SourceCreationService> sourceCreation_;  //< BrowserとProject generatorの共有接続
          CollisionLayerEditor collisionLayers_;                   //< Levelと独立したProject共通設定・履歴
          std::function<void()> reloadPoller_; //< Workspace寿命の監視callback。Shutdown / patch前に解除する
          std::vector<std::function<void()>>
              framePollers_;                     //< 拡張初期化時だけ登録する。旧コードとworkerの所有をpatch前に解除する
          // パネルの生成・破棄と独立してタブの順序と選択を保持する。
          // Registryへの問い合わせはOpen時だけ行い、毎フレームのファイル走査を避ける。
          std::map<std::filesystem::path, std::string> workspaceIds_;
          std::filesystem::path WorkspaceFile(const std::filesystem::path& file);
          std::vector<std::filesystem::path> materialTabs_;
          std::filesystem::path activeMaterial_, closingMaterial_;
          std::string activeEditor_, workspaceSuffix_;
          bool studioTab_ = false, exitAfterMaterials_ = false;
          std::vector<std::string> studioTabs_;
          void DrawWorkspaceBar();
          void RestoreWorkspacePanels(const std::filesystem::path& previous, const std::string& previousSuffix);
          bool WorldSwitchBlocked() const;
          PanelRegistry panels_;                 //< Panel所有
          std::unique_ptr<EditorPluginService> editorPlugins_;
          MainMenuBar menu_;                     //< メニュー描画
          DockingLayout layout_;                 //< 配置永続化
          ViewportSession viewport_;             //< 接続未設定ならDisconnected表示
          std::unique_ptr<AssetCatalog> assets_; //< ファイル閲覧サービス
          std::shared_ptr<BufferedLogBuffer> logs_; //< ログSinkと寿命共有
          ILogSink *logSink_ = nullptr;             //< Logger所有、終了時に同期解除する識別参照
          std::vector<std::string> recent_;         //< session内の最近使ったLevel
          std::array<char, 1024> filePath_{};       //< Path dialog入力
          std::string fileOperation_;               //< open/saveAs要求
          std::string lastDocumentError_;           //< 同じエラーの通知連打を防ぐ
          size_t generation_ = 0, revision_ = 0;    //< document切替と編集の同期
          size_t toolbarLayoutRevision_ = 0;        //< 個人設定へ保存したツールバー配置の更新番号
          bool settingsChanged_ = true;             //< 次frame先頭でUI設定を適用する
          float dpiScale_ = 1;                      //< 手動UI倍率と独立したOS倍率
          bool showAbout_ = false;                  //< About modal要求
          bool initialized_ = false;                //< 部分初期化時の終了処理を保護
          PersistentId previousSelection_;          //< 選択変更時にプロパティ操作を確定する
    };
} // namespace NexusEngine
