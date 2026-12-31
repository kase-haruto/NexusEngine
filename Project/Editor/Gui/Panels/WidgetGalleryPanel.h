#pragma once

#include "IEditorPanel.h"
#include <memory>
#include <string>

namespace NexusEngine {
/*-----------------------------------------------------------------------------------------
 * WidgetGalleryPanel
 * - 共通Editor Widgetを、実SceneやAssetから独立した値で試せる開発者用パネル。
 * - 表示のTheme・倍率・幅はGallery内に限定し、Project/User設定へ書き込まない。
 *---------------------------------------------------------------------------------------*/
class WidgetGalleryPanel final : public IEditorPanel {
public:
    enum class Appearance { Current, Dark, Light };
    enum class PreviewWidth { Available, Narrow, Standard, Wide };
    WidgetGalleryPanel();
    ~WidgetGalleryPanel() override;
    std::string_view Id() const noexcept override;
    std::string_view TitleKey() const noexcept override;
    std::array<float, 2> InitialSize() const noexcept override;
    void Draw(const EditorContext& context) override;

    // Galleryの操作と検証から同じ局所表示状態を使う。scale=0は現在値。
    void SetPresentation(Appearance appearance, float scale, PreviewWidth width);
    void SetSearch(std::string query);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
