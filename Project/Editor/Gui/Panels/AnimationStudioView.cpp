#include "AnimationStudioView.h"
#include <algorithm>

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
AnimationStudioView::AnimationStudioView(AnimationStudioDocument& document) : document_(document) {
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::Draw(const EditorContext& context) {
    auto& document = document_;
    toolbar_.BeginFrame(context, document);
    if(!toolbar_.Draw(context, document)) {
        return;
    }
    // 共有ツールバーの下にプレビューと編集領域を並べ、各列のスクロールを独立させる。
    ImGui::Text("%s%s", document.reference.c_str(), document.dirty ? " *" : "");
    ImGui::SameLine();
    ImGui::Checkbox("Preview Pane", &previewPaneOpen_);
    const float paneHeight = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);
    if(previewPaneOpen_) {
        if(!ImGui::BeginTable("StudioLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
            return;
        }
        ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, .30f);
        ImGui::TableSetupColumn("Editor", ImGuiTableColumnFlags_WidthStretch, .70f);
        ImGui::TableNextColumn();
        if(ImGui::BeginChild("StudioPreview", {0, paneHeight}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse)) {
            preview_.Draw(context, document, widgets_);
        }
        ImGui::EndChild();
        ImGui::TableNextColumn();
    }
    if(ImGui::BeginChild("StudioEditor", {0, paneHeight}, ImGuiChildFlags_Borders)) {
        const auto before = document.value;
        bool changed = false;
        if(auto* clip = std::get_if<AnimationClipDocument>(&document.value)) {
            DrawClip(context, *clip, changed);
        } else if(auto* controller = std::get_if<AnimatorDocument>(&document.value)) {
            DrawController(context, *controller, changed);
        } else {
            DrawTimeline(context, std::get<TimelineDocument>(document.value), changed);
        }
        if(changed) {
            document.Changed(before, ImGui::IsAnyItemActive());
        }
        AnimationStudioInput::HandleShortcuts(document);
        AnimationStudioDiagnostics::DrawDocument(document);
    }
    ImGui::EndChild();
    if(previewPaneOpen_) {
        ImGui::EndTable();
    }
}
} // namespace NexusEngine
