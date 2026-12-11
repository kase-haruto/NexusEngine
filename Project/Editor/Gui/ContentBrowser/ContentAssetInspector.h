#pragma once
#include "Editor/Gui/Panels/IEditorPanel.h"
#include <string>
namespace NexusEngine::UI {
// パネル幅と表示状態は文書や履歴から独立し、エディターの個人設定へ保存する。
struct MaterialEditorLayout {
    float left = .23f, right = .23f, focusLeft = .27f;
    bool preview = true, details = true, maximized = false;
    bool initialized = false;
    std::string message;
    std::string graphClipboard; //< レイアウト設定と独立したセッション内のノードクリップボード。
};

class MaterialEditorPanel final : public IEditorPanel {
public:
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float,2> InitialSize() const noexcept override;
    void Draw(const EditorContext& context) override;
    bool IsScrollable() const noexcept override;
private:
    MaterialEditorLayout layout_;
};
bool IsMaterialEditorFocused();

bool DrawContentAssetInspector(const EditorContext &context);
}
