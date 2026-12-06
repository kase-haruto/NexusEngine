#include "AnimationStudioView.h"
#include "Editor/Core/EditorSession.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioDiagnostics::DrawDocument(AnimationStudioDocument& document) {
    if(!document.status.empty()) {
        ImGui::TextWrapped("%s", document.status.c_str());
    }
    if(auto* level = document.PreviewLevel(); level && !level->Animations().Diagnostics().empty()) {
        if(ImGui::CollapsingHeader("アニメーションの警告", ImGuiTreeNodeFlags_DefaultOpen)) {
            for(const auto& message : level->Animations().Diagnostics()) {
                ImGui::TextWrapped("%s", message.c_str());
            }
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioDiagnostics::DrawPreview(const EditorContext& context) {
    // 描画前の失敗もPreviewの近くに表示し、Sceneのオーバーレイ設定に依存させない。
    const auto& diagnostics = context.session.Diagnostics().Items();
    for(const auto* key : {"animationStudio.preview.scene", "preview.assets", "preview.renderer"}) {
        if(const auto item = diagnostics.find(key); item != diagnostics.end()) {
            ImGui::TextWrapped("%s", item->second.text.c_str());
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
const AnimationControllerPlayer* AnimationStudioDiagnostics::ControllerInputs(const EditorContext& context, const AnimationStudioDocument& document) {
    auto* level = document.PreviewLevel() ? document.PreviewLevel() : context.session.GetPlayLevel();
    if(!level) {
        return nullptr;
    }
    const auto target = level->FindEntity(document.PreviewLevel() ? document.PreviewTarget() : context.session.GetSelection());
    if(const auto* skeletal = target.GetComponent<SkeletalAnimationComponent>();
        skeletal && !skeletal->directPlayback && SameAssetReference(document.root, skeletal->controllerAsset, document.reference)) {
        return &skeletal->controller;
    }
    if(const auto* keyframe = target.GetComponent<KeyframeAnimationComponent>();
        keyframe && !keyframe->directPlayback && SameAssetReference(document.root, keyframe->controllerAsset, document.reference)) {
        return &keyframe->controller;
    }
    return nullptr;
}
} // namespace NexusEngine
