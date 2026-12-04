#include "TerminalSession.h"
#include <algorithm>
#include <cctype>

namespace NexusEngine {
namespace {
namespace fs = std::filesystem;

fs::path DirectoryFromHint(std::string value) {
    if (value.size() > 1 && value.front() == '"' && value.back() == '"') {
        value = value.substr(1, value.size() - 2);
    }
    // Git for Windowsの既定タイトルに含まれるMSYSパスをWin32パスへ変換する。
    if (value.size() >= 2 && value[0] == '/' && std::isalpha(static_cast<unsigned char>(value[1])) &&
        (value.size() == 2 || value[2] == '/')) {
        value = value.substr(1, 1) + ":/" + (value.size() > 2 ? value.substr(3) : "");
    }
    if (value.empty() || value.find('\0') != value.npos) {
        return {};
    }
    try {
        const auto path = fs::path(std::u8string(value.begin(), value.end()));
        return path.is_absolute() ? path : fs::path{};
    } catch (const fs::filesystem_error&) {
        return {};
    }
}
}

TerminalBuffer::TerminalBuffer() {
    vt = vterm_new(24, 80);
    vterm_set_utf8(vt, 1);
    screen_ = vterm_obtain_screen(vt);
    vterm_screen_enable_reflow(screen_, true);
    vterm_screen_enable_altscreen(screen_, 1);
    static const VTermScreenCallbacks callbacks = [] {
        VTermScreenCallbacks value{};
        value.settermprop = [](VTermProp prop, VTermValue* change, void* user) {
            auto& self = *static_cast<TerminalBuffer*>(user);
            switch (prop) {
            case VTERM_PROP_CURSORVISIBLE:
                self.cursorVisible = change->boolean != 0;
                break;
            case VTERM_PROP_CURSORBLINK:
                self.cursorBlink = change->boolean != 0;
                break;
            case VTERM_PROP_CURSORSHAPE:
                self.cursorShape = change->number;
                break;
            case VTERM_PROP_ALTSCREEN:
                self.alternate = change->boolean != 0;
                break;
            case VTERM_PROP_TITLE: {
                const auto fragment = change->string;
                if (fragment.initial) {
                    self.osc_.clear();
                }
                if (fragment.len && self.osc_.size() + fragment.len < 32768) {
                    self.osc_.append(fragment.str, fragment.len);
                }
                if (fragment.final) {
                    const auto pos = self.osc_.find(':');
                    if (pos != std::string::npos && self.osc_.substr(pos + 1).starts_with('/')) {
                        self.directoryHint = self.osc_.substr(pos + 1);
                    }
                }
                break;
            }
            default:
                break;
            }
            return 1;
        };
        value.sb_pushline = [](int columns, const VTermScreenCell* cells, void* user) {
            auto& self = *static_cast<TerminalBuffer*>(user);
            self.history_.emplace_back(cells, cells + columns);
            ++self.pushed;
            self.Trim();
            return 1;
        };
        value.sb_popline = [](int columns, VTermScreenCell* cells, void* user) {
            auto& self = *static_cast<TerminalBuffer*>(user);
            if (self.history_.empty()) {
                return 0;
            }
            const auto& last = self.history_.back();
            std::copy_n(last.begin(), std::min(columns, static_cast<int>(last.size())), cells);
            for (auto i = static_cast<int>(last.size()); i < columns; ++i) {
                cells[i] = {};
                cells[i].width = 1;
            }
            self.history_.pop_back();
            return 1;
        };
        value.sb_clear = [](void* user) {
            static_cast<TerminalBuffer*>(user)->history_.clear();
            return 1;
        };
        return value;
    }();
    static const VTermStateFallbacks fallbacks = [] {
        VTermStateFallbacks value{};
        value.osc = [](int command, VTermStringFragment fragment, void* user) {
            auto& self = *static_cast<TerminalBuffer*>(user);
            if (command != 9) {
                return 0;
            }
            if (fragment.initial) {
                self.osc_.clear();
            }
            if (fragment.len && self.osc_.size() + fragment.len < 32768) {
                self.osc_.append(fragment.str, fragment.len);
            }
            if (fragment.final && self.osc_.starts_with("9;")) {
                self.directoryHint = self.osc_.substr(2);
            }
            return 1;
        };
        return value;
    }();
    vterm_screen_set_callbacks(screen_, &callbacks, this);
    vterm_screen_set_unrecognised_fallbacks(screen_, &fallbacks, this);
    vterm_screen_reset(screen_, 1);
}

TerminalBuffer::~TerminalBuffer() {
    vterm_free(vt);
}

void TerminalBuffer::Feed(std::string_view bytes) {
    if (!bytes.empty()) {
        vterm_input_write(vt, bytes.data(), bytes.size());
        vterm_screen_flush_damage(screen_);
    }
}

void TerminalBuffer::Resize(int columns, int rows) {
    if (columns != Columns() || rows != Rows()) {
        vterm_set_size(vt, rows, columns);
    }
}

void TerminalBuffer::Clear() {
    // SGRやキーボードモードを維持して表示だけを消す。
    Feed("\x1b[3J\x1b[2J");
    history_.clear();
}

void TerminalBuffer::SetScrollback(int limit) {
    scrollback_ = limit;
    Trim();
}

void TerminalBuffer::Trim() {
    while (history_.size() > static_cast<size_t>(scrollback_)) {
        history_.pop_front();
    }
}

int TerminalBuffer::Columns() const {
    int columns = 0;
    vterm_get_size(vt, nullptr, &columns);
    return columns;
}

int TerminalBuffer::Rows() const {
    int rows = 0;
    vterm_get_size(vt, &rows, nullptr);
    return rows;
}

int TerminalBuffer::History() const {
    return alternate ? 0 : static_cast<int>(history_.size());
}

VTermScreenCell TerminalBuffer::Cell(int row, int column) const {
    VTermScreenCell cell{};
    cell.width = 1;
    cell.fg.type = VTERM_COLOR_DEFAULT_FG;
    cell.bg.type = VTERM_COLOR_DEFAULT_BG;
    if (row < History()) {
        const auto& line = history_[row];
        if (column < static_cast<int>(line.size())) {
            return line[column];
        }
    } else if (column < Columns()) {
        vterm_screen_get_cell(screen_, {row - History(), column}, &cell);
    }
    return cell;
}

std::string TerminalBuffer::Line(int row, int first, int last) const {
    const int width = row < History() ? static_cast<int>(history_[row].size()) : Columns();
    std::string line;
    for (int column = first, end = last < 0 ? width : std::min(width, last); column < end; ++column) {
        const auto cell = Cell(row, column);
        if (cell.chars[0] == 0) {
            line += ' ';
        } else {
            line += Glyph(cell);
        }
    }
    const auto lastText = line.find_last_not_of(' ');
    line.resize(lastText == line.npos ? 0 : lastText + 1);
    return line;
}

VTermPos TerminalBuffer::Cursor() const {
    VTermPos position{};
    vterm_state_get_cursorpos(vterm_obtain_state(vt), &position);
    return position;
}

VTermColor TerminalBuffer::Color(VTermColor color) const {
    vterm_screen_convert_color_to_rgb(screen_, &color);
    return color;
}

std::string TerminalBuffer::Glyph(const VTermScreenCell& cell) {
    std::string glyph;
    if (cell.chars[0] != UINT32_MAX) {
        for (const auto cp : cell.chars) {
            if (!cp) {
                break;
            }
            AppendUtf8(glyph, cp);
        }
    }
    return glyph;
}

void TerminalBuffer::AppendUtf8(std::string& text, uint32_t cp) {
    char bytes[4];
    int size = 0;
    if (cp <= 0x7f) {
        bytes[size++] = static_cast<char>(cp);
    } else if (cp <= 0x7ff) {
        bytes[size++] = static_cast<char>(0xc0 | (cp >> 6));
    } else if (cp <= 0xffff) {
        bytes[size++] = static_cast<char>(0xe0 | (cp >> 12));
        bytes[size++] = static_cast<char>(0x80 | ((cp >> 6) & 63));
    } else if (cp <= 0x10ffff) {
        bytes[size++] = static_cast<char>(0xf0 | (cp >> 18));
        bytes[size++] = static_cast<char>(0x80 | ((cp >> 12) & 63));
        bytes[size++] = static_cast<char>(0x80 | ((cp >> 6) & 63));
    }
    if (size > 0 && cp > 0x7f) {
        bytes[size++] = static_cast<char>(0x80 | (cp & 63));
    }
    text.append(bytes, static_cast<size_t>(size));
}

TerminalSession::TerminalSession(unsigned sessionId, TerminalShell kind, fs::path cwd)
    : id(sessionId), shell(kind), directory(std::move(cwd)), backend(shell, directory, 80, 24) {
    vterm_output_set_callback(buffer.vt, [](const char* data, size_t size, void* user) {
        static_cast<TerminalBackend*>(user)->Send({data, size});
    }, &backend);
}

void TerminalSession::Update(int scrollback) {
    buffer.SetScrollback(scrollback);
    const auto bytes = backend.Read();
    receivedOutput |= !bytes.empty();
    buffer.Feed(bytes);
    if (!buffer.directoryHint.empty()) {
        if (auto path = DirectoryFromHint(buffer.directoryHint); !path.empty()) {
            directory = std::move(path);
        }
        buffer.directoryHint.clear();
    }
}

void TerminalSession::Resize(int columns, int rows) {
    if (columns != buffer.Columns() || rows != buffer.Rows()) {
        buffer.Resize(columns, rows);
        backend.Resize(columns, rows);
    }
}

void TerminalSession::Paste(std::string_view text) {
    // VTのbracketed-pasteモードに合わせて送信する。同時に改行をCRへ正規化する。
    std::string normalized;
    for (size_t i = 0; i < text.size() && i < 128 * 1024; ++i) {
        if (text[i] != '\n' || i == 0 || text[i - 1] != '\r') {
            normalized += text[i] == '\n' ? '\r' : text[i];
        }
    }
    vterm_keyboard_start_paste(buffer.vt);
    backend.Send(normalized);
    vterm_keyboard_end_paste(buffer.vt);
}

TerminalSession& TerminalSessionManager::Start(TerminalShell shell, const fs::path& directory) {
    sessions.push_back(std::make_unique<TerminalSession>(nextId_++, shell, directory));
    return *sessions.back();
}

void TerminalSessionManager::Close(unsigned id) {
    for (auto it = sessions.begin(); it != sessions.end(); ++it) {
        if ((*it)->id == id) {
            (*it)->backend.Stop();
            closing_.push_back(std::move(*it));
            sessions.erase(it);
            return;
        }
    }
}

void TerminalSessionManager::Update(int scrollback) {
    for (auto& session : sessions) {
        session->Update(scrollback);
    }
    std::erase_if(closing_, [](const auto& session) { return session->backend.Finished(); });
}

TerminalSession* TerminalSessionManager::Find(unsigned id) const {
    for (const auto& session : sessions) {
        if (session->id == id) {
            return session.get();
        }
    }
    return nullptr;
}
}
