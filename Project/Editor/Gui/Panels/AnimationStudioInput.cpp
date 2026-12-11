#include "AnimationStudioView.h"

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioInput::HandleShortcuts(AnimationStudioDocument& document) {
    if(document.focused && ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput) {
        if(ImGui::IsKeyPressed(ImGuiKey_S, false)) {
            document.Report(document.Save());
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
            document.Undo();
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
            document.Redo();
        }
    }
}

} // namespace NexusEngine
