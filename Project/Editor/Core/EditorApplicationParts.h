#pragma once

#include "EditorApplication.h"

namespace NexusEngine {
    /** 起動時のCPU資源準備と、描画基盤からWorkspaceまでの初期化順序を管理する。 */
    class EditorStartup final {
    public:
        /** \brief 指定したLevelとCPUアセットを準備する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param assetDirectory アセットのルート。
         * \param startupLevel 起動時に開くLevel。
         * \return 準備結果。
         */
        static Result<void> CreateScene(EditorApplication& app, const std::filesystem::path& assetDirectory, const std::filesystem::path& startupLevel);
        /** \brief 描画基盤とWorkspaceを依存順に初期化する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param context ホストの描画初期化情報。
         * \return 初期化結果。
         */
        static Result<void> Initialize(EditorApplication& app, const GraphicsRenderExtensionContext& context);
        /** \brief Workspaceを構築してパネルと描画基盤を接続する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param dpiScale 初期のDPI倍率。
         * \return 各サービスの接続結果。
         */
        static Result<void> BuildWorkspace(EditorApplication& app, float dpiScale);
    };

    /** 描画フレームに使うシーン、ビューポートと描画資源を準備する。 */
    class EditorRenderPreparation final {
    public:
        /** \brief 描画用snapshotと描画資源を準備する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param width 描画幅。
         * \param height 描画高さ。
         * \return 描画準備の結果。
         */
        static Result<void> Prepare(EditorApplication& app, uint32_t width, uint32_t height);
    };

    /** Studioとシーンカメラのプレビューを共有の描画ターゲットへ接続する。 */
    class EditorPreviewExtraction final {
    public:
        /** \brief Studioの専用Levelからプレビュー用snapshotを抽出する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param studioLevel 抽出対象。非表示時は nullptr。
         * \return 専用カメラが使える場合は true。
         */
        static bool ExtractStudio(EditorApplication& app, Level* studioLevel);
        /** \brief 描画資源の状態に応じて共有ターゲットへプレビューを接続する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param extracted 主シーンの抽出が成功したか。
         * \param studioExtracted Studioの抽出が成功したか。
         * \return プレビュー資源の準備結果。
         */
        static Result<void> PrepareCamera(EditorApplication& app, bool extracted, bool studioExtracted);
    };

    /** レンダリング設定UIと主カメラの競合診断を担当する。 */
    class EditorRendererDiagnostics final {
    public:
        /** \brief 描画設定とレンダラー診断を描画する。
         * \param app Editorのセッションと描画資源の所有者。
         */
        static void DrawRenderingSettings(EditorApplication& app, const LocalizationService& text);
        [[nodiscard]] static Result<void> ApplyRayBudgets(EditorApplication& app, const EditorRayBudgets& budgets);
        [[nodiscard]] static std::optional<EditorRayBudgets> CurrentRayBudgets(const EditorApplication& app);
        /** \brief 有効な主カメラの重複を診断する。
         * \param app Editorのセッションと描画資源の所有者。
         * \param preview 現在描画対象になっているLevel。
         */
        static void CheckPrimaryCameras(EditorApplication& app, Level& preview);
    };
} // namespace NexusEngine
