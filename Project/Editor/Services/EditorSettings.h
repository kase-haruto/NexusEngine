#pragma once
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>
#include "ToolbarLayout.h"
#include "EditorRayQualityPreset.h"
#include "Terminal/TerminalSettings.h"
#include "Runtime/Application/ProjectSettings.h"

namespace NexusEngine {
// Existing environment overrides are process-local QA controls; a missing or malformed override uses the project preference.
struct EditorRetainedPreparationMode final {
    bool draw = false;
    bool requests = false;
    [[nodiscard]] static constexpr EditorRetainedPreparationMode Resolve(bool projectOptIn,
        std::optional<bool> drawOverride, std::optional<bool> requestsOverride) noexcept {
        return {drawOverride.value_or(projectOptIn), requestsOverride.value_or(projectOptIn)};
    }
    constexpr bool operator==(const EditorRetainedPreparationMode&) const noexcept = default;
    // A true result requires a cold boundary before either cache is used again.
    constexpr bool Update(const EditorRetainedPreparationMode next) noexcept {
        if (*this == next) return false;
        *this = next;
        return true;
    }
};
/*-----------------------------------------------------------------------------------------
 * EditorSettingsStore
 * - User / Editor / Project設定の保存先と永続化を管理する
 * - UI、Runtime World、ImGuiの状態は所有しない
 *---------------------------------------------------------------------------------------*/
class EditorSettingsStore final {
public:
    struct User {
        std::string language = "en"; //< 翻訳言語
        TerminalSettings terminal;
        std::string theme = "Dark"; //< UI配色
        float fontSize = 18; //< 論理フォントサイズ
        float uiScale = 1; //< UI倍率
        bool autoSaveLayout = true; //< 終了時に配置を保存する
        std::string workspace = "General"; //< 個人の名前付き配置
        std::map<std::string, bool> panels; //< 安定Panel IDごとの表示状態
        std::map<std::string, std::string> contentBrowser; //< Project rootで区別したBrowser個人設定
        std::vector<std::string> componentFavorites; //< 型IDだけを保存する個人用Component Browserのお気に入り
        std::vector<std::string> recentLevels; //< 個人の最近使ったLevel、最大10件
        // セクションの安定IDをキーとして、個人用のツールバー配置を保存する。
        ToolbarOffsets toolbarOffsets;
        ToolbarPlacements toolbarPlacements; //< リサイズで自動折返し位置が変わっても手動配置の行と端の距離を保つ
    } user;
    struct Editor {
        std::string giMode = "Off"; //< Off / DDGI / RTGI / Baked
        EditorRayQuality rayQualityPreset; // Empty for all existing projects: preserves authored and live settings.
        bool grid = true; //< Grid表示
        bool gizmo = true; //< トランスフォームGizmo表示
        bool viewport = true; //< Viewport初期表示
        // CPU-only Editor viewport experiments. Missing or malformed configuration leaves them off.
        bool experimentalShadowDrawConstantVaReuse = false;
        bool experimentalMeshletBindingReuse = false;
        bool experimentalRetainedRenderPreparation = false;
        bool tripleBuffering = false; //< 既存末尾パディングに置く。次回起動で使用する共有表示設定。
        bool displayVSync = true; //< 起動時の垂直同期。セッション中の一時上書きとは別。
        bool ResetExperimentalCpuOptimizations() noexcept {
            const bool changed = experimentalShadowDrawConstantVaReuse || experimentalMeshletBindingReuse ||
                experimentalRetainedRenderPreparation;
            experimentalShadowDrawConstantVaReuse = false;
            experimentalMeshletBindingReuse = false;
            experimentalRetainedRenderPreparation = false;
            return changed;
        }
    } editor;
    using Project = ProjectSettings;
    Project project;
    /** \brief Project→Editor→Userの順で既定値へ上書きする */
    void Load(const std::filesystem::path& projectRoot, const ProjectContext* context = nullptr);
    /** \brief 個人設定のみ保存する。失敗時は旧ファイルを保持する */
    [[nodiscard]] bool SaveUser() const;
    /** \brief プロジェクト共有設定を明示的に保存する */
    [[nodiscard]] bool SaveProject() const;
    /** \brief エディタ動作設定を明示的に保存する */
    [[nodiscard]] bool SaveEditor() const;
    /** \brief プロジェクト共有のバックバッファ数を保存し、成功時だけ設定値を更新する。 */
    [[nodiscard]] bool SetTripleBuffering(bool enabled);
    [[nodiscard]] bool SetDisplayVSync(bool enabled);
    [[nodiscard]] const std::filesystem::path& UserDirectory() const { return userDirectory_; }
    const std::filesystem::path &ProjectDirectory() const noexcept;

  private:
    std::filesystem::path descriptorFile_; //< Descriptor起動時の保存対象。旧起動では空
    std::string projectId_; //< 保存前にProjectの同一性を確認する識別子
    std::filesystem::path userDirectory_; //< LOCALAPPDATA/NexusEngine/Editor
    std::filesystem::path projectDirectory_; //< ProjectRoot/Config
};
}
