#pragma once
#include "TerminalBackend.h"
#include "ThirdParty/libvterm/include/vterm.h"
#include <deque>
#include <vector>

namespace NexusEngine {
/// libvtermが管理する画面・カーソル・VT状態にスクロールバックを加える。
class TerminalBuffer final {
public:
    TerminalBuffer();
    ~TerminalBuffer();
    TerminalBuffer(const TerminalBuffer&) = delete;
    void Feed(std::string_view bytes);
    void Resize(int columns, int rows);
    void Clear();
    void SetScrollback(int limit);
    int Columns() const;
    int Rows() const;
    int History() const;
    VTermScreenCell Cell(int row, int column) const;
    std::string Line(int row, int first = 0, int last = -1) const;
    VTermPos Cursor() const;
    VTermColor Color(VTermColor color) const;
    static std::string Glyph(const VTermScreenCell& cell);
    static void AppendUtf8(std::string& text, uint32_t codepoint);

    VTerm* vt = nullptr; // キー、貼り付け、フォーカス通知もVTの現在のモードで符号化する。
    std::string directoryHint;
    int cursorShape = 1;
    bool cursorVisible = true;
    bool cursorBlink = true;
    bool alternate = false;
    unsigned long long pushed = 0; // 上限に達してからも閲覧中の行の移動量を求められる。
private:
    void Trim();
    VTermScreen* screen_ = nullptr;
    std::deque<std::vector<VTermScreenCell>> history_;
    std::string osc_;
    int scrollback_ = 3000;
};

/// シェルのプロセス、画面、作業ディレクトリを一つのセッションとして更新する。
class TerminalSession final {
public:
    TerminalSession(unsigned id, TerminalShell shell, std::filesystem::path directory);
    void Update(int scrollback);
    void Resize(int columns, int rows);
    void Paste(std::string_view text);

    unsigned id;
    TerminalShell shell;
    std::filesystem::path directory;
    TerminalBuffer buffer;
    TerminalBackend backend;
    bool receivedOutput = true;
};

/// 表示中のセッションに依存せず入力・出力・終了処理を進める。
class TerminalSessionManager final {
public:
    TerminalSession& Start(TerminalShell shell, const std::filesystem::path& directory);
    void Close(unsigned id);
    void Update(int scrollback);
    TerminalSession* Find(unsigned id) const;
    std::vector<std::unique_ptr<TerminalSession>> sessions;
private:
    unsigned nextId_ = 1;
    std::vector<std::unique_ptr<TerminalSession>> closing_;
};
}
