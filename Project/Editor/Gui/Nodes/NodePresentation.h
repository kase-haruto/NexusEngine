#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace NexusEngine::UI {
enum class PinDirection { Input, Output };
enum class PinShape { Circle, Triangle };

struct PinStyle {
    uint32_t color;
    PinShape shape = PinShape::Circle;
};

// 記述子は DrawNode の呼び出し中だけ参照する。値の変更先と履歴は呼び出し元が所有する。
struct PinDef {
    int id;
    std::string name;
    std::string type;
    PinDirection direction = PinDirection::Input;
    bool connected = false;
    std::function<void()> drawDefault;
    bool ShowsDefault() const;
};

struct NodeDef {
    int id;
    std::string title;
    std::string category;
    std::vector<PinDef> pins;
    int bodyId = 0;
    std::function<void()> body;
    bool draggable = true;
    bool error = false;
    std::string diagnostic;
};

struct WireDef {
    int id, output, input;
    std::string type;
    bool directed = false;
    bool active = false;
};

// 色は ImGui の packed RGBA。型名とカテゴリ名の解釈は各エディターの登録時に完結する。
struct NodeTheme {
    NodeTheme();
    /** Editorの現在色を描画構造にだけ反映。登録済みpin/category色は保持する。 */
    void ApplyEditorTheme();
    uint32_t TitleBackground(uint32_t categoryColor) const;
    uint32_t TitleText(uint32_t background) const;
    uint32_t grid, minor, major, surface, outline, shadow, selection, error, comment, text;
    uint32_t green, gold, purple, red, blue, slate, cyan, white, neutral;
    float spacing = 18, rounding = 6, radius = 4.5f, triangle = 11, wire = 2.4f;
    float emphasis = 2, shadowOffset = 4, commentMargin = 16, minimumWidth = 82;
    std::map<std::string, PinStyle, std::less<>> types;
    std::map<std::string, uint32_t, std::less<>> categories;
    PinStyle Pin(std::string_view type) const;
    uint32_t Header(std::string_view category) const;
};

struct PaletteEntry {
    int key;
    std::string name, category, aliases;
};

// メニューとキー操作を同じ要求へ変換し、実際の変更は描画終了後に行う。
/** UTF-8を壊さずASCIIを大小無視し、全検索語を含む候補を名前優先順で返す。 */
std::vector<size_t> RankPaletteEntries(const std::vector<PaletteEntry>& entries, std::string_view query);

struct NodeActions {
    bool copy = false, paste = false, duplicate = false, remove = false;
    void Shortcuts(bool focused, bool selected, bool hasClipboard);
    void Menu(bool selected, bool hasClipboard, bool canDuplicate, bool showDelete = true);
};
}
