#include "AnimationStudioView.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Services/LocalizationService.h"

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioToolbar::BeginFrame(const EditorContext& context, AnimationStudioDocument& document) {
    document.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if(!ImGui::IsAnyItemActive()) {
        document.EndEdit();
    }
    // ドラフトを切り替えても、アセットごとの編集履歴を保持する。
    if(pendingNew_ >= 0 || document.pendingOpen) {
        document.StopPreview(context.session);
        if(pendingNew_ >= 0) {
            mode_ = pendingNew_;
            document.New(pendingNew_);
            pendingNew_ = -1;
        } else {
            const auto opened = document.SwitchTo(*document.pendingOpen);
            document.Report(opened);
            if(opened) {
                mode_ = static_cast<int>(document.value.index());
                document.preview = document.pendingPreview;
            }
            document.pendingOpen.reset();
            document.pendingPreview = false;
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////
bool AnimationStudioToolbar::Draw(const EditorContext& context, AnimationStudioDocument& document) {
    constexpr const char* modes[] = {"Clip", "Controller", "Timeline"};
    constexpr const char* extensions[] = {".nxanim", ".nxcontroller", ".nxtimeline"};
    for(int kind = 0; kind < 3; ++kind) {
        if(kind > 0) {
            ImGui::SameLine();
        }
        if(kind == mode_) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        const bool selected = kind == mode_;
        if(ImGui::Button(modes[kind])) {
            if(kind != mode_) {
                document.StopPreview(context.session);
                if(document.value.index() != static_cast<size_t>(kind)) {
                    document.RestoreMode(static_cast<size_t>(kind));
                }
            }
            mode_ = kind;
        }
        if(selected) {
            ImGui::PopStyleColor();
        }
    }
    if(UI::IconTextButton("file.new", context.text.Label("animation.studio.new", "NewAnimation").c_str())) {
        pendingNew_ = mode_;
    }
    ImGui::SameLine();
    if(UI::IconTextButton("file.open", context.text.Label("animation.studio.open", "OpenAnimation").c_str())) {
        ImGui::OpenPopup("OpenAnimationAsset");
    }
    if(ImGui::BeginDragDropTarget()) {
        if(const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
            const std::string dropped(static_cast<const char*>(payload->Data));
            const auto path = ResolveAnimationPath(document.root, dropped);
            if(path && path->extension() == extensions[mode_]) {
                document.pendingOpen = *path;
            }
        }
        ImGui::EndDragDropTarget();
    }
    if(ImGui::BeginPopup("OpenAnimationAsset")) {
        for(const auto& asset : document.OpenableAssets(extensions[mode_])) {
            if(ImGui::Selectable(asset.c_str())) {
                const auto path = ResolveAnimationPath(document.root, asset);
                if(path) {
                    document.pendingOpen = *path;
                }
            }
        }
        ImGui::EndPopup();
    }
    const bool activeMode = document.value.index() == static_cast<size_t>(mode_);
    if(!activeMode) {
        ImGui::TextUnformatted(context.text.Text("animation.studio.empty").c_str());
        return false;
    }
    ImGui::SameLine();
    if(UI::IconTextButton("file.save", context.text.Label("file.save", "SaveAnimation").c_str())) {
        document.Report(document.Save());
    }
    ImGui::SameLine();
    if(UI::IconTextButton("file.saveAs", context.text.Label("file.saveAs", "CopyAnimation").c_str())) {
        const auto extension = document.reference.find_last_of('.');
        saveAsPath_ = document.reference;
        saveAsPath_.insert(extension == std::string::npos ? saveAsPath_.size() : extension, "_Copy");
        ImGui::OpenPopup("SaveAnimationAs");
    }
    if(ImGui::BeginPopup("SaveAnimationAs")) {
        AnimationStudioWidgets::TextField("Assets relative path", saveAsPath_);
        if(ImGui::Button(context.text.Label("file.save", "ConfirmSaveAs").c_str())) {
            const auto saved = document.SaveAs(saveAsPath_);
            document.Report(saved);
            if(saved) {
                ImGui::CloseCurrentPopup();
            }
        }
        if(document.error) {
            ImGui::TextWrapped("%s", document.status.c_str());
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button(context.text.Label("animation.studio.validate", "ValidateAnimation").c_str())) {
        const auto result = std::visit([](const auto& asset) {
            return ValidateAnimationDocument(asset);
        }, document.value);
        document.Report(result);
        if(result) {
            document.status = "Validation passed.";
        }
    }
    ImGui::SameLine();
    if(UI::IconTextButton("back", context.text.Label("edit.undo", "UndoAnimation").c_str())) {
        document.Undo();
    }
    ImGui::SameLine();
    if(UI::IconTextButton("forward", context.text.Label("edit.redo", "RedoAnimation").c_str())) {
        document.Redo();
    }
    ImGui::SameLine();
    if(ImGui::Button("選択Entityへ設定")) {
        document.Report(document.Attach(context.session));
    }
    ImGui::SameLine();
    if(ImGui::Button("モデルから取り込み")) {
        ImGui::OpenPopup("ImportModelAnimations");
    }
    if(ImGui::BeginPopup("ImportModelAnimations")) {
        for(const auto* extension : {".gltf", ".glb"}) {
            for(const auto& asset : document.Assets(extension)) {
                if(ImGui::Selectable(asset.c_str())) {
                    auto path = ResolveAnimationPath(document.root, asset);
                    if(path) {
                        document.Report(document.ImportModel(*path));
                    }
                }
            }
        }
        ImGui::EndPopup();
    }
    return true;
}
} // namespace NexusEngine
