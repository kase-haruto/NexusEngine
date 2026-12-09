#pragma once
#include "Editor/Gui/ComponentBrowser/AddComponentWindow.h"
#include "IEditorPanel.h"
#include "Editor/Gui/ContentBrowser/ContentBrowserPanel.h"
#include "Editor/Services/ConsoleService.h"
#include "Editor/Services/AssetCatalog.h"
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/EditorSettings.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Gui/ViewportTools.h"
#include "Editor/Gui/ViewportChrome.h"
#include "Foundation/Logging/BufferedLogSink.h"
#include <array>
#include <filesystem>

namespace NexusEngine {
class GitService;

// Engine同梱のガイドを表示する。外部アプリやインターネット接続を必要としない。
class EditorIconGuidePanel final : public IEditorPanel {
public:
    explicit EditorIconGuidePanel(std::filesystem::path file) : file_(std::move(file)) {}
    std::string_view Id() const noexcept override { return "EditorIconGuide"; }
    std::string_view TitleKey() const noexcept override { return "help.iconGuide"; }
    std::array<float, 2> InitialSize() const noexcept override { return {760, 640}; }
    void Draw(const EditorContext& context) override;
private:
    std::filesystem::path file_;
    std::string contents_;
    bool loaded_ = false;
};
/*-----------------------------------------------------------------------------------------
 * OutputLogPanel
 * - 上限付きログsnapshotの表示、検索、copyを担当する
 * - Loggerの配送threadでImGuiを呼ばない
 *---------------------------------------------------------------------------------------*/
class OutputLogPanel final : public IEditorPanel {
public:
    explicit OutputLogPanel(std::shared_ptr<BufferedLogBuffer> buffer) : buffer_(std::move(buffer)) {}
    std::string_view Id() const noexcept override { return "OutputLog"; }
    std::string_view TitleKey() const noexcept override { return "panel.log"; }
    void Draw(const EditorContext& context) override;
private:
    std::shared_ptr<BufferedLogBuffer> buffer_; //< Loggerと共有する値バッファ
    std::array<bool, 7> levels_{true, true, true, true, true, true, true}; //< レベルfilter
    std::string search_; //< 共通SearchBarのUTF-8検索入力
    bool matchCase_ = false;
    std::string selectedRecord_; //< 選択時の値を保持し、ログ追加・リングバッファ更新で別ログへずれない。
    size_t visibleRecords_ = 0;
    bool autoScroll_ = true; //< 最下部に追従する
    uint64_t logRevision_ = 0; //< 最後に取り込んだログ番号
    std::vector<OwnedLogRecord> records_; //< 変更時だけ取得するsnapshot
    struct Line {
        std::string text;
        LogLevel level;
        size_t record; //< 整形済みrecordのindex。複数行本文を行数分コピーしない。
    };
    std::vector<std::string> displayRecords_; //< 一致したrecordを一件につき一度だけ整形・保持する。
    std::vector<Line> lines_; //< filter適用済みの整形行と重要度
    std::string filterKey_; //< 検索・level・言語のcache識別子
};
/*-----------------------------------------------------------------------------------------
 * TerminalPanel
 * - 既存dock内で対話シェルとエンジン固有コマンドを切り替える
 *---------------------------------------------------------------------------------------*/
class TerminalPanel final : public IEditorPanel {
public:
    explicit TerminalPanel(ConsoleService& console);
    TerminalPanel(ConsoleService& console, EditorSettingsStore& settings, std::filesystem::path root,
                  std::filesystem::path engine, std::shared_ptr<GitService> git);
    ~TerminalPanel() override;
    std::string_view Id() const noexcept override { return "Terminal"; }
    std::string_view TitleKey() const noexcept override { return "panel.terminal"; }
    bool IsScrollable() const noexcept override;
    void Draw(const EditorContext& context) override;
    void Tick();
    bool CapturesKeyboard() const;
private:
    struct ShellUi;
    void DrawEngineConsole(const EditorContext& context);
    void UpdateSuggestions(std::string_view input);
    ConsoleService& console_; //< host所有
    std::unique_ptr<ShellUi> shell_;
    bool capturesKeyboard_ = false;
    std::array<char, 512> input_{}; //< 入力上限
    std::deque<std::string> output_; //< 最大256出力
    int historyIndex_ = -1; //< -1は新規入力
    bool scrollToBottom_ = false;
    bool focusInput_ = false;
    std::vector<std::string> suggestions_;
    std::string suggestionPrefix_, pendingCompletion_;
    int suggestionIndex_ = 0;
    bool suggestionsOpen_ = false, scrollToSuggestion_ = false;
};
/// アクティブなTerminalセッションのリポジトリ変更状況を表示する。
class GitChangesPanel final : public IEditorPanel {
public:
    explicit GitChangesPanel(std::shared_ptr<GitService> git);
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    bool IsScrollable() const noexcept override;
    void Draw(const EditorContext& context) override;
    void Tick();
private:
    std::shared_ptr<GitService> git_;
    std::filesystem::path repository_;
    std::string message_, diffPath_, fullDiffCommand_;
    std::string discardPath_;
    bool viewingDiff_ = false;
    bool waitingCommit_ = false;
    bool viewingBranches_ = false;
    bool viewingStashes_ = false;
    bool stashUntracked_ = false;
    std::string branchDraft_, stashMessage_, selectedStash_;
};
/*-----------------------------------------------------------------------------------------
 * PreferencesPanel
 * - カテゴリ別のUser/Editor設定UI。保存処理はStore/hostへ委譲する
 *---------------------------------------------------------------------------------------*/
class PreferencesPanel final : public IEditorPanel {
public:
    PreferencesPanel(EditorSettingsStore& settings, std::function<void()> changed,
        std::function<void(const LocalizationService&)> rendering);
    std::string_view Id() const noexcept override { return "Preferences"; }
    std::string_view TitleKey() const noexcept override { return "edit.preferences"; }
    std::array<float, 2> InitialSize() const noexcept override;
    void Draw(const EditorContext& context) override;
private:
    int category_ = 0;
    EditorSettingsStore& settings_; //< host所有
    std::function<void()> changed_; //< 次frameのstyle適用と保存要求
    std::function<void(const LocalizationService&)> rendering_;
};
/*-----------------------------------------------------------------------------------------
 * ViewportPanel
 * - 表示領域、画像、入力とResize通知のみを管理する
 * - Process起動、通信実装、GPU資源生成は担当しない
 *---------------------------------------------------------------------------------------*/
class PlaceActorsPanel final : public IEditorPanel {
public:
    std::string_view Id() const noexcept override { return "PlaceActors"; }
    std::string_view TitleKey() const noexcept override { return "panel.placeActors"; }
    bool IsScrollable() const noexcept override { return false; }
    void Draw(const EditorContext& context) override;

private:
    enum class Density { Compact, Standard, Spacious };
    Density density_ = Density::Compact;
    std::string category_ = "all";
    std::string_view selectedActor_;
    std::string search_;
    std::vector<std::string_view> favorites_;
};

class ViewportPanel final : public IEditorPanel {
public:
    ViewportPanel(ViewportSession& session, ViewportTools& tools, std::shared_ptr<BufferedLogBuffer> logs = {})
        : session_(session), tools_(tools), logs_(std::move(logs)) {}
    std::string_view Id() const noexcept override { return "Viewport"; }
    std::string_view TitleKey() const noexcept override { return "panel.viewport"; }
    /** 映像は表示領域へ合わせるため、パネル自体のスクロールは使用しない。 */
    bool IsScrollable() const noexcept override {
        return false;
    }
    void Draw(const EditorContext& context) override;
private:
    ViewportSession& session_; //< host所有
    bool DrawContextMenu(const EditorContext& context);
    void DrawPlacement(const EditorContext& context, ImVec2 origin, ImVec2 size);
    bool placementCancelled_ = false;
    AddComponentWindow componentBrowser_;
    ViewportTools& tools_; //< host所有。GPUへ直接アクセスしない
    ViewportToolShelf toolShelf_; //< Viewport内部の小領域だけを使うTool選択UI
    std::shared_ptr<BufferedLogBuffer> logs_;
    uint64_t logRevision_ = 0;
    std::vector<OwnedLogRecord> records_;
};
}
