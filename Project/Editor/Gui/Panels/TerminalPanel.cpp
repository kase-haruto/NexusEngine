#include "UtilityPanels.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/Terminal/GitService.h"
#include "Editor/Services/Terminal/TerminalSession.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <map>

namespace NexusEngine {
namespace {
namespace fs = std::filesystem;

const char* Local(const EditorContext& context, const char* en, const char* ja) {
    return context.text.Language() == "ja" ? ja : en;
}

const char* ShellName(TerminalShell shell) {
    constexpr const char* names[] = {"Command Prompt", "PowerShell", "Git Bash", "Engine Console"};
    return names[static_cast<int>(shell)];
}

// Git Bashへ貼り付ける引数を一つに保つ。引用符や空白を含むパスもそのまま渡す。
std::string BashArgument(std::string_view value) {
    std::string quoted = "'";
    for (const char ch : value) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted += ch;
        }
    }
    return quoted + "'";
}

std::string PathText(const fs::path& path) {
    const auto bytes = path.u8string();
    return std::string(bytes.begin(), bytes.end());
}

std::string SessionName(const TerminalSession& session) {
    return std::string(ShellName(session.shell)) + " " + std::to_string(session.id);
}

const char* ShellCaption(TerminalShell shell) {
    constexpr const char* names[] = {"cmd", "PowerShell", "bash", "Engine Console"};
    return names[static_cast<int>(shell)];
}

void ToolbarSymbol(std::string_view symbol, const ImVec2& center, ImU32 color) {
    auto* draw = ImGui::GetWindowDrawList();
    const auto point = [&](float x, float y) { return ImVec2(center.x + x, center.y + y); };
    const auto line = [&](float x, float y, float endX, float endY) {
        draw->AddLine(point(x, y), point(endX, endY), color, 1.4f);
    };
    if (symbol == "||") {
        draw->AddRect(point(-6, -5), point(6, 5), color, 2);
        line(0, -4, 0, 4);
    } else if (symbol == "...") {
        for (float x : {-4.0f, 0.0f, 4.0f}) {
            draw->AddCircleFilled(point(x, 0), 1.1f, color);
        }
    } else if (symbol == "CLR") {
        line(-6, 1, 1, -6);
        line(1, -6, 6, -1);
        line(6, -1, 0, 5);
        line(0, 5, -2, 5);
        line(-2, 5, -6, 1);
        line(-3, -2, 3, 4);
        line(0, 5, 7, 5);
    } else if (symbol == "branch") {
        line(-4, -3, -4, 3);
        line(-3, 1, 4, -2);
        draw->AddCircle(point(-4, -5), 2, color);
        draw->AddCircle(point(-4, 5), 2, color);
        draw->AddCircle(point(5, -3), 2, color);
    } else if (symbol == "shell") {
        draw->AddRect(point(-7, -5), point(7, 5), color, 2);
        line(-4, -2, -1, 0);
        line(-1, 0, -4, 2);
        line(1, 2, 4, 2);
    } else if (symbol == "v") {
        line(-4, -2, 0, 2);
        line(0, 2, 4, -2);
    } else if (symbol == "Fetch" || symbol == "Down" || symbol == "Up") {
        const float direction = symbol == "Up" ? -1.0f : 1.0f;
        line(0, -5 * direction, 0, 4 * direction);
        line(-4, 0, 0, 4 * direction);
        line(0, 4 * direction, 4, 0);
        if (symbol == "Fetch") {
            line(-5, 7, 5, 7);
        }
    }
}

bool Tool(const char* icon, const char* id, const char* description, const char* texture = nullptr) {
    ImGui::PushID(id);
    const float side = ImGui::GetFontSize();
    const auto* image = texture ? UI::FindEditorIcon(texture) : nullptr;
    const auto symbol = std::string_view(icon);
    const bool custom = symbol == "||" || symbol == "..." || symbol == "CLR" || symbol == "branch" ||
        symbol == "shell" || symbol == "v" || symbol == "Fetch" || symbol == "Down" || symbol == "Up";
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
    const float width = ImGui::GetFrameHeight();
    const bool clicked = ImGui::Button(image || custom ? "##icon" : icon, {width, width});
    ImGui::PopStyleColor();
    const auto min = ImGui::GetItemRectMin();
    const auto size = ImGui::GetItemRectSize();
    const ImVec2 center{min.x + size.x * 0.5f, min.y + size.y * 0.5f};
    if (image) {
        const float half = side * 0.5f;
        const auto region = UI::ResolveEditorIconRegion(*image, side);
        ImGui::GetWindowDrawList()->AddImage(*image, {center.x - half, center.y - half},
            {center.x + half, center.y + half}, region.uv0, region.uv1, ImGui::GetColorU32(region.monochrome ? region.tint : ImGui::GetStyleColorVec4(ImGuiCol_Text)));
    } else if (custom) {
        ToolbarSymbol(symbol, center, ImGui::GetColorU32(ImGuiCol_Text));
    }
    ImGui::SetItemTooltip("%s", description);
    ImGui::PopID();
    return clicked;
}

struct Position {
    int row = 0, column = 0;
    auto operator<=>(const Position&) const = default;
};

struct TerminalView {
    Position anchor, end;
    int top = 0;
    int match = -1;
    int previousHistory = 0;
    unsigned long long previousPushed = 0;
    bool selection = false;
    bool follow = true;
    bool focused = false;
    bool alternate = false;
    bool find = false;
    bool focusFind = false;
    std::string query;
};

ImU32 CellColor(const TerminalBuffer& buffer, VTermColor color, bool foreground, int palette) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&color) || VTERM_COLOR_IS_DEFAULT_BG(&color)) {
        return ImGui::GetColorU32(foreground ? ImGuiCol_Text : ImGuiCol_WindowBg);
    }
    if (palette == 1 && VTERM_COLOR_IS_INDEXED(&color) && color.indexed.idx < 16) {
        constexpr ImU32 colors[] = {
            IM_COL32(36, 36, 36, 255), IM_COL32(204, 76, 84, 255), IM_COL32(120, 176, 111, 255), IM_COL32(222, 186, 115, 255),
            IM_COL32(107, 156, 228, 255), IM_COL32(190, 126, 204, 255), IM_COL32(105, 180, 183, 255), IM_COL32(205, 205, 205, 255),
            IM_COL32(108, 108, 108, 255), IM_COL32(250, 104, 111, 255), IM_COL32(159, 211, 147, 255), IM_COL32(255, 218, 150, 255),
            IM_COL32(154, 191, 255, 255), IM_COL32(229, 173, 238, 255), IM_COL32(143, 220, 220, 255), IM_COL32(255, 255, 255, 255)
        };
        return colors[color.indexed.idx];
    }
    const auto rgb = buffer.Color(color);
    return IM_COL32(rgb.rgb.red, rgb.rgb.green, rgb.rgb.blue, 255);
}

void Copy(const TerminalBuffer& buffer, const TerminalView& view) {
    if (!view.selection) {
        return;
    }
    const auto [first, last] = std::minmax(view.anchor, view.end);
    std::string text;
    for (int row = first.row; row <= last.row && row < buffer.History() + buffer.Rows(); ++row) {
        text += buffer.Line(row, row == first.row ? first.column : 0, row == last.row ? last.column + 1 : -1);
        if (row < last.row) {
            text += '\n';
        }
    }
    ImGui::SetClipboardText(text.c_str());
}

void Paste(TerminalSession& session) {
    if (const auto* text = ImGui::GetClipboardText()) {
        session.Paste(text);
    }
}

void Clear(TerminalSession& session, TerminalView& view) {
    session.buffer.Clear();
    view.selection = false;
    view.match = -1;
    view.top = 0;
    view.previousHistory = 0;
    view.previousPushed = session.buffer.pushed;
    view.follow = true;
}

void Find(const TerminalBuffer& buffer, TerminalView& view, int step) {
    if (view.query.empty()) {
        view.match = -1;
        return;
    }
    const int rows = buffer.Rows() + buffer.History();
    int row = view.match < 0 ? view.top : (view.match + step + rows) % rows;
    for (int i = 0; i < rows; ++i, row = (row + step + rows) % rows) {
        if (buffer.Line(row).find(view.query) != std::string::npos) {
            view.match = row;
            view.follow = false;
            view.top = row;
            return;
        }
    }
    view.match = -1;
}

void SendKeys(TerminalSession& session, TerminalView& view) {
    auto& io = ImGui::GetIO();
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
        Copy(session.buffer, view);
        return;
    }
    if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
        if (!session.backend.Finished()) {
            Paste(session);
        }
        return;
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        view.find = true;
        view.focusFind = true;
        return;
    }
    if (session.backend.Finished()) {
        return;
    }

    const auto mods = static_cast<VTermModifier>((io.KeyCtrl ? VTERM_MOD_CTRL : 0) |
        (io.KeyAlt ? VTERM_MOD_ALT : 0) | (io.KeyShift ? VTERM_MOD_SHIFT : 0));
    constexpr std::pair<ImGuiKey, VTermKey> keys[] = {
        {ImGuiKey_Enter, VTERM_KEY_ENTER}, {ImGuiKey_KeypadEnter, VTERM_KEY_ENTER},
        {ImGuiKey_Tab, VTERM_KEY_TAB}, {ImGuiKey_Backspace, VTERM_KEY_BACKSPACE}, {ImGuiKey_Escape, VTERM_KEY_ESCAPE},
        {ImGuiKey_UpArrow, VTERM_KEY_UP}, {ImGuiKey_DownArrow, VTERM_KEY_DOWN},
        {ImGuiKey_LeftArrow, VTERM_KEY_LEFT}, {ImGuiKey_RightArrow, VTERM_KEY_RIGHT},
        {ImGuiKey_Home, VTERM_KEY_HOME}, {ImGuiKey_End, VTERM_KEY_END}, {ImGuiKey_Delete, VTERM_KEY_DEL},
        {ImGuiKey_Insert, VTERM_KEY_INS}, {ImGuiKey_PageUp, VTERM_KEY_PAGEUP}, {ImGuiKey_PageDown, VTERM_KEY_PAGEDOWN}
    };
    for (const auto& [key, vtKey] : keys) {
        if (ImGui::IsKeyPressed(key)) {
            vterm_keyboard_key(session.buffer.vt, vtKey, mods);
        }
    }
    for (int index = 0; index < 12; ++index) {
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_F1 + index))) {
            vterm_keyboard_key(session.buffer.vt, static_cast<VTermKey>(VTERM_KEY_FUNCTION(index + 1)), mods);
        }
    }
    // AltGrはCtrl+Altを報告することがある。確定文字があるときはOSの結果を優先する。
    if ((io.KeyCtrl || io.KeyAlt) && !(io.KeyCtrl && io.KeyAlt && !io.InputQueueCharacters.empty())) {
        for (int index = 0; index < 26; ++index) {
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_A + index))) {
                vterm_keyboard_unichar(session.buffer.vt, static_cast<uint32_t>('a' + index), mods);
            }
        }
    } else {
        for (const auto codepoint : io.InputQueueCharacters) {
            if (codepoint >= 32) {
                vterm_keyboard_unichar(session.buffer.vt, codepoint, VTERM_MOD_NONE);
            }
        }
    }
    io.InputQueueCharacters.resize(0);
}

/// セルの描画、選択、スクロール位置はセッションのプロセスから独立させる。
class TerminalRenderer final {
public:
    static bool Draw(TerminalSession& session, TerminalView& view, const TerminalSettings& settings, const EditorContext& context);
};

bool TerminalRenderer::Draw(TerminalSession& session, TerminalView& view, const TerminalSettings& settings, const EditorContext& context) {
    auto& buffer = session.buffer;
    ImFont* font = ImGui::GetFont();
    if (settings.font == 0) {
        for (auto* candidate : ImGui::GetIO().Fonts->Fonts) {
            if (std::string_view(candidate->GetDebugName()) == "Nexus Terminal") {
                font = candidate;
                break;
            }
        }
    }
    ImGui::PushFont(font, settings.fontSize);
    const auto avail = ImGui::GetContentRegionAvail();
    const float cellWidth = std::max(1.0f, ImGui::CalcTextSize("M").x);
    const float cellHeight = std::max(1.0f, ImGui::GetFontSize() + settings.lineSpacing);
    const float scrollbar = ImGui::GetStyle().ScrollbarSize;
    const int columns = std::clamp(static_cast<int>((avail.x - scrollbar) / cellWidth), 2, 500);
    const int rows = std::clamp(static_cast<int>(avail.y / cellHeight), 1, 200);
    if (columns != buffer.Columns() || rows != buffer.Rows()) {
        view.selection = false;
        view.match = -1;
        session.Resize(columns, rows);
    }

    const int history = buffer.History();
    if (!buffer.alternate && !view.alternate) {
        const auto appended = buffer.pushed - view.previousPushed;
        const auto removed = std::max(0LL, static_cast<long long>(appended) + view.previousHistory - history);
        const int shift = static_cast<int>(std::min(removed, static_cast<long long>(view.previousHistory)));
        view.top -= shift;
        view.anchor.row -= shift;
        view.end.row -= shift;
        if (view.anchor.row < 0 || view.end.row < 0) {
            view.selection = false;
        }
        view.match = std::max(-1, view.match - shift);
    }
    if (view.alternate != buffer.alternate) {
        view.selection = false;
        view.match = -1;
        view.top = history;
        view.follow = true;
        view.alternate = buffer.alternate;
    }
    view.previousHistory = history;
    view.previousPushed = buffer.pushed;

    if (view.follow && settings.followOutput && session.receivedOutput) {
        view.top = history;
    }
    session.receivedOutput = false;
    view.top = std::clamp(view.top, 0, history);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 area{std::max(1.0f, avail.x - scrollbar), std::max(1.0f, avail.y)};
    ImGui::InvisibleButton("TerminalScreen", area, ImGuiButtonFlags_MouseButtonLeft);
    const bool hovered = ImGui::IsItemHovered();
    auto& io = ImGui::GetIO();
    const bool focused = ImGui::IsWindowFocused() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (hovered && io.MouseWheel != 0.0f) {
        view.top = std::clamp(view.top - static_cast<int>(io.MouseWheel * 3), 0, history);
        view.follow = view.top == history;
    }
    const Position point {
        std::clamp(view.top + static_cast<int>((io.MousePos.y - origin.y) / cellHeight), view.top, view.top + rows - 1),
        std::clamp(static_cast<int>((io.MousePos.x - origin.x) / cellWidth), 0, columns - 1)
    };
    if (hovered && ImGui::IsMouseClicked(0)) {
        view.anchor = view.end = point;
        view.selection = false;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
        view.end = point;
        view.selection = true;
    }

    if (focused && !ImGui::IsAnyItemActive()) {
        // 他のEditorショートカットより先にTerminalへ渡す。IME候補はセルカーソルに置く。
        ImGui::SetNextFrameWantCaptureKeyboard(true);
        SendKeys(session, view);
        const auto cursor = buffer.Cursor();
        auto& ime = ImGui::GetCurrentContext()->PlatformImeData;
        ime.WantVisible = view.top == history && !session.backend.Finished();
        ime.WantTextInput = !session.backend.Finished();
        ime.InputPos = {origin.x + cursor.col * cellWidth, origin.y + cursor.row * cellHeight};
        ime.InputLineHeight = cellHeight;
        ime.ViewportId = ImGui::GetWindowViewport()->ID;
    }
    const bool shellFocus = focused && !ImGui::IsAnyItemActive();
    if (view.focused != shellFocus) {
        view.focused = shellFocus;
        if (shellFocus) {
            vterm_state_focus_in(vterm_obtain_state(buffer.vt));
        } else {
            vterm_state_focus_out(vterm_obtain_state(buffer.vt));
        }
    }

    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, {origin.x + area.x, origin.y + area.y}, true);
    const auto [first, last] = std::minmax(view.anchor, view.end);
    const auto cursor = buffer.Cursor();
    for (int line = 0; line < rows; ++line) {
        const int row = line + view.top;
        for (int column = 0; column < columns; ++column) {
            const auto cell = buffer.Cell(row, column);
            if (cell.chars[0] == UINT32_MAX) {
                continue;
            }
            const ImVec2 start{origin.x + column * cellWidth, origin.y + line * cellHeight};
            const ImVec2 end{start.x + cellWidth * std::max(1, static_cast<int>(cell.width)), start.y + cellHeight};
            ImU32 fg = CellColor(buffer, cell.fg, true, settings.palette);
            ImU32 bg = CellColor(buffer, cell.bg, false, settings.palette);
            if (cell.attrs.reverse) {
                std::swap(fg, bg);
            }
            if (view.selection && Position{row, column} >= first && Position{row, column} <= last) {
                bg = ImGui::GetColorU32(ImGuiCol_HeaderActive);
            } else if (view.match == row) {
                bg = ImGui::GetColorU32(ImGuiCol_HeaderHovered);
            }
            const bool showCursor = buffer.cursorVisible && row == history + cursor.row && column == cursor.col &&
                (!focused || !settings.blink || !buffer.cursorBlink || static_cast<int>(ImGui::GetTime() * 2) % 2 == 0);
            const int shape = settings.cursor == 0 ? buffer.cursorShape : settings.cursor;
            if (showCursor && shape == 1 && focused) {
                bg = fg;
                fg = IM_COL32(20, 20, 20, 255);
            }
            if (cell.attrs.reverse || !VTERM_COLOR_IS_DEFAULT_BG(&cell.bg) || bg != ImGui::GetColorU32(ImGuiCol_WindowBg)) {
                draw->AddRectFilled(start, end, bg);
            }
            if (cell.chars[0]) {
                const auto glyph = TerminalBuffer::Glyph(cell);
                draw->AddText(start, fg, glyph.c_str());
                if (cell.attrs.underline) {
                    draw->AddLine({start.x, end.y - 2}, {end.x, end.y - 2}, fg);
                }
                if (cell.attrs.strike) {
                    draw->AddLine({start.x, start.y + cellHeight / 2}, {end.x, start.y + cellHeight / 2}, fg);
                }
            }
            if (showCursor && (!focused || shape != 1)) {
                if (!focused) {
                    draw->AddRect(start, end, fg);
                } else if (shape == 2) {
                    draw->AddRectFilled({start.x, end.y - 2}, end, fg);
                } else {
                    draw->AddRectFilled(start, {start.x + 2, end.y}, fg);
                }
            }
        }
    }
    draw->PopClipRect();

    bool restart = false;
    if (ImGui::BeginPopupContextItem("TerminalActions")) {
        if (ImGui::MenuItem(Local(context, "Copy", "コピー"), "Ctrl+Shift+C", false, view.selection)) {
            Copy(buffer, view);
        }
        if (ImGui::MenuItem(Local(context, "Paste", "貼り付け"), "Ctrl+Shift+V", false, !session.backend.Finished() && ImGui::GetClipboardText())) {
            Paste(session);
        }
        if (ImGui::MenuItem(Local(context, "Select All", "すべて選択"))) {
            view.anchor = {0, 0};
            view.end = {history + rows - 1, columns - 1};
            view.selection = true;
        }
        if (ImGui::MenuItem(Local(context, "Find", "検索"), "Ctrl+F")) {
            view.find = true;
            view.focusFind = true;
        }
        if (ImGui::MenuItem(Local(context, "Clear", "表示をクリア"))) {
            Clear(session, view);
        }
        restart = ImGui::MenuItem(Local(context, "Restart Terminal", "ターミナルを再起動"));
        std::error_code error;
        if (ImGui::MenuItem(Local(context, "Open Working Directory", "作業ディレクトリを開く"), nullptr, false,
                            fs::is_directory(session.directory, error))) {
            TerminalBackend::OpenDirectory(session.directory);
        }
        ImGui::EndPopup();
    }
    if (history > 0 && avail.y > ImGui::GetFrameHeight() * 2) {
        ImGui::SameLine(0, 0);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, 14.0f);
        if (ImGui::VSliderInt("##scrollback", {scrollbar, avail.y}, &view.top, history, 0, "")) {
            view.follow = view.top == history;
        }
        ImGui::PopStyleVar();
    }
    ImGui::PopFont();
    return restart;
}
}

struct TerminalPanel::ShellUi {
    ShellUi(EditorSettingsStore& store, fs::path root, fs::path engineRoot, std::shared_ptr<GitService> git);
    fs::path DefaultDirectory() const;
    void DrawSettings(const EditorContext& context);
    void DrawDirectory(const EditorContext& context, TerminalSession* current);
    void DrawView(const EditorContext& context, TerminalSession& session);
    void Start(TerminalShell shell, const fs::path& directory);

    EditorSettingsStore& store;
    fs::path root, engineRoot, nextDirectory;
    TerminalSessionManager manager;
    std::shared_ptr<GitService> git;
    std::map<unsigned, TerminalView> views;
    std::array<bool, 4> available{};
    TerminalShell preferred;
    unsigned active = 0, split = 0, focusedPane = 0, requestFocus = 0;
    bool initialized = false, settingsError = false;
    std::string directoryEntry;
};

TerminalPanel::ShellUi::ShellUi(EditorSettingsStore& settings, fs::path project, fs::path engine, std::shared_ptr<GitService> service)
    : store(settings), root(std::move(project)), engineRoot(std::move(engine)), git(std::move(service)), preferred(store.user.terminal.shell) {
    for (int i = 0; i < static_cast<int>(available.size()); ++i) {
        available[i] = TerminalBackend::Available(static_cast<TerminalShell>(i));
    }
    if (!available[static_cast<int>(preferred)]) {
        preferred = TerminalShell::CommandPrompt;
    }
}

fs::path TerminalPanel::ShellUi::DefaultDirectory() const {
    if (!store.user.terminal.directory.empty()) {
        try {
            const auto directory = root / fs::path(std::u8string(store.user.terminal.directory.begin(), store.user.terminal.directory.end()));
            std::error_code error;
            if (fs::is_directory(directory, error)) {
                return directory;
            }
        } catch (const fs::filesystem_error&) {
            // 手編集されたUser.settingsの不正なパスはプロジェクトルートへフォールバックする。
        }
    }
    return root;
}

void TerminalPanel::ShellUi::Start(TerminalShell shell, const fs::path& directory) {
    if (shell == TerminalShell::Engine) {
        active = 0;
        focusedPane = 0;
        return;
    }
    active = manager.Start(shell, directory).id;
    requestFocus = active;
}

void TerminalPanel::ShellUi::DrawSettings(const EditorContext& context) {
    auto& settings = store.user.terminal;
    if (ImGui::BeginCombo(Local(context, "Default shell", "既定のシェル"), ShellName(settings.shell))) {
        for (int i = 0; i < static_cast<int>(available.size()); ++i) {
            const auto shell = static_cast<TerminalShell>(i);
            ImGui::BeginDisabled(!available[i]);
            if (ImGui::Selectable(ShellName(shell), shell == settings.shell)) {
                settings.shell = shell;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    ImGui::InputText(Local(context, "Default directory", "既定のディレクトリ"), &settings.directory);
    const char* fonts[] = {"Consolas", Local(context, "Editor font", "エディタのフォント")};
    ImGui::Combo(Local(context, "Font", "フォント"), &settings.font, fonts, IM_ARRAYSIZE(fonts));
    ImGui::SliderFloat(Local(context, "Font size", "フォントサイズ"), &settings.fontSize, 10, 32, "%.0f");
    ImGui::SliderFloat(Local(context, "Line spacing", "行間"), &settings.lineSpacing, 0, 12, "%.0f");
    const char* shapes[] = {Local(context, "Shell", "シェル指定"), Local(context, "Block", "ブロック"),
                            Local(context, "Underline", "下線"), Local(context, "Bar", "縦線")};
    ImGui::Combo(Local(context, "Cursor", "カーソル"), &settings.cursor, shapes, IM_ARRAYSIZE(shapes));
    ImGui::Checkbox(Local(context, "Blink cursor", "カーソルを点滅"), &settings.blink);
    ImGui::SliderInt(Local(context, "Scrollback lines", "スクロールバック行数"), &settings.scrollback, 0, 20000);
    const char* palettes[] = {Local(context, "Standard", "標準"), Local(context, "Soft", "ソフト")};
    ImGui::Combo(Local(context, "ANSI palette", "ANSIカラーテーマ"), &settings.palette, palettes, IM_ARRAYSIZE(palettes));
    ImGui::Checkbox(Local(context, "Follow output", "最新の出力に追従"), &settings.followOutput);
    ImGui::Checkbox(Local(context, "Show Git branch", "Gitブランチを表示"), &settings.showBranch);
    if (ImGui::Button(Local(context, "Save", "保存"))) {
        settingsError = !store.SaveUser();
        if (!settingsError) {
            ImGui::CloseCurrentPopup();
        }
    }
    if (settingsError) {
        ImGui::TextUnformatted(Local(context, "Could not save User Settings.", "ユーザー設定を保存できませんでした。"));
    }
}

void TerminalPanel::ShellUi::DrawDirectory(const EditorContext& context, TerminalSession* current) {
    if (ImGui::MenuItem(Local(context, "Game project root", "ゲームプロジェクトのルート"))) {
        nextDirectory = root;
    }
    if (ImGui::MenuItem(Local(context, "Engine root", "エンジンのルート"))) {
        nextDirectory = engineRoot;
    }
    if (current && ImGui::MenuItem(Local(context, "Current shell directory", "現在のシェルのディレクトリ"))) {
        nextDirectory = current->directory;
    }
    if (context.browser && !context.browser->Selected().empty()) {
        auto selection = context.browser->Selected().front();
        std::error_code selectionError;
        if (!fs::is_directory(selection, selectionError)) {
            selection = selection.parent_path();
        }
        if (ImGui::MenuItem(Local(context, "Content Browser selection", "コンテンツブラウザの選択場所"), nullptr, false,
                            fs::is_directory(selection, selectionError))) {
            nextDirectory = std::move(selection);
        }
    }
    ImGui::InputText(Local(context, "New session directory", "新規セッションのディレクトリ"), &directoryEntry);
    fs::path path;
    std::error_code error;
    try {
        path = root / fs::path(std::u8string(directoryEntry.begin(), directoryEntry.end()));
    } catch (const fs::filesystem_error&) {
        error = std::make_error_code(std::errc::invalid_argument);
    }
    const bool valid = !error && !directoryEntry.empty() && fs::is_directory(path, error);
    ImGui::BeginDisabled(!valid);
    if (ImGui::Button(Local(context, "Use for new sessions", "新規セッションに使用"))) {
        nextDirectory = std::move(path);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
}

void TerminalPanel::ShellUi::DrawView(const EditorContext& context, TerminalSession& session) {
    auto& view = views[session.id];
    if (ImGui::IsWindowFocused()) {
        focusedPane = session.id;
        git->SetTerminalDirectory(session.directory);
    }
    if (view.find) {
        if (view.focusFind) {
            ImGui::SetKeyboardFocusHere();
            view.focusFind = false;
        }
        ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - 100.0f));
        const bool submit = ImGui::InputTextWithHint("##find", Local(context, "Find in terminal", "ターミナル内を検索"),
            &view.query, ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::IsItemEdited()) {
            view.match = -1;
        }
        ImGui::SameLine();
        if (Tool("<", "Previous", Local(context, "Previous result", "前の検索結果"))) {
            Find(session.buffer, view, -1);
        }
        ImGui::SameLine();
        if (Tool(">", "Next", Local(context, "Next result", "次の検索結果")) || submit) {
            Find(session.buffer, view, 1);
        }
        ImGui::SameLine();
        if (Tool("x", "Close search", Local(context, "Close search", "検索を閉じる"))) {
            view.find = false;
            view.match = -1;
        }
    }
    const bool footer = ImGui::GetContentRegionAvail().y > ImGui::GetFrameHeightWithSpacing() * 3;
    const float height = footer ? -ImGui::GetFrameHeightWithSpacing() : 0.0f;
    bool restart = false;
    if (ImGui::BeginChild("TerminalViewport", {0, height}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNavInputs)) {
        restart = TerminalRenderer::Draw(session, view, store.user.terminal, context);
    }
    ImGui::EndChild();
    if (footer) {
        ImGui::Separator();
        const auto cwd = PathText(session.directory);
        const auto folder = PathText(session.directory.filename());
        if (session.backend.Error()) {
            ImGui::TextDisabled("%s (%lu)", Local(context, "Could not start shell", "シェルを起動できませんでした"), session.backend.Error());
        } else if (session.backend.Finished()) {
            ImGui::TextDisabled("%s %lu", Local(context, "Exited with code", "終了コード"), session.backend.ExitCode());
        } else {
            ImGui::TextDisabled("%s", folder.empty() ? cwd.c_str() : folder.c_str());
            ImGui::SetItemTooltip("%s", cwd.c_str());
        }
        const float right = ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize("UTF-8").x;
        if (ImGui::GetItemRectMax().x < ImGui::GetWindowPos().x + right) {
            ImGui::SameLine(right);
            ImGui::TextDisabled("UTF-8");
        }
    }
    if (restart) {
        const auto id = session.id;
        const auto shell = session.shell;
        const auto directory = session.directory;
        const bool wasSplit = split == id;
        manager.Close(id);
        views.erase(id);
        if (wasSplit) {
            split = manager.Start(shell, directory).id;
        } else {
            Start(shell, directory);
        }
    }
}

TerminalPanel::TerminalPanel(ConsoleService& console) : console_(console) {
}

TerminalPanel::TerminalPanel(ConsoleService& console, EditorSettingsStore& settings, fs::path root, fs::path engine, std::shared_ptr<GitService> git)
    : console_(console), shell_(std::make_unique<ShellUi>(settings, std::move(root), std::move(engine), std::move(git))) {
}

TerminalPanel::~TerminalPanel() = default;

bool TerminalPanel::IsScrollable() const noexcept {
    return !shell_;
}

void TerminalPanel::Tick() {
    capturesKeyboard_ = false;
    if (!shell_) {
        return;
    }
    shell_->manager.Update(shell_->store.user.terminal.scrollback);
    const auto id = shell_->active && shell_->split && shell_->focusedPane == shell_->split ? shell_->split : shell_->active;
    const auto* session = shell_->manager.Find(id);
    shell_->git->SetTerminalDirectory(session ? session->directory : shell_->root);
}

bool TerminalPanel::CapturesKeyboard() const {
    return capturesKeyboard_;
}

void TerminalPanel::Draw(const EditorContext& context) {
    if (!shell_) {
        DrawEngineConsole(context);
        return;
    }
    auto& ui = *shell_;
    if (!ui.initialized) {
        ui.initialized = true;
        ui.Start(ui.preferred, ui.root);
        ui.requestFocus = 0;
    }
    capturesKeyboard_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const float toolbarWidth = ImGui::GetContentRegionAvail().x;
    const float buttonSpace = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
    auto* current = ui.manager.Find(ui.active);
    const auto* focused = current && ui.split && ui.focusedPane == ui.split ? ui.manager.Find(ui.split) : current;
    ui.git->SetTerminalDirectory(focused ? focused->directory : ui.root);

    const auto shellMark = ImGui::GetCursorScreenPos();
    const float halfFrame = ImGui::GetFrameHeight() * 0.5f;
    ImGui::Dummy({halfFrame * 2, halfFrame * 2});
    ToolbarSymbol("shell", {shellMark.x + halfFrame, shellMark.y + halfFrame}, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::SameLine();
    const auto sessionName = current ? std::string(ShellCaption(current->shell)) + " " + std::to_string(current->id) : std::string("Engine Console");
    const float sessionWidth = ImGui::CalcTextSize(sessionName.c_str()).x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SetNextItemWidth(std::clamp(sessionWidth, 65.0f, std::max(65.0f, toolbarWidth * 0.36f)));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
    const bool choosingSession = ImGui::BeginCombo("##session", sessionName.c_str());
    ImGui::PopStyleColor();
    if (choosingSession) {
        if (ImGui::Selectable("Engine Console", ui.active == 0)) {
            ui.active = 0;
        }
        for (const auto& session : ui.manager.sessions) {
            if (ImGui::Selectable(SessionName(*session).c_str(), ui.active == session->id)) {
                if (ui.split == session->id) {
                    ui.split = ui.active;
                }
                ui.active = session->id;
                ui.requestFocus = ui.active;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", sessionName.c_str());
    current = ui.manager.Find(ui.active);
    const auto& branch = ui.git->Branch(ui.git->TerminalDirectory());
    const bool showBranch = current && ui.store.user.terminal.showBranch && !branch.empty();
    const bool extended = toolbarWidth >= 290.0f;
    const bool allTools = toolbarWidth >= 610.0f;
    if (showBranch && toolbarWidth >= 470.0f) {
        ImGui::SameLine();
        const auto position = ImGui::GetCursorScreenPos();
        ToolbarSymbol("branch", {position.x + 8, position.y + ImGui::GetFrameHeight() * 0.5f}, ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::SetCursorScreenPos({position.x + 20, position.y});
        ImGui::AlignTextToFramePadding();
        const float available = std::min(160.0f, ImGui::GetContentRegionAvail().x);
        ImGui::PushClipRect({position.x + 20, position.y}, {position.x + 20 + available, position.y + ImGui::GetFrameHeight()}, true);
        const auto* end = branch.c_str() + branch.size();
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(),
            {position.x + 20 + available, position.y + ImGui::GetFrameHeight()}, position.x + 20 + available,
            branch.c_str(), end, nullptr);
        ImGui::Dummy({std::min(available, ImGui::CalcTextSize(branch.c_str()).x), ImGui::GetFrameHeight()});
        ImGui::PopClipRect();
        ImGui::SetItemTooltip("%s", branch.c_str());
    }

    const float actionCount = allTools ? 8.0f : extended ? 5.0f : 3.0f;
    const float right = ImGui::GetCursorPosX() + toolbarWidth - actionCount * buttonSpace + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine(std::max(right, ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x));
    if (Tool("+", "New", Local(context, "New session", "新規セッション"), "add")) {
        ui.Start(ui.preferred, ui.nextDirectory.empty() ? ui.DefaultDirectory() : ui.nextDirectory);
        current = ui.manager.Find(ui.active);
    }
    ImGui::SameLine();
    if (Tool("v", "Profiles", Local(context, "Choose shell profile", "シェルを選ぶ"))) {
        ImGui::OpenPopup("ShellProfiles");
    }
    if (ImGui::BeginPopup("ShellProfiles")) {
        for (int i = 0; i < static_cast<int>(ui.available.size()); ++i) {
            const auto kind = static_cast<TerminalShell>(i);
            if (ImGui::MenuItem(ShellName(kind), nullptr, ui.preferred == kind, ui.available[i])) {
                ui.preferred = kind;
                ui.Start(kind, ui.nextDirectory.empty() ? ui.DefaultDirectory() : ui.nextDirectory);
                current = ui.manager.Find(ui.active);
            }
        }
        ImGui::EndPopup();
    }
    const auto closeCurrent = [&] {
        ui.manager.Close(ui.active);
        ui.views.erase(ui.active);
        ui.active = ui.split ? ui.split : (ui.manager.sessions.empty() ? 0 : ui.manager.sessions.back()->id);
        ui.split = 0;
        current = ui.manager.Find(ui.active);
    };
    if (extended) {
        ImGui::BeginDisabled(!current);
        ImGui::SameLine();
        if (Tool("||", "Split", Local(context, "Split terminal", "ターミナルを分割"), "terminal.split")) {
            ui.split = ui.split ? 0 : ui.manager.Start(current->shell, current->directory).id;
        }
        ImGui::SameLine();
        if (Tool("x", "Close", Local(context, "Close session", "セッションを終了"), "delete")) {
            closeCurrent();
        }
        ImGui::EndDisabled();
    }
    if (allTools) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!current);
        if (Tool("CLR", "Clear", Local(context, "Clear", "表示をクリア"), "terminal.clear")) {
            Clear(*current, ui.views[ui.active]);
        }
        ImGui::SameLine();
        if (Tool("?", "Find", Local(context, "Find", "検索"), "search")) {
            auto& view = ui.views[ui.active];
            view.find = view.focusFind = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (Tool("Dir", "Directory", Local(context, "Working directory", "作業ディレクトリ"), "folder_open")) {
            ImGui::OpenPopup("TerminalDirectory");
        }
    }
    ImGui::SameLine();
    if (Tool("...", "More", Local(context, "Terminal actions", "ターミナル操作"), "terminal.more")) {
        ImGui::OpenPopup("TerminalMore");
    }
    if (ImGui::BeginPopup("TerminalDirectory")) {
        ui.DrawDirectory(context, current);
        ImGui::EndPopup();
    }

    if (ImGui::BeginPopup("TerminalMore")) {
        if (ImGui::BeginMenu(Local(context, "Switch session", "セッション切り替え"))) {
            if (ImGui::MenuItem("Engine Console", nullptr, ui.active == 0)) {
                ui.active = 0;
            }
            for (const auto& session : ui.manager.sessions) {
                if (ImGui::MenuItem(SessionName(*session).c_str(), nullptr, ui.active == session->id)) {
                    if (ui.split == session->id) {
                        ui.split = ui.active;
                    }
                    ui.active = session->id;
                    ui.requestFocus = ui.active;
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(Local(context, "Split Terminal", "ターミナルを分割"), nullptr, ui.split != 0, current != nullptr)) {
            if (ui.split) {
                ui.split = 0;
            } else if (current) {
                ui.split = ui.manager.Start(current->shell, current->directory).id;
            }
        }
        if (ImGui::MenuItem(Local(context, "Close session", "セッションを終了"), nullptr, false, current != nullptr)) {
            ui.manager.Close(ui.active);
            ui.views.erase(ui.active);
            ui.active = ui.split;
            ui.split = 0;
            current = nullptr;
            if (!ui.active) {
                ui.active = ui.manager.sessions.empty() ? 0 : ui.manager.sessions.back()->id;
            }
        }
        if (ImGui::MenuItem(Local(context, "Find", "検索"), nullptr, false, current != nullptr)) {
            ui.views[ui.active].find = true;
            ui.views[ui.active].focusFind = true;
        }
        if (ImGui::MenuItem(Local(context, "Clear", "表示をクリア"), nullptr, false, current != nullptr)) {
            Clear(*current, ui.views[ui.active]);
        }
        if (ImGui::BeginMenu(Local(context, "Working directory", "作業ディレクトリ"))) {
            ui.DrawDirectory(context, current);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(Local(context, "Terminal settings", "ターミナル設定"))) {
            ui.DrawSettings(context);
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }

    current = ui.manager.Find(ui.active);
    ImGui::Separator();
    if (!current) {
        DrawEngineConsole(context);
        return;
    }
    auto* second = ui.manager.Find(ui.split);
    const auto width = ImGui::GetContentRegionAvail().x;
    if (second && second != current && width >= 250.0f) {
        ImGui::PushID(current->id);
        if (ui.requestFocus == current->id) {
            ImGui::SetNextWindowFocus();
            ui.requestFocus = 0;
        }
        if (ImGui::BeginChild("Shell", {width * 0.5f - ImGui::GetStyle().ItemSpacing.x, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNavInputs)) {
            ui.DrawView(context, *current);
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::SameLine();
        current = second;
    }
    ImGui::PushID(current->id);
    if (ui.requestFocus == current->id) {
        ImGui::SetNextWindowFocus();
        ui.requestFocus = 0;
    }
    if (ImGui::BeginChild("Shell", {}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNavInputs)) {
        ui.DrawView(context, *current);
    }
    ImGui::EndChild();
    ImGui::PopID();
    capturesKeyboard_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
}

GitChangesPanel::GitChangesPanel(std::shared_ptr<GitService> git) : git_(std::move(git)) {
}

std::string_view GitChangesPanel::Id() const noexcept {
    return "GitChanges";
}

std::string_view GitChangesPanel::TitleKey() const noexcept {
    return "panel.gitChanges";
}

std::array<float, 2> GitChangesPanel::InitialSize() const noexcept {
    return {420, 520};
}

bool GitChangesPanel::IsScrollable() const noexcept {
    return false;
}

void GitChangesPanel::Tick() {
    git_->Operation();
}

void GitChangesPanel::Draw(const EditorContext& context) {
    using Action = GitService::Action;
    const auto& directory = git_->TerminalDirectory();
    const auto root = git_->RepositoryRoot(directory);
    if (repository_ != root) {
        repository_ = root;
        message_.clear();
        diffPath_.clear();
        viewingDiff_ = false;
        waitingCommit_ = false;
        viewingBranches_ = false;
        viewingStashes_ = false;
        selectedStash_.clear();
        stashMessage_.clear();
        discardPath_.clear();
    }
    const auto& operation = git_->Operation();
    if (waitingCommit_ && !operation.busy) {
        if (!operation.failed) {
            message_.clear();
        }
        waitingCommit_ = false;
    }
    const auto& branch = git_->Branch(directory);
    const auto name = PathText(root.filename());
    const float width = ImGui::GetContentRegionAvail().x;
    const bool enabled = !root.empty() && !operation.busy;
    const bool cleanScene = !context.session.IsDirty() && !context.session.IsPlaying();
    const auto run = [&](Action action, std::string_view value = {}, std::string_view previous = {}) {
        viewingDiff_ = false;
        viewingBranches_ = false;
        viewingStashes_ = false;
        return git_->Run(action, value, previous);
    };

    const auto header = branch.empty() ? Local(context, "No repository", "リポジトリなし") : branch.c_str();
    const auto repoTooltip = PathText(root.empty() ? directory : root);
    const float branchWidth = width;
    const auto branchLabel = std::string(Local(context, "Branch  ", "ブランチ  ")) + header;
    const auto branchStart = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool chooseBranch = ImGui::Button("##branch-picker", {branchWidth, ImGui::GetFrameHeight()});
    ImGui::EndDisabled();
    const auto branchEnd = ImGui::GetItemRectMax();
    const float centerY = (branchStart.y + branchEnd.y) * 0.5f;
    auto* branchDraw = ImGui::GetWindowDrawList();
    const auto branchColor = ImGui::GetColorU32(enabled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    branchDraw->PushClipRect(branchStart, branchEnd, true);
    ToolbarSymbol("branch", {branchStart.x + 11, centerY}, branchColor);
    ToolbarSymbol("v", {branchEnd.x - 10, centerY}, branchColor);
    ImGui::RenderTextEllipsis(branchDraw, {branchStart.x + 24, centerY - ImGui::GetTextLineHeight() * 0.5f},
        {branchEnd.x - 19, branchEnd.y}, branchEnd.x - 19, branchLabel.c_str(), nullptr, nullptr);
    branchDraw->PopClipRect();
    ImGui::SetItemTooltip("%s\n%s", header, repoTooltip.c_str());
    if (chooseBranch) {
        viewingBranches_ = run(Action::ListBranches);
        branchDraft_.clear();
        ImGui::OpenPopup("Branches");
    }
    if (ImGui::IsPopupOpen("Branches")) {
        ImGui::SetNextWindowSizeConstraints({220, 0}, {420, 440});
    }
    if (ImGui::BeginPopup("Branches")) {
        if (!cleanScene) {
            ImGui::TextWrapped("%s", Local(context, "Save the scene and stop Play before switching branches.",
                                         "シーンを保存し、再生を停止してからブランチを切り替えてください。"));
        }
        if (operation.busy) {
            ImGui::TextDisabled("%s", Local(context, "Reading branches...", "ブランチを取得中…"));
        } else if (!operation.failed && viewingBranches_ && operation.repository == root) {
            ImGui::BeginDisabled(!cleanScene);
            std::string_view lines(operation.output);
            int index = 0;
            while (!lines.empty()) {
                const auto end = lines.find('\n');
                auto line = lines.substr(0, end);
                if (line.ends_with('\r')) {
                    line.remove_suffix(1);
                }
                const std::string item(line);
                ImGui::PushID(index++);
                const bool selected = !item.empty() && ImGui::Selectable(item.c_str(), item == branch);
                ImGui::PopID();
                if (selected && item != branch) {
                    run(Action::SwitchBranch, item);
                    break;
                }
                if (end == lines.npos) {
                    break;
                }
                lines.remove_prefix(end + 1);
            }
            if (viewingBranches_) {
                ImGui::Separator();
                ImGui::InputTextWithHint("##branch-name", Local(context, "New branch name", "新しいブランチ名"), &branchDraft_);
                ImGui::BeginDisabled(branchDraft_.empty());
                if (ImGui::Button(Local(context, "Create and switch", "作成して切り替え")) && run(Action::CreateBranch, branchDraft_)) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndDisabled();
            }
            ImGui::EndDisabled();
        } else {
            ImGui::TextDisabled("%s", Local(context, "Could not read branches", "ブランチを取得できませんでした"));
        }
        ImGui::EndPopup();
    }

    const auto remoteRow = [&] {
        ImGui::BeginDisabled(!enabled);
        if (Tool("Fetch", "Fetch", Local(context, "Fetch", "フェッチ"))) {
            run(Action::Fetch);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!cleanScene);
        if (Tool("Down", "Pull", Local(context, "Pull (fast-forward)", "プル（Fast-forward）"))) {
            run(Action::Pull);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (Tool("Up", "Push", Local(context, "Push", "プッシュ"))) {
            run(Action::Push);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!cleanScene);
        if (Tool("Sync", "Sync", Local(context, "Sync (pull, then push)", "同期（プル後にプッシュ）"), "refresh")) {
            run(Action::Sync);
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
    };
    remoteRow();
    ImGui::SameLine();
    const bool refresh = Tool("R", "Refresh", Local(context, "Refresh changes", "変更一覧を更新"), "refresh");
    const auto& status = git_->Changes(refresh);
    const bool canChangeFiles = enabled && status.ready && !status.failed;
    if (!name.empty()) {
        ImGui::TextDisabled("%s", name.c_str());
        ImGui::SetItemTooltip("%s", repoTooltip.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("↑%d  ↓%d", status.outgoing, status.incoming);
        ImGui::SetItemTooltip("%s", Local(context, "Outgoing / incoming commits", "送信前 / 受信前のコミット"));
    }

    const auto conflict = [](const GitService::Change& change) {
        return change.state.find('U') != std::string::npos || change.state == "AA" || change.state == "DD";
    };
    const auto staged = [&](const GitService::Change& change) {
        return !conflict(change) && change.state[0] != ' ' && change.state[0] != '?';
    };
    const auto modified = [&](const GitService::Change& change) {
        return !conflict(change) && change.state[1] != ' ';
    };
    const auto count = [&](const auto& predicate) {
        return static_cast<int>(std::ranges::count_if(status.changes, predicate));
    };
    const int stagedCount = count(staged);
    const int modifiedCount = count(modified);
    const int untrackedCount = count([](const GitService::Change& change) { return change.state == "??"; });
    const int conflictCount = count(conflict);

    ImGui::BeginDisabled(!enabled);
    if (ImGui::Button(Local(context, "Stashes...", "スタッシュ…"))) {
        selectedStash_.clear();
        viewingStashes_ = run(Action::ListStashes);
        ImGui::OpenPopup("StashActions");
    }
    ImGui::EndDisabled();
    if (ImGui::IsPopupOpen("StashActions")) {
        ImGui::SetNextWindowSizeConstraints({265, 0}, {440, 440});
    }
    if (ImGui::BeginPopup("StashActions")) {
        if (!cleanScene) {
            ImGui::TextWrapped("%s", Local(context, "Save the scene and stop Play before modifying the worktree.",
                                         "作業ツリーを変更するには、シーンを保存して再生を停止してください。"));
        }
        ImGui::BeginDisabled(!cleanScene || operation.busy || operation.repository != root);
        ImGui::InputTextWithHint("##stash-message", Local(context, "Optional stash message", "スタッシュのメッセージ（任意）"), &stashMessage_);
        ImGui::Checkbox(Local(context, "Include untracked files", "未追跡ファイルを含む"), &stashUntracked_);
        const int stashable = stagedCount + modifiedCount - (stashUntracked_ ? 0 : untrackedCount);
        ImGui::BeginDisabled(!status.ready || conflictCount || stashable == 0);
        if (ImGui::Button(Local(context, "Save stash", "スタッシュに保存")) &&
            run(stashUntracked_ ? Action::StashWithUntracked : Action::Stash, stashMessage_)) {
            stashMessage_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Separator();
        if (operation.busy) {
            ImGui::TextDisabled("%s", Local(context, "Reading stashes...", "スタッシュを取得中…"));
        } else if (operation.failed || !viewingStashes_ || operation.repository != root) {
            ImGui::TextDisabled("%s", Local(context, "Could not read stashes", "スタッシュを取得できませんでした"));
        } else if (operation.output.empty()) {
            ImGui::TextDisabled("%s", Local(context, "No stashes", "スタッシュなし"));
        } else {
            std::string_view lines(operation.output);
            while (!lines.empty()) {
                const auto newline = lines.find('\n');
                auto line = lines.substr(0, newline);
                if (line.ends_with('\r')) {
                    line.remove_suffix(1);
                }
                const auto separator = line.find('\t');
                if (separator != line.npos) {
                    const std::string reference(line.substr(0, separator));
                    const std::string title = reference + "  " + std::string(line.substr(separator + 1));
                    ImGui::PushID(reference.c_str());
                    const auto start = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##stash", selectedStash_ == reference, ImGuiSelectableFlags_NoAutoClosePopups,
                                          {ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()})) {
                        selectedStash_ = reference;
                    }
                    const auto end = ImGui::GetItemRectMax();
                    auto* draw = ImGui::GetWindowDrawList();
                    draw->PushClipRect(start, end, true);
                    ImGui::RenderTextEllipsis(draw, start, end, end.x - 4, title.c_str(), nullptr, nullptr);
                    draw->PopClipRect();
                    if (ImGui::BeginItemTooltip()) {
                        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
                        ImGui::TextUnformatted(title.c_str());
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
                if (newline == lines.npos) {
                    break;
                }
                lines.remove_prefix(newline + 1);
            }
            ImGui::BeginDisabled(!cleanScene || selectedStash_.empty() || conflictCount);
            const bool apply = ImGui::Button(Local(context, "Apply", "適用"));
            ImGui::SameLine();
            const bool pop = ImGui::Button(Local(context, "Pop", "取り出す"));
            ImGui::EndDisabled();
            if ((apply || pop) && run(pop ? Action::PopStash : Action::ApplyStash, selectedStash_)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    ImGui::Separator();
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(operation.busy);
    ImGui::InputTextMultiline("##commit", &message_, {-1, ImGui::GetTextLineHeightWithSpacing() * 3});
    if (message_.empty() && !ImGui::IsItemActive()) {
        const auto pos = ImGui::GetItemRectMin();
        const auto padding = ImGui::GetStyle().FramePadding;
        ImGui::GetWindowDrawList()->AddText({pos.x + padding.x, pos.y + padding.y}, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                          Local(context, "Enter a commit message", "コミットメッセージを入力"));
    }
    ImGui::SetItemTooltip("%s", Local(context, "Commit message", "コミットメッセージ"));
    ImGui::EndDisabled();
    const bool hasMessage = message_.find_first_not_of(" \t\r\n") != std::string::npos;
    ImGui::BeginDisabled(!canChangeFiles || !hasMessage || conflictCount || (!stagedCount && !modifiedCount));
    const auto commit = [&] {
        if (run(stagedCount ? Action::Commit : Action::CommitAll, message_)) {
            waitingCommit_ = true;
            ImGui::CloseCurrentPopup();
        }
    };
    if (ImGui::Button(stagedCount ? Local(context, "Commit Staged", "ステージ済みをコミット") :
                                 Local(context, "Commit All", "すべてコミット"))) {
        if (stagedCount) {
            commit();
        } else {
            ImGui::OpenPopup("CommitAll");
        }
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("CommitAll")) {
        ImGui::TextWrapped("%s", Local(context, "Stage and commit all changes in this repository, including untracked files?",
                                      "未追跡ファイルを含むリポジトリ内のすべての変更をステージしてコミットしますか？"));
        if (ImGui::Button(Local(context, "Commit All", "すべてコミット")) && canChangeFiles && !stagedCount && !conflictCount) {
            commit();
        }
        ImGui::SameLine();
        if (ImGui::Button(Local(context, "Cancel", "キャンセル"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (operation.busy) {
        ImGui::TextDisabled("%s", Local(context, "Git operation in progress...", "Git 操作を実行中…"));
    } else if (operation.failed && operation.repository == root) {
        ImGui::TextColored({1, 0.50f, 0.46f, 1}, "%s", Local(context, "Git operation failed", "Git 操作に失敗しました"));
        ImGui::SetItemTooltip("%.*s", static_cast<int>(std::min<size_t>(2048, operation.output.size())), operation.output.c_str());
    } else if (!viewingDiff_ && !viewingBranches_ && !viewingStashes_ && operation.repository == root && !operation.output.empty()) {
        ImGui::TextDisabled("%s", Local(context, "Git operation completed", "Git 操作が完了しました"));
        ImGui::SetItemTooltip("%.*s", static_cast<int>(std::min<size_t>(2048, operation.output.size())), operation.output.c_str());
    } else if (status.failed) {
        ImGui::TextDisabled("%s", Local(context, "Git or repository unavailable", "Git またはリポジトリを利用できません"));
    } else if (status.loading && status.changes.empty()) {
        ImGui::TextDisabled("%s", Local(context, "Reading changes...", "変更を取得中…"));
    }

    const auto openDiff = [&](const GitService::Change& change, bool indexed) {
        const auto action = indexed ? Action::StagedDiff : change.state == "??" ? Action::UntrackedDiff : Action::Diff;
        if (enabled && git_->Run(action, change.path, change.previousPath)) {
            diffPath_ = change.path;
            fullDiffCommand_ = "git -C " + BashArgument(PathText(root)) + " ";
            if (action == Action::UntrackedDiff) {
                fullDiffCommand_ += "diff --no-index --no-ext-diff -- /dev/null ";
            } else {
                fullDiffCommand_ += "--literal-pathspecs diff ";
                if (action == Action::StagedDiff) {
                    fullDiffCommand_ += "--cached ";
                }
                fullDiffCommand_ += "--no-ext-diff --no-textconv -- ";
            }
            fullDiffCommand_ += BashArgument(change.path);
            if (action == Action::StagedDiff && !change.previousPath.empty()) {
                fullDiffCommand_ += " " + BashArgument(change.previousPath);
            }
            viewingDiff_ = true;
        }
    };
    bool confirmDiscard = false;
    const auto group = [&](const char* id, const char* title, int total, const auto& predicate, bool indexed, bool conflicts) {
        ImGui::PushID(id);
        const auto label = std::string(title) + " (" + std::to_string(total) + ")###section";
        const float actionWidth = ImGui::GetFrameHeightWithSpacing();
        const float regionWidth = ImGui::GetContentRegionAvail().x;
        const bool open = ImGui::TreeNodeEx(label.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed |
            ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_AllowOverlap);
        if (!conflicts) {
            ImGui::SameLine(ImGui::GetCursorPosX() + regionWidth - actionWidth);
            ImGui::BeginDisabled(!canChangeFiles || !total || conflictCount);
            const auto tip = indexed ? Local(context, "Unstage all", "すべてステージ解除") : Local(context, "Stage all", "すべてステージ");
            if (Tool(indexed ? "-" : "+", "All", tip, indexed ? nullptr : "add")) {
                run(indexed ? Action::UnstageAll : Action::StageAll);
            }
            ImGui::EndDisabled();
        }
        if (open) {
            for (const auto& change : status.changes) {
                if (!predicate(change)) {
                    continue;
                }
                ImGui::PushID(change.path.c_str());
                const auto separator = change.path.find_last_of('/');
                auto file = change.path.substr(separator == change.path.npos ? 0 : separator + 1);
                std::replace_if(file.begin(), file.end(), [](char c) { return c == '\r' || c == '\n' || c == '\t'; }, ' ');
                const char state = change.state[indexed ? 0 : 1];
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(conflicts || state == 'D' ? ImVec4(1, 0.55f, 0.52f, 1) :
                    state == 'A' || state == '?' ? ImVec4(0.59f, 0.82f, 0.63f, 1) : ImVec4(0.87f, 0.76f, 0.48f, 1), "%c", state);
                ImGui::SameLine();
                const float fileWidth = std::max(30.0f, ImGui::GetContentRegionAvail().x - actionWidth);
                const auto rowStart = ImGui::GetCursorScreenPos();
                const bool selected = ImGui::Selectable("##file", viewingDiff_ && diffPath_ == change.path,
                    ImGuiSelectableFlags_AllowDoubleClick, {fileWidth, ImGui::GetFrameHeight()});
                const auto rowEnd = ImGui::GetItemRectMax();
                auto* draw = ImGui::GetWindowDrawList();
                draw->PushClipRect(rowStart, rowEnd, true);
                draw->AddText({rowStart.x + 4, rowStart.y + ImGui::GetStyle().FramePadding.y},
                              ImGui::GetColorU32(ImGuiCol_Text), file.c_str());
                draw->PopClipRect();
                ImGui::SetItemTooltip("%s", change.path.c_str());
                if (selected && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    openDiff(change, indexed);
                }
                if (ImGui::BeginPopupContextItem("FileActions")) {
                    if (ImGui::MenuItem(Local(context, "View diff", "差分を表示"), nullptr, false, enabled)) {
                        openDiff(change, indexed);
                    }
                    if (!conflicts && ImGui::MenuItem(indexed ? Local(context, "Unstage", "ステージを解除") : Local(context, "Stage", "ステージ"),
                                                      nullptr, false, canChangeFiles)) {
                        run(indexed ? Action::Unstage : Action::Stage, change.path, change.previousPath);
                    }
                    if (!indexed && !conflicts && change.state != "??" &&
                        ImGui::MenuItem(Local(context, "Discard working tree changes...", "作業ツリーの変更を破棄…"), nullptr, false, canChangeFiles && cleanScene)) {
                        discardPath_ = change.path;
                        confirmDiscard = true;
                    }
                    ImGui::EndPopup();
                }
                if (!conflicts) {
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!canChangeFiles);
                    if (Tool(indexed ? "-" : "+", "StageFile", indexed ? Local(context, "Unstage", "ステージを解除") :
                        Local(context, "Stage", "ステージ"), indexed ? nullptr : "add")) {
                        run(indexed ? Action::Unstage : Action::Stage, change.path, change.previousPath);
                    }
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    };
    // コミット欄を固定し、変更一覧だけをスクロールさせる。
    if (ImGui::BeginChild("ChangeList", {}, ImGuiChildFlags_None)) {
        if (conflictCount > 0) {
            group("Conflicts", Local(context, "Conflicts", "競合"), conflictCount, conflict, false, true);
        }
        if (stagedCount > 0) {
            group("Staged", Local(context, "Staged Changes", "ステージ済みの変更"), stagedCount, staged, true, false);
        }
        group("Working", Local(context, "Changes", "変更"), modifiedCount, modified, false, false);
        if (status.truncated) {
            ImGui::TextDisabled("%s", Local(context, "Showing the first 1,000 changes", "先頭1,000件の変更を表示しています"));
        }
    }
    ImGui::EndChild();
    if (confirmDiscard) {
        ImGui::OpenPopup("DiscardWorking");
    }
    if (ImGui::BeginPopupModal("DiscardWorking", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", Local(context, "Restore this file from the index?", "インデックスの内容でこのファイルを復元しますか？"));
        ImGui::TextUnformatted(discardPath_.c_str());
        ImGui::BeginDisabled(!enabled || !cleanScene || discardPath_.empty());
        if (ImGui::Button(Local(context, "Discard", "破棄")) && canChangeFiles && cleanScene && !discardPath_.empty()) {
            run(Action::Discard, discardPath_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(Local(context, "Cancel", "キャンセル"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (viewingDiff_) {
        ImGui::SetNextWindowSize({670, 400}, ImGuiCond_FirstUseEver);
        const auto title = diffPath_ + "###GitFileDiff";
        if (ImGui::Begin(title.c_str(), &viewingDiff_)) {
            if (!operation.busy && operation.truncated) {
                ImGui::TextWrapped("%s", Local(context, "Showing the first 256 KiB only.",
                    "先頭256 KiBのみ表示しています。"));
                if (ImGui::Button(Local(context, "Copy full diff command for Git Bash",
                        "全差分を表示する Git Bash コマンドをコピー"))) {
                    ImGui::SetClipboardText(fullDiffCommand_.c_str());
                }
            }
            if (operation.busy) {
                ImGui::TextDisabled("%s", Local(context, "Reading diff...", "差分を取得中…"));
            } else if (operation.output.empty()) {
                ImGui::TextDisabled("%s", Local(context, "No diff available", "表示できる差分がありません"));
            } else if (ImGui::BeginChild("Patch", {}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
                const std::string_view patch(operation.output);
                size_t start = 0;
                while (start < patch.size()) {
                    const auto end = patch.find('\n', start);
                    const auto line = patch.substr(start, end - start);
                    if (line.starts_with('+') && !line.starts_with("+++")) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.59f, 0.82f, 0.63f, 1));
                    } else if (line.starts_with('-') && !line.starts_with("---")) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.55f, 0.52f, 1));
                    } else {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_Text));
                    }
                    ImGui::TextUnformatted(line.data(), line.data() + line.size());
                    ImGui::PopStyleColor();
                    if (end == patch.npos) {
                        break;
                    }
                    start = end + 1;
                }
            }
            if (!operation.busy && !operation.output.empty()) {
                ImGui::EndChild();
            }
        }
        ImGui::End();
    }
}
}

