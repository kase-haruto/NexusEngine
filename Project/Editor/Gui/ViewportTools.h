#pragma once
#include "Editor/Services/ViewportToolRegistry.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Services/TransformGizmoTransaction.h"
#include "Foundation/Reflection/ReflectionValue.h"
#include "Graphics/Model/ModelAssetData.h"
#include "Graphics/Model/ModelInstance.h"
#include "Graphics/Renderer/RenderScene.h"
#include <optional>

namespace NexusEngine {
    class EditorToolbarRegistry;
	/*-----------------------------------------------------------------------------------------
	 * ViewportTools
	 * - 編集専用Camera、CPU picking、ImGuizmoによるLocal操作を提供する
	 * - GPU資源は所有せず、値編集はPropertyEditServiceへ渡す
	 *---------------------------------------------------------------------------------------*/
	class ViewportTools final {
	public:
		ViewportTools(EditorSession& session, PropertyEditService& properties);
		/** \brief CPU Geometryの寿命を借用し、meshの境界を一度だけ計算する */
		void SetModel(const ModelAssetData& model, const ModelInstance& pose);
		/** \brief 編集時とPlay中のエディター視点で描画Cameraを上書きする */
		void Prepare(RenderScene& frame, float aspect);
        bool IsObservingPlay() const noexcept;
        /** \brief 現在の編集Cameraから行列を求める。位置・回転には触れない */
        std::optional<RenderCamera> ResolveEditCamera(float aspect) const;
		/** \brief 正規化Viewport座標からCamera/Light/環境アイコン、または最近傍の三角形を選択する */
		bool Pick(float x, float y, bool toggle, bool additive = false);
        /** 選択を変えずに対象を調べる。右クリックで既存の複数選択を維持するために使う。 */
        PersistentId HitTest(float x, float y) const;
        struct SurfaceHit {
            Vector3 position;
            Vector3 normal;
            float distance;
            EntityId entity;
            uint32_t meshIndex;
            SubmeshKey part; //< GPU統合前のモデル内番号

        };
        std::optional<SurfaceHit> QuerySurface(float x, float y, bool selectableOnly = false) const;
        void SetSubmeshMode(bool enabled);
        bool SubmeshMode() const;
        void DrawDebugText(float x, float y, float width, float height, const LocalizationService& text) const;
        void RecordFrameTiming(float frame, float update, float render) noexcept;
        /** ドロップ位置で対象を再確認し、選択と履歴を同じ範囲へ適用する。 */
        bool AssignDroppedMaterial(float x, float y, const std::string& reference);
        bool EditSelectedSubmesh(const std::string& reference);
        struct PlacementPose {
            Vector3 contact, position, normal;
            Quaternion rotation;
        };
        std::optional<PlacementPose> ResolvePlacement(float x, float y, Vector3 halfExtent, bool surfacePlacement) const;
        void DrawPlacementMarker(const PlacementPose& pose, Vector3 halfExtent, float x, float y,
            float width, float height) const;
        bool SelectRectangle(float left, float top, float right, float bottom, bool additive = false, bool toggle = false);
        std::optional<std::array<float, 2>> TakeContextClick();
		/** \brief 選択の境界へ編集Cameraを寄せる */
		void FocusSelection();
		/** \brief 主選択の表示形状の中心とEntityの軸/scaleからGizmo行列を作る。形状がなければEntity原点 */
		std::optional<Matrix4x4> GetSelectionPivot() const;
		/** \brief Toolの記述と既存Commandの登録先。拡張側もPanelを変更せず追加できる */
		ViewportToolRegistry& ToolRegistry() noexcept { return toolRegistry_; }
		/** \brief 独自Toolを登録する。選択確定・ギズモ停止はControllerが行い、その後activateを呼ぶ */
		bool RegisterTool(ViewportToolDescriptor tool, std::function<void()> activate = {});
		/** \brief 座標系・Snap・視点・表示だけをHeaderへ描画する */
        void RegisterToolbar(EditorToolbarRegistry& toolbar, std::function<bool()> visible = {});
        void UpdateDiagnostics(const LocalizationService& text);
		/** Viewport画像の後に、入力処理・ガイド・ギズモを描画する。 */
		void DrawOverlay(float x, float y, float width, float height, bool inputBlocked = false);
		int	 PreviewSize() const noexcept { return previewSize_; }
		bool ShowDiagnostics() const noexcept { return showDiagnostics_; }
		/** \brief ImGuizmoの操作中はWorkspaceの自動確定・Shortcutを抑止する */
		bool IsManipulating() const { return gizmo_.IsActive(); }
		void SetGizmoVisible(bool visible) { gizmoVisible_ = visible; }
		/** \brief Panelが閉じられた場合もrelease/cancelを完了する */
		void			CompleteInteraction();
		ReflectionValue CaptureForReinstancing();
		void			RestoreAfterReinstancing(const ReflectionValue& snapshot);

	private:
        // GizmoやGPU参照を複製せず編集カメラの値だけを退避する。
        friend class EditorWorkspace;
        std::optional<std::pair<Vector3, Vector3>> ViewRay(float x, float y) const;
        void DrawColliderGuides(float x, float y, float width, float height);
        bool submeshMode_ = false;
        std::optional<SubmeshKey> selectedPart_;
        PersistentId partOwner_{};
        size_t partGeneration_ = 0;
        int colliderDisplay_ = 2; //< 0:非表示、1:選択のみ、2:全体(既定)。Levelの保存値は変更しない。
        bool disabledColliders_ = false;
        bool placementSurfaceSnap_ = true, placementAlignNormal_ = false, placementBounds_ = true;
        float placementOffset_ = 0.f, placementDistance_ = 10.f;
        std::vector<EntityId> colliderSelection_;
        std::vector<DebugDrawLine> colliderLines_; //< ImGuiへ投影する値snapshot。Scene/Joltを借用しない。
        std::string colliderLimitText_ = "Collider preview: line limit reached";
        std::string colliderSkippedText_ = "Collider preview: invalid shape or missing collision mesh";
        void DrawToolbarTools(const LocalizationService& text);
        void DrawSubmeshSetting(const LocalizationService& text);
        void DispatchToolShortcuts();
		void DrawSetting(const LocalizationService& text, int item);
		void ActivateTool(const std::string& id, int transformMode);
		ViewportToolRegistry toolRegistry_;
		std::string activeTool_ = "viewport.translate"; //< Tool選択とTransformモードの対応はControllerが管理する
		struct CameraGuide {
			EntityId			   entity;
			Matrix4x4			   world;
			std::array<Vector3, 8> corners;
			float				   symbolScale = 1;
		};
		void					 PrepareCameraGuides(float aspect);
		std::vector<CameraGuide> cameraGuides_;
		void					 DrawSceneGuides(float x, float y, float width, float height);
		float					 viewportWidth_ = 0, viewportHeight_ = 0;
		struct Bounds {
			Vector3 low, high;
			bool	valid = false;
		};
		/** \brief NodeのOffsetを含むEntity空間の境界。World AABBを中心にして回転中にpivotをずらさない */
		std::optional<Bounds>	  GetEntityLocalBounds(Entity entity) const;
		EditorSession&			  session_;								 //< Worldと選択を借用する
		PropertyEditService&	  properties_;							 //< Gizmoの一操作を履歴へまとめる
		const ModelAssetData*	  model_ = nullptr;						 //< Application所有
		const ModelInstance*	  pose_	 = nullptr;						 //< Application所有
		const RenderScene*		  frame_ = nullptr;						 //< 次のPrepareまで有効なsnapshot
		std::vector<std::vector<Bounds>> triangleBlocks_; //< 静的メッシュの64三角形単位の境界
		std::vector<Bounds>		  bounds_;								 //< meshごとのLocal AABB
		Vector3					  position_{0, 2, -10};					 //< 保存Sceneに含めない編集Camera位置
		float					  yaw_ = 0, pitch_ = 0;					 //< 編集Cameraの回転（radian）
		size_t					  generation_ = static_cast<size_t>(-1); //< Document変更時にCameraを初期化する
		int						  mode_		  = 0;						 //< 0:移動、1:回転、2:拡縮
		bool					  localSpace_ = true, snapping_ = false, guidesVisible_ = true, showDiagnostics_ = true;
        bool showPerformanceStats_ = false, showDebugMessages_ = true;
        float timingWindow_ = 0.f, updateWindow_ = 0.f, renderWindow_ = 0.f;
        unsigned timingFrames_ = 0;
        std::array<float, 3> frameStats_{}; // FPS, Update CPU ms, Render CPU ms
		std::array<float, 3>	  snapSteps_{.5f, 15.0f, .1f};
        std::optional<uint64_t> observerPlayEpoch_; //< 視点切り替えは現在のPlayセッションだけに適用する。
		float					  cameraSpeed_ = 10, fieldOfView_ = 60;
		int						  previewSize_	= 1;	 //< 小・中・大の表示サイズ。描画解像度と構図は固定
		bool					  navigating_	= false; //< RMB dragのcapture状態
        bool rightPressed_ = false, rightDragged_ = false, panning_ = false;
        bool marqueePending_ = false, marqueeSelecting_ = false, marqueeAdditive_ = false, marqueeToggle_ = false;
        std::array<float, 2> marqueeStart_{};
        std::vector<PersistentId> marqueeBefore_;
        size_t marqueeGeneration_ = 0;
        int selectionFrame_ = -1;
        std::optional<std::array<float, 2>> contextClick_;
		bool					  gizmoVisible_ = true;
		TransformGizmoTransaction gizmo_;						//< ImGuizmoの一操作とLocal TRS履歴の接続
		bool					  blockedUntilRelease_ = false; //< Escape取消直後の同じmouse pressで再開しない
		bool					  gizmoRejected_	   = false; //< TRSで表せない操作をViewportへ通知する
		bool					  gizmoOwnsMouse_	   = false; //< Gizmoが掴んだpressをrelease/取消までScene pickingへ渡さない
	};
} // namespace NexusEngine
