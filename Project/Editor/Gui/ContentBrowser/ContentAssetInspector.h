#pragma once
#include "Editor/Gui/Panels/IEditorPanel.h"
namespace NexusEngine::UI {
class MaterialEditorPanel final : public IEditorPanel {
public:
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float,2> InitialSize() const noexcept override;
    void Draw(const EditorContext& context) override;
};
bool DrawContentAssetInspector(const EditorContext &context);
}
