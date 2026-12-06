#pragma once
#include "IEditorPanel.h"
#include "AnimationStudioView.h"

namespace NexusEngine {
/** 同じアセットをClip/Animator/Timelineの各編集画面から扱う。 */
class AnimationStudioPanel final : public IEditorPanel {
public:
    explicit AnimationStudioPanel(AnimationStudioDocument& document);
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    bool IsScrollable() const noexcept override;
    void Draw(const EditorContext& context) override;
private:
    AnimationStudioView view_; //< ドキュメントに接続された編集画面
};
}
