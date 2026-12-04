#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "AnimationStudioPanel.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Runtime/Scene/Components/AnimatorComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <set>
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
namespace {
/** \brief 編集中のControllerで動いている個体だけを診断表示に使う。 */
const AnimationControllerPlayer* ControllerInputs(const EditorContext& context, const AnimationStudioDocument& document) {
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
bool TextField(const char* label, std::string& value, ImGuiInputTextFlags flags = 0) {
    std::array<char, 2048> buffer{};
    std::memcpy(buffer.data(), value.data(), (std::min)(value.size(), buffer.size()-1));
    if(ImGui::InputText(label, buffer.data(), buffer.size(), flags)) {
        value = buffer.data();
        return true;
    }
    return false;
}
bool Choice(const char* label, std::string& value, std::initializer_list<const char*> choices) {
    bool changed = false;
    if(ImGui::BeginCombo(label, value.c_str())) {
        for(const auto* choice : choices) {
            if(ImGui::Selectable(choice, value == choice)) {
                value = choice;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}
std::vector<float> PropertyNumbers(const PropertyValue& value) {
    return std::visit([](const auto& item) -> std::vector<float> {
        using T = std::decay_t<decltype(item)>;
        if constexpr(std::is_same_v<T, float> || std::is_same_v<T, int> || std::is_same_v<T, bool>) {
            return {static_cast<float>(item)};
        } else if constexpr(std::is_same_v<T, std::array<float, 2>> || std::is_same_v<T, std::array<float, 3>> || std::is_same_v<T, std::array<float, 4>>) {
            return {item.begin(), item.end()};
        } else {
            return {};
        }
    }, value);
}
std::string TrackLabel(const AnimationTrack& track) {
    if(track.component != "$node") {
        return (track.target.empty() ? "" : track.target + "/") + track.component + "." + track.property;
    }
    std::string path;
    size_t offset = 0;
    while(offset < track.target.size()) {
        const auto colon = track.target.find(':', offset);
        if(colon == std::string::npos) {
            break;
        }
        size_t length = 0;
        try {
            length = std::stoul(track.target.substr(offset, colon-offset));
        } catch(const std::exception&) {
            break;
        }
        if(colon+1+length > track.target.size()) {
            break;
        }
        if(!path.empty()) {
            path += "/";
        }
        path += track.target.substr(colon+1,length);
        offset = colon+length+2;
    }
    return path + "." + track.property;
}
const PropertyDescriptor* FindProperty(const TypeRegistry& types, const AnimationTrack& track) {
    const auto* type = types.Find(track.component);
    if(!type) {
        return nullptr;
    }
    const auto found = std::ranges::find(type->properties, track.property, &PropertyDescriptor::id);
    return found == type->properties.end() ? nullptr : &*found;
}
void InsertKey(AnimationTrack& track, float time, const std::vector<float>& value) {
    const auto found = std::ranges::find_if(track.keys, [time](const auto& key) { return std::abs(key.time - time) < .0001f; });
    if(found != track.keys.end()) {
        found->value = value;
    } else {
        track.keys.push_back({time, value, {}, {}});
        std::ranges::sort(track.keys, {}, &AnimationKey::time);
    }
}
}
AnimationStudioPanel::AnimationStudioPanel(AnimationStudioDocument& document) : document_(document) {
}
std::string_view AnimationStudioPanel::Id() const noexcept {
    return "AnimationStudio";
}
std::string_view AnimationStudioPanel::TitleKey() const noexcept {
    return "panel.animationStudio";
}
std::array<float, 2> AnimationStudioPanel::InitialSize() const noexcept {
    return {1200, 750};
}
bool AnimationStudioPanel::IsScrollable() const noexcept {
    return false;
}
bool AnimationStudioPanel::AssetField(const EditorContext& context, const char* label, std::string& value, const char* extension) {
    ImGui::PushID(label);
    bool changed = false;
    const bool isClip = std::string_view(extension) == ".nxanim";
    const auto path = ResolveAssetReference(document_.root, value);
    std::error_code failure;
    const bool valid = path && std::filesystem::is_regular_file(*path, failure);
    const auto filename = valid ? AssetCatalog::Utf8(path->filename()) : value.empty() ? "Select asset…" : "Missing Asset";
    const float button = ImGui::GetFrameHeight();
    const float actionWidth = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 2;
    const float available = (std::min)(ImGui::GetContentRegionAvail().x, ImGui::CalcItemWidth());
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const bool showActions = available > button * 5;
    if(ImGui::Button("##Reference", {(std::max)(1.0f, available - (showActions ? 2 * (actionWidth + gap) : 0)), button})) {
        if(isClip) {
            clipSearch_[0] = '\0';
        }
        ImGui::OpenPopup("AssetPicker");
    }
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    const auto icon = std::string_view(extension) == "model" ? "asset_model" :
        std::string_view(extension) == ".curve" ? "asset_curve" : "asset_animation";
    if(max.x - min.x > button) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);
        UI::DrawEditorIcon(icon, {min.x + 3, min.y + 3}, button - 6);
        const auto color = !value.empty() && !valid ? ImGuiCol_TextDisabled : ImGuiCol_Text;
        draw->AddText({min.x + button, min.y + ImGui::GetStyle().FramePadding.y}, ImGui::GetColorU32(color), filename.c_str());
        draw->PopClipRect();
    }
    if(ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s\n%s\n%s", label, valid ? AssetCatalog::Utf8(*path).c_str() : filename.c_str(), value.c_str());
    }
    if(ImGui::BeginDragDropTarget()) {
        if(const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
            const auto dropped = std::filesystem::path(reinterpret_cast<const char8_t*>(payload->Data));
            const auto relative = dropped.lexically_relative(document_.root);
            const bool model = std::string_view(extension) == "model" && (dropped.extension() == ".gltf" || dropped.extension() == ".glb");
            if(!relative.empty() && !relative.is_absolute() && *relative.begin() != ".." && (dropped.extension() == extension || model)) {
                const auto text = relative.generic_u8string();
                value.assign(reinterpret_cast<const char*>(text.data()), text.size());
                const auto identity = EnsureAssetIdentity(document_.root, dropped);
                if(identity) {
                    value = *identity;
                }
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    const auto reveal = [&] {
        context.browser->revealAsset = *path;
        if(context.browser->showBrowser) {
            context.browser->showBrowser();
        }
    };
    const bool canReveal = valid && context.browser;
    if(ImGui::BeginPopupContextItem("AssetActions")) {
        if(ImGui::MenuItem("Show in Content Browser", nullptr, false, canReveal)) {
            reveal();
        }
        if(ImGui::MenuItem("Clear reference", nullptr, false, !value.empty())) {
            value.clear();
            changed = true;
        }
        ImGui::EndPopup();
    }
    if(showActions) {
        ImGui::SameLine();
        if(UI::IconButton("search", "Show in Content Browser", canReveal)) {
            reveal();
        }
        ImGui::SameLine();
        if(UI::IconButton("edit.delete", "Clear reference", !value.empty())) {
            value.clear();
            changed = true;
        }
    }
    if(ImGui::BeginPopup("AssetPicker")) {
        if(isClip) {
            if(ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
            ImGui::InputTextWithHint("##ClipSearch", "Search clips by name or path", clipSearch_.data(), clipSearch_.size());
            // 一覧だけをスクロールさせ、検索欄は常に操作できるようにする。
            ImGui::BeginChild("ClipResults", {ImGui::GetFontSize() * 24, ImGui::GetTextLineHeightWithSpacing() * 10});
        }
        const ImGuiTextFilter filter(isClip ? clipSearch_.data() : "");
        bool hasMatches = false;
        for(const auto& asset : document_.Assets(extension)) {
            if(!filter.PassFilter(asset.c_str())) {
                continue;
            }
            hasMatches = true;
            if(ImGui::Selectable(asset.c_str(), valid && *path == document_.root / std::filesystem::path(reinterpret_cast<const char8_t*>(asset.c_str())))) {
                value = asset;
                const auto file = document_.root / std::filesystem::path(reinterpret_cast<const char8_t*>(asset.c_str()));
                const auto identity = EnsureAssetIdentity(document_.root, file);
                if(identity) {
                    value = *identity;
                }
                changed = true;
                if(isClip) {
                    // 子ウィンドウ内の選択を確定し、親のピッカーを閉じる。
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        if(isClip) {
            if(!hasMatches) {
                ImGui::TextDisabled("No matching clips");
            }
            ImGui::EndChild();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}
void AnimationStudioPanel::Draw(const EditorContext& context) {
    auto& document = document_;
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
    if(document.exitRequested) {
        if(document.HasUnsaved()) {
            ImGui::OpenPopup("未保存のアニメーション");
        } else {
            document.exitRequested = false;
            document.exitReady = true;
        }
    }
    if(ImGui::BeginPopupModal("未保存のアニメーション", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("編集中のすべてのアニメーションを保存しますか？");
        bool proceed = false;
        if(ImGui::Button("すべて保存して終了")) {
            const auto result = document.SaveAll();
            document.Report(result);
            proceed = result.has_value();
        }
        ImGui::SameLine();
        if(ImGui::Button("破棄して終了")) {
            document.DiscardOnExit();
            proceed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル")) {
            document.exitRequested = false;
            ImGui::CloseCurrentPopup();
        }
        if(proceed) {
            document.StopPreview(context.session);
            document.exitRequested = false;
            document.exitReady = true;
            ImGui::CloseCurrentPopup();
        } else if(document.error) {
            ImGui::TextWrapped("%s", document.status.c_str());
        }
        ImGui::EndPopup();
    }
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
        return;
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
        TextField("Assets relative path", saveAsPath_);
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
            DrawPreview(context);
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
    ImGui::EndChild();
    if(previewPaneOpen_) {
        ImGui::EndTable();
    }
}
void AnimationStudioPanel::DrawPreview(const EditorContext& context) {
    auto& document = document_;
    ImGui::SeparatorText("Preview");
    const bool visible = document.preview && !context.session.IsPlaying();
    document.previewImageVisible = visible;
    const auto image = visible && context.viewport && context.viewport->IsStudioPreviewRendering()
        ? context.viewport->CameraPreviewImage() : std::nullopt;
    const float width = (std::max)(1.0f, ImGui::GetContentRegionAvail().x);
    const ImVec2 imageSize{width, width * 9 / 16};
    // この領域だけホイールを止める。カメラドラッグは押下した画像がボタンを離すまで所有する。
    constexpr auto canvasFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if(ImGui::BeginChild("PreviewCanvas", imageSize, ImGuiChildFlags_None, canvasFlags)) {
        ImGui::InvisibleButton("Camera", imageSize, ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        const auto min = ImGui::GetItemRectMin();
        const auto max = ImGui::GetItemRectMax();
        auto* draw = ImGui::GetWindowDrawList();
        if(image && image->IsValid()) {
            draw->AddImage(static_cast<ImTextureID>(image->nativeId), min, max);
            const auto& io = ImGui::GetIO();
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
                document.previewYaw += io.MouseDelta.x * .012f;
                document.previewPitch = std::clamp(document.previewPitch + io.MouseDelta.y * .012f, -1.45f, 1.45f);
            }
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
                const auto scale = document.previewDistance * .002f;
                document.previewPan = document.previewPan + Vector3{-std::cos(document.previewYaw) * io.MouseDelta.x * scale,
                    io.MouseDelta.y * scale, std::sin(document.previewYaw) * io.MouseDelta.x * scale};
            }
            if(ImGui::IsItemHovered() || ImGui::IsItemActive()) {
                document.previewDistance = std::clamp(document.previewDistance * std::pow(.85f, io.MouseWheel), .15f, 1000.0f);
            }
        } else {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg));
            const auto hint = visible ? context.text.Text("viewport.previewPending") : context.text.Text("animation.studio.previewHint");
            draw->AddText({min.x + 8, min.y + 8}, ImGui::GetColorU32(ImGuiCol_TextDisabled), hint.c_str());
        }
    }
    ImGui::EndChild();
    if(visible) {
        // 描画前の失敗もPreviewの近くに表示し、Sceneのオーバーレイ設定に依存させない。
        const auto& diagnostics = context.session.Diagnostics().Items();
        for(const auto* key : {"animationStudio.preview.scene", "preview.assets", "preview.renderer"}) {
            if(const auto item = diagnostics.find(key); item != diagnostics.end()) {
                ImGui::TextWrapped("%s", item->second.text.c_str());
            }
        }
    }
    if(ImGui::Checkbox("プレビュー", &document.preview)) {
        if(!document.preview) {
            document.StopPreview(context.session);
        }
    }
    ImGui::SameLine();
    const auto play = document.playing ? "play.pause" : "play.start";
    if(UI::EditorIconButton(play, context.text.Label(play, "StudioTransport").c_str())) {
        document.preview = true;
        document.playing = !document.playing;
    }
    ImGui::SameLine();
    if(UI::EditorIconButton("play.stop", context.text.Label("play.stop", "StudioStop").c_str())) {
        document.time = 0;
        document.StopPreview(context.session);
    }
    if(document.value.index() != 1) {
        const auto* clip = std::get_if<AnimationClipDocument>(&document.value);
        const float duration = clip ? clip->duration : std::get<TimelineDocument>(document.value).duration;
        ImGui::Checkbox("Loop", &document.previewLoop);
        ImGui::SameLine();
        if(ImGui::Button("-1f")) {
            document.time = (std::max)(0.0f, document.time - 1.0f / 60.0f);
            document.preview = true;
            document.playing = false;
        }
        ImGui::SetItemTooltip("1/60 秒");
        ImGui::SameLine();
        if(ImGui::Button("+1f")) {
            document.time = (std::min)(duration, document.time + 1.0f / 60.0f);
            document.preview = true;
            document.playing = false;
        }
        ImGui::SetItemTooltip("1/60 秒");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .58f);
        if(ImGui::SliderFloat("##PreviewTime", &document.time, 0.0f, duration, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
            document.preview = true;
            document.playing = false;
        }
        ImGui::SameLine();
        ImGui::Text("/ %.3f s", duration);
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .55f);
    ImGui::SliderFloat("Speed", &document.previewSpeed, 0.1f, 3.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
    if(const auto* controller = std::get_if<AnimatorDocument>(&document.value)) {
        DrawPreviewParameters(*controller);
    }
    if(visible && ImGui::CollapsingHeader("Preview Settings")) {
        {
            UI::PropertyTable table("PreviewAssetRows");
            if(table.Row("Mesh", "空欄の場合はソース Mesh または球体を使用します")) {
                AssetField(context, "Preview Mesh", document.previewMesh, "model");
            }
            if(table.Row("Speed Curve")) {
                AssetField(context, "Preview Speed Curve", document.previewSpeedCurve, ".curve");
            }
        }
        if(const auto* timeline = std::get_if<TimelineDocument>(&document.value)) {
            const auto label = document.previewTimelineTarget.empty() ? "Root" : document.previewTimelineTarget.c_str();
            if(ImGui::BeginCombo("Preview Track Target", label)) {
                if(ImGui::Selectable("Root", document.previewTimelineTarget.empty())) {
                    document.previewTimelineTarget.clear();
                }
                std::set<std::string> targets;
                for(const auto& track : timeline->tracks) {
                    if(!track.target.empty() && targets.insert(track.target).second &&
                        ImGui::Selectable(track.target.c_str(), track.target == document.previewTimelineTarget)) {
                        document.previewTimelineTarget = track.target;
                    }
                }
                ImGui::EndCombo();
            }
        }
        ImGui::Checkbox("Grid", &document.previewGrid);
        ImGui::SameLine();
        ImGui::Checkbox("Bones", &document.previewBones);
        ImGui::SameLine();
        if(ImGui::Button("Focus Model")) {
            document.previewPan = {};
            document.previewDistance = 4;
        }
    }
}
void AnimationStudioPanel::DrawPreviewParameters(const AnimatorDocument& controller) {
    if(document_.preview && ImGui::CollapsingHeader("Preview Parameters", ImGuiTreeNodeFlags_DefaultOpen)) {
        // プレビュー入力を保存値と Undo 履歴から分離する。
        for(const auto& parameter : controller.parameters) {
            ImGui::PushID(parameter.name.c_str());
            auto entry = previewInputs_.try_emplace(parameter.name, parameter.value).first;
            auto& value = entry->second;
            bool edited = false;
            if(parameter.type == "Trigger") {
                edited = ImGui::Button(parameter.name.c_str());
                value = 1;
            } else if(parameter.type == "Bool") {
                bool enabled = value != 0;
                edited = ImGui::Checkbox(parameter.name.c_str(), &enabled);
                value = enabled ? 1.0f : 0.0f;
            } else if(parameter.type == "Int") {
                int integer = static_cast<int>(std::clamp(value, -2147483648.0f, 2147483520.0f));
                edited = ImGui::DragInt(parameter.name.c_str(), &integer);
                value = static_cast<float>(integer);
            } else {
                edited = ImGui::DragFloat(parameter.name.c_str(), &value, .01f);
            }
            if(edited) {
                document_.previewParameterChanges.insert_or_assign(parameter.name, value);
            }
            ImGui::PopID();
        }
    } else if(!document_.preview) {
        previewInputs_.clear();
    }
}
void AnimationStudioPanel::DrawClip(const EditorContext& context, AnimationClipDocument& clip, bool& changed) {
    ImGui::SeparatorText("Animation Clip");
    float minimumDuration = .001f;
    for(const auto& track : clip.tracks) {
        if(!track.keys.empty()) {
            minimumDuration = (std::max)(minimumDuration, track.keys.back().time);
        }
    }
    for(const auto& event : clip.events) {
        minimumDuration = (std::max)(minimumDuration, event.time);
    }
    if(ImGui::DragFloat("長さ（秒）", &clip.duration, .01f, minimumDuration, 100000, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
        changed = true;
        clip.durationExplicit = true;
    }
    changed |= ImGui::Checkbox("ループ", &clip.loop);
    if(EffectiveAnimationClipKind(clip) == AnimationClipKind::Skeletal) {
        UI::PropertyTable table("SkeletonRows");
        if(table.Row("Retarget Profile")) {
            changed |= AssetField(context, "Retarget Profile", clip.retargetProfile, ".nxretarget");
        }
        if(table.Row("Source Skeleton")) {
            changed |= AssetField(context, "Source Skeleton", clip.skeletonSource, "model");
        }
    }
    if(!clip.source.empty()) {
        const auto source = ResolveAssetReference(document_.root, clip.source);
        const auto label = source ? AssetCatalog::Utf8(source->filename()) : "Missing Asset";
        ImGui::TextWrapped("Source: %s / %s", label.c_str(), clip.clip.c_str());
        ImGui::SetItemTooltip("%s", clip.source.c_str());
        if(ImGui::Button("編集可能なキーへ展開")) {
            document_.Report(document_.MakeEditable());
        }
    }
    if(ImGui::Button("Property Trackを追加")) {
        ImGui::OpenPopup("AddAnimatedProperty");
    }
    if(ImGui::BeginPopup("AddAnimatedProperty")) {
        auto entity = context.session.GetSelectedEntity();
        for(const auto& [id, type] : context.types.Types()) {
            if(!entity.IsAlive() || !type.contains(entity)) {
                continue;
            }
            for(const auto& property : type.properties) {
                if(clip.kind == AnimationClipKind::Keyframe && !property.animatable) {
                    continue;
                }
                const auto value = property.get(entity);
                const auto numbers = value ? PropertyNumbers(*value) : std::vector<float>{};
                if(numbers.empty()) {
                    continue;
                }
                const auto label = id + "." + property.id;
                if(ImGui::Selectable(label.c_str())) {
                    AnimationTrack track;
                    track.component = id;
                    track.property = property.id;
                    if(property.kind == PropertyKind::Bool || property.kind == PropertyKind::Int) {
                        track.interpolation = AnimationInterpolation::Step;
                    }
                    track.keys.push_back({0, numbers, {}, {}});
                    clip.tracks.push_back(std::move(track));
                    document_.selected = static_cast<int>(clip.tracks.size()) - 1;
                    changed = true;
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("イベント追加")) {
        clip.events.push_back({(std::min)(document_.time, clip.duration), "Event", ""});
        changed = true;
    }
    DrawKeys(clip, changed);
    if(!clip.tracks.empty()) {
        document_.selected = std::clamp(document_.selected, 0, static_cast<int>(clip.tracks.size())-1);
        auto& track = clip.tracks[document_.selected];
        ImGui::SeparatorText("Track / Key");
        if(track.component == "$node") {
            ImGui::TextWrapped("ボーン: %s", TrackLabel(track).c_str());
        } else {
            changed |= TextField("対象（空=自身、子は名前/子の名前）", track.target);
            ImGui::Text("%s.%s", track.component.c_str(), track.property.c_str());
        }
        const char* modes[] = {"Step", "Linear", "CubicSpline"};
        int mode = static_cast<int>(track.interpolation);
        if(ImGui::Combo("補間", &mode, modes, 3)) {
            track.interpolation = static_cast<AnimationInterpolation>(mode);
            changed = true;
        }
        if(ImGui::Button("現在時刻へキー追加")) {
            InsertKey(track, std::clamp(document_.time, 0.0f, clip.duration), SampleAnimationTrack(track, document_.time));
            changed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("選択Entityの現在値を記録")) {
            const auto* property = FindProperty(context.types, track);
            auto entity = context.session.GetSelectedEntity();
            if(entity.IsAlive() && !track.target.empty()) {
                entity = context.session.GetLevel()->Animations().Target(entity, track.target);
            }
            if(property && entity.IsAlive()) {
                auto current = property->get(entity);
                if(current) {
                    InsertKey(track, std::clamp(document_.time, 0.0f, clip.duration), PropertyNumbers(*current));
                    changed = true;
                }
            }
        }
        if(!track.keys.empty()) {
            document_.key = std::clamp(document_.key, 0, static_cast<int>(track.keys.size())-1);
            auto& key = track.keys[document_.key];
            ImGui::Text("Key %d / %zu", document_.key + 1, track.keys.size());
            const float minimum = document_.key == 0 ? 0 : track.keys[document_.key-1].time + .0001f;
            const float maximum = document_.key+1 == static_cast<int>(track.keys.size()) ? clip.duration : track.keys[document_.key+1].time - .0001f;
            changed |= ImGui::DragFloat("キー時刻", &key.time, .01f, minimum, maximum, "%.4f", ImGuiSliderFlags_AlwaysClamp);
            size_t channelBegin = 0, channelEnd = key.value.size();
            if(track.component == "$node" && track.property == "weights") {
                ImGui::InputInt("先頭Morph channel", &morphChannelStart_, 4, 16);
                morphChannelStart_ = std::clamp(morphChannelStart_, 0, static_cast<int>(key.value.size()) - 1);
                channelBegin = static_cast<size_t>(morphChannelStart_);
                channelEnd = (std::min)(key.value.size(), channelBegin + 4);
            }
            for(size_t dimension = channelBegin; dimension < channelEnd; ++dimension) {
                ImGui::PushID(static_cast<int>(dimension));
                const char* names[] = {"X / R", "Y / G", "Z / B", "W / A"};
                const auto label = track.property == "weights" ? "Morph " + std::to_string(dimension) : std::string(names[dimension % 4]);
                changed |= ImGui::DragFloat(label.c_str(), &key.value[dimension], .01f);
                if(track.interpolation == AnimationInterpolation::CubicSpline) {
                    key.inTangent.resize(key.value.size());
                    key.outTangent.resize(key.value.size());
                    ImGui::SameLine();
                    changed |= ImGui::DragFloat("In", &key.inTangent[dimension], .01f);
                    ImGui::SameLine();
                    changed |= ImGui::DragFloat("Out", &key.outTangent[dimension], .01f);
                }
                ImGui::PopID();
            }
            if(track.keys.size() > 1 && ImGui::Button("キー削除")) {
                track.keys.erase(track.keys.begin() + document_.key);
                changed = true;
            }
        }
        DrawCurve(track, clip.duration);
        if(ImGui::Button("Track削除")) {
            clip.tracks.erase(clip.tracks.begin() + document_.selected);
            changed = true;
        }
    }
    for(size_t index = 0; index < clip.events.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& event = clip.events[index];
        changed |= ImGui::DragFloat("Event time", &event.time, .01f, 0, clip.duration, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        changed |= TextField("イベント名", event.name);
        changed |= TextField("Payload", event.payload);
        if(ImGui::SmallButton("イベント削除")) {
            clip.events.erase(clip.events.begin() + index);
            changed = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
}
void AnimationStudioPanel::DrawKeys(AnimationClipDocument& clip, bool& changed) {
    struct Row {
        int track = -1;
        std::string label, group;
    };
    std::map<std::string, std::vector<size_t>> groups;
    for(size_t index = 0; index < clip.tracks.size(); ++index) {
        const auto& track = clip.tracks[index];
        groups[(track.target.empty() ? "自身" : track.target) + " / " + track.component].push_back(index);
    }
    std::vector<Row> rows;
    for(const auto& [name, indices] : groups) {
        rows.push_back({-1, name, name});
        if(!collapsedTracks_.contains(name)) {
            for(size_t index : indices) {
                rows.push_back({static_cast<int>(index), "    " + clip.tracks[index].property, name});
            }
        }
    }
    const float labelWidth = 230, row = 29;
    const float height = std::clamp(row * (static_cast<float>(rows.size()) + 2), 150.0f, 380.0f);
    ImGui::BeginChild("KeyTimeline", {0, height}, ImGuiChildFlags_Borders);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = (std::max)(100.0f, ImGui::GetContentRegionAvail().x - labelWidth - 12);
    const float duration = (std::max)(clip.duration, .001f);
    auto* draw = ImGui::GetWindowDrawList();
    const auto toTime = [&](float x) {
        return std::clamp((x - origin.x - labelWidth) / width * duration, 0.0f, duration);
    };
    ImGui::TextUnformatted("Component / Property");
    ImGui::SetCursorScreenPos({origin.x + labelWidth, origin.y});
    ImGui::InvisibleButton("ScrubRuler", {width, row});
    if(ImGui::IsItemActive()) {
        document_.time = toTime(ImGui::GetIO().MousePos.x);
        document_.preview = true;
    }
    const float bottom = origin.y + row * (static_cast<float>(rows.size()) + 1);
    for(int tick = 0; tick <= 10; ++tick) {
        const float x = origin.x + labelWidth + width * static_cast<float>(tick) / 10;
        draw->AddLine({x, origin.y}, {x, bottom}, IM_COL32(61, 67, 78, 255));
        char text[32];
        std::snprintf(text, sizeof(text), "%.2f", duration * static_cast<float>(tick) / 10);
        draw->AddText({x + 3, origin.y + 2}, IM_COL32(160, 170, 185, 255), text);
    }
    int deleteTrack = -1, deleteKey = -1;
    for(size_t rowIndex = 0; rowIndex < rows.size(); ++rowIndex) {
        const auto& item = rows[rowIndex];
        const float y = origin.y + row * (static_cast<float>(rowIndex) + 1);
        ImGui::PushID(static_cast<int>(rowIndex));
        ImGui::SetCursorScreenPos({origin.x, y});
        if(item.track < 0) {
            const auto label = std::string(collapsedTracks_.contains(item.group) ? "> " : "v ") + item.label;
            draw->AddRectFilled({origin.x, y}, {origin.x + labelWidth + width, y + row}, IM_COL32(38, 43, 52, 255));
            if(ImGui::Selectable(label.c_str(), false, 0, {labelWidth - 6, row})) {
                if(collapsedTracks_.contains(item.group)) {
                    collapsedTracks_.erase(item.group);
                } else {
                    collapsedTracks_.insert(item.group);
                }
            }
            ImGui::PopID();
            continue;
        }
        auto& track = clip.tracks[static_cast<size_t>(item.track)];
        if(ImGui::Selectable(item.label.c_str(), document_.selected == item.track, 0, {labelWidth - 6, row})) {
            document_.selected = item.track;
        }
        bool overKey = false;
        for(size_t keyIndex = 0; keyIndex < track.keys.size(); ++keyIndex) {
            auto& key = track.keys[keyIndex];
            const float x = origin.x + labelWidth + key.time / duration * width;
            const float cy = y + row / 2;
            const bool selected = document_.selected == item.track && document_.key == static_cast<int>(keyIndex);
            const ImU32 color = selected ? IM_COL32(255, 199, 80, 255) : IM_COL32(120, 190, 240, 255);
            draw->AddQuadFilled({x, cy - 6}, {x + 6, cy}, {x, cy + 6}, {x - 6, cy}, color);
            ImGui::SetCursorScreenPos({x - 7, y + 2});
            ImGui::PushID(static_cast<int>(keyIndex));
            ImGui::InvisibleButton("Key", {14, row - 4});
            overKey |= ImGui::IsItemHovered();
            if(ImGui::IsItemActivated() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                document_.selected = item.track;
                document_.key = static_cast<int>(keyIndex);
                document_.time = key.time;
            }
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                const float low = keyIndex == 0 ? 0 : track.keys[keyIndex - 1].time + .0001f;
                const float high = keyIndex + 1 == track.keys.size() ? duration : track.keys[keyIndex + 1].time - .0001f;
                key.time = std::clamp(key.time + ImGui::GetIO().MouseDelta.x / width * duration, low, high);
                document_.time = key.time;
                document_.preview = true;
                changed = true;
            }
            if(ImGui::BeginPopupContextItem("KeyMenu")) {
                if(ImGui::MenuItem("キーを削除")) {
                    deleteTrack = item.track;
                    deleteKey = static_cast<int>(keyIndex);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        const auto mouse = ImGui::GetIO().MousePos;
        if(!overKey && ImGui::IsWindowHovered() && mouse.x >= origin.x + labelWidth &&
            mouse.x <= origin.x + labelWidth + width && mouse.y >= y && mouse.y < y + row &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const float time = toTime(mouse.x);
            InsertKey(track, time, SampleAnimationTrack(track, time));
            document_.selected = item.track;
            document_.time = time;
            changed = true;
        }
        ImGui::PopID();
    }
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Delete) && document_.selected >= 0 && document_.selected < static_cast<int>(clip.tracks.size())) {
        deleteTrack = document_.selected;
        deleteKey = document_.key;
    }
    if(deleteTrack >= 0 && deleteKey >= 0 && deleteKey < static_cast<int>(clip.tracks[deleteTrack].keys.size())) {
        auto& keys = clip.tracks[deleteTrack].keys;
        keys.erase(keys.begin() + deleteKey);
        if(keys.empty()) {
            // 空trackは既存形式の制約に合わないため、最後のkeyと同時にtrackを除去する。
            clip.tracks.erase(clip.tracks.begin() + deleteTrack);
        }
        document_.key = 0;
        changed = true;
    }
    const float cursor = origin.x + labelWidth + std::clamp(document_.time / duration, 0.0f, 1.0f) * width;
    draw->AddLine({cursor, origin.y}, {cursor, bottom}, IM_COL32(255, 110, 80, 255), 2);
    ImGui::SetCursorScreenPos({origin.x, bottom});
    ImGui::Dummy({labelWidth + width, 2});
    ImGui::EndChild();
    ImGui::TextDisabled("上の目盛り: スクラブ / 行をダブルクリック: キー追加 / Delete: キー削除");
}
void AnimationStudioPanel::DrawCurve(const AnimationTrack& track, float duration) {
    if(track.keys.empty()) {
        return;
    }
    const ImVec2 size{(std::max)(100.0f, ImGui::GetContentRegionAvail().x), 150};
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("Curve", size);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, {origin.x+size.x, origin.y+size.y}, IM_COL32(20,24,31,255));
    float low = 0, high = 1;
    for(const auto& key : track.keys) {
        for(float value : key.value) {
            low = (std::min)(low, value);
            high = (std::max)(high, value);
        }
    }
    const ImU32 colors[] = {IM_COL32(245,105,100,255), IM_COL32(100,220,140,255), IM_COL32(110,170,255,255), IM_COL32(220,210,140,255)};
    const size_t dimensions = track.keys.front().value.size();
    const size_t begin = dimensions > 4 ? static_cast<size_t>(std::clamp(morphChannelStart_, 0, static_cast<int>(dimensions) - 1)) : 0;
    for(size_t dimension = begin; dimension < (std::min)(dimensions, begin + 4); ++dimension) {
        ImVec2 previous;
        for(int sample = 0; sample <= 160; ++sample) {
            const float amount = static_cast<float>(sample) / 160;
            const auto value = SampleAnimationTrack(track, amount * duration);
            const ImVec2 point{origin.x + amount * size.x, origin.y + size.y - 8 - (value[dimension]-low)/(high-low)*(size.y-16)};
            if(sample > 0) {
                draw->AddLine(previous, point, colors[dimension % 4], 1.5f);
            }
            previous = point;
        }
    }
}
void AnimationStudioPanel::DrawController(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    const auto available = ImGui::GetContentRegionAvail().x;
    if(available < 640) {
        if(ImGui::Button("Graph")) {
            narrowDetailsActive_ = false;
        }
        ImGui::SameLine();
        if(ImGui::Button("Details")) {
            narrowDetailsActive_ = true;
        }
        if(narrowDetailsActive_) {
            DrawControllerDetails(context, controller, changed);
        } else {
            ImGui::SeparatorText("State Machine");
            DrawControllerGraph(context, controller, changed);
        }
        return;
    }
    if(ImGui::Checkbox("Details", &controllerDetailsOpen_)) {
        parameterDetailsOpen_ = controllerDetailsOpen_;
    }
    const bool sideBySide = controllerDetailsOpen_;
    const float height = (std::max)(1.0f, ImGui::GetContentRegionAvail().y);
    if(sideBySide) {
        if(!ImGui::BeginTable("ControllerLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp)) {
            return;
        }
        ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch, .67f);
        ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, .33f);
        ImGui::TableNextColumn();
    }
    if(!sideBySide || ImGui::BeginChild("ControllerGraph", {0, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::SeparatorText("State Machine");
        DrawControllerGraph(context, controller, changed);
    }
    if(sideBySide) {
        ImGui::EndChild();
    }
    if(controllerDetailsOpen_) {
        ImGui::TableNextColumn();
        if(ImGui::BeginChild("ControllerDetails", {0, height}, ImGuiChildFlags_Borders)) {
            DrawControllerDetails(context, controller, changed);
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
}
void AnimationStudioPanel::DrawControllerDetails(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    ImGui::SeparatorText("Details");
    if(parameterDetailsOpen_) {
        parametersTab_ = true;
        parameterDetailsOpen_ = false;
    }
    if(ImGui::Selectable("Selection", !parametersTab_, 0, {ImGui::CalcTextSize("Selection").x + 12, 0})) {
        parametersTab_ = false;
    }
    ImGui::SameLine();
    if(ImGui::Selectable("Parameters", parametersTab_)) {
        parametersTab_ = true;
    }
    ImGui::Separator();
    if(parametersTab_) {
        if(ImGui::Button("+ Parameter")) {
            std::string name;
            size_t number = 1;
            do {
                name = "Parameter" + std::to_string(number++);
            } while(std::ranges::any_of(controller.parameters, [&](const auto& parameter) { return parameter.name == name; }));
            controller.parameters.push_back({std::move(name), "Float", 0});
            changed = true;
        }
        for(size_t index = 0; index < controller.parameters.size(); ++index) {
            auto& parameter = controller.parameters[index];
            ImGui::PushID(static_cast<int>(index));
            const bool expanded = ImGui::TreeNodeEx("Parameter", ImGuiTreeNodeFlags_DefaultOpen, "%s (%s)",
                parameter.name.c_str(), parameter.type.c_str());
            bool remove = false;
            if(expanded) {
                remove = DrawParameterDetails(context, controller, parameter, changed);
                ImGui::TreePop();
            }
            ImGui::PopID();
            if(remove) {
                previewInputs_.erase(parameter.name);
                document_.previewParameterChanges.erase(parameter.name);
                controller.parameters.erase(controller.parameters.begin() + index);
                changed = true;
                break;
            }
        }
        return;
    }
    const int edgeIndex = document_.selectedTransition;
    if(edgeIndex >= 0 && edgeIndex < static_cast<int>(controller.transitions.size())) {
        auto& edge = controller.transitions[edgeIndex];
        ImGui::PushID(edgeIndex);
        ImGui::TextDisabled("Transition");
        ImGui::TextWrapped("%s → %s", edge.from.c_str(), edge.to.c_str());
        {
            UI::PropertyTable table("Endpoints");
            if(table.Row("From", "Any State または遷移元の名前")) {
                changed |= TextField("##From", edge.from);
            }
            if(table.Row("To")) {
                changed |= TextField("##To", edge.to);
            }
        }
        DrawTransitionSettings(edge, changed);
        ImGui::Text("Priority %d / %zu", edgeIndex + 1, controller.transitions.size());
        ImGui::BeginDisabled(edgeIndex == 0);
        if(ImGui::SmallButton("↑##Priority")) {
            std::swap(controller.transitions[edgeIndex], controller.transitions[edgeIndex - 1]);
            --document_.selectedTransition;
            clearGraphSelection_ = true;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(edgeIndex + 1 == static_cast<int>(controller.transitions.size()));
        if(ImGui::SmallButton("↓##Priority")) {
            std::swap(controller.transitions[edgeIndex], controller.transitions[edgeIndex + 1]);
            ++document_.selectedTransition;
            clearGraphSelection_ = true;
            changed = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if(UI::IconButton("edit.delete", "Delete transition")) {
            controller.transitions.erase(controller.transitions.begin() + edgeIndex);
            clearGraphSelection_ = true;
            document_.selectedTransition = -1;
            controllerSelection_ = false;
            changed = true;
        }
        ImGui::PopID();
        return;
    }
    if(!controllerSelection_ || document_.selected < 0 || document_.selected >= static_cast<int>(controller.states.size())) {
        ImGui::TextDisabled("Controller");
        ImGui::TextWrapped("Entry: %s", controller.entry.c_str());
        ImGui::Text("%zu states  /  %zu transitions", controller.states.size(), controller.transitions.size());
        ImGui::TextWrapped("Select a state or transition in the graph.");
        return;
    }
    auto& state = controller.states[document_.selected];
    ImGui::PushID(document_.selected);
    ImGui::TextDisabled("State · %s", state.blend.c_str());
    ImGui::TextWrapped("%s", state.name.c_str());
    if(ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen)) {
        UI::PropertyTable table("GeneralRows");
        if(table.Row("Entry State")) {
            if(state.name == controller.entry) {
                ImGui::TextDisabled("Entry");
            } else if(ImGui::Button("Set as Entry")) {
                controller.entry = state.name;
                changed = true;
            }
        }
    }
    if(ImGui::CollapsingHeader("Playback", ImGuiTreeNodeFlags_DefaultOpen)) {
        UI::PropertyTable table("PlaybackRows");
        if(table.Row("Speed")) {
            changed |= ImGui::DragFloat("##Speed", &state.speed, .01f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Loop")) {
            changed |= ImGui::Checkbox("##Loop", &state.loop);
        }
    }
    if(ImGui::CollapsingHeader("Motion / Blend", ImGuiTreeNodeFlags_DefaultOpen)) {
        {
            UI::PropertyTable table("MotionRows");
            if(table.Row("Motion Type")) {
                changed |= Choice("##MotionType", state.blend, {"Clip", "1D", "2D"});
            }
            if(state.blend == "Clip" && table.Row("Clip")) {
                changed |= AssetField(context, "Clip", state.asset, ".nxanim");
            }
            if(state.blend != "Clip" && table.Row("Parameter X")) {
                changed |= TextField("##ParameterX", state.parameterX);
            }
            if(state.blend == "2D" && table.Row("Parameter Y")) {
                changed |= TextField("##ParameterY", state.parameterY);
            }
        }
        if(state.blend != "Clip") {
            DrawBlendEditor(context, controller, state, changed);
        }
    }
    ImGui::PopID();
}
void AnimationStudioPanel::DrawTransitionSettings(AnimatorTransition& transition, bool& changed) {
    {
        UI::PropertyTable table("TransitionRows");
        if(table.Row("Blend Duration", "遷移にかかる時間（秒）")) {
            changed |= ImGui::DragFloat("##Duration", &transition.duration, .01f, 0, 100, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Has Exit Time")) {
            changed |= ImGui::Checkbox("##HasExitTime", &transition.hasExitTime);
        }
        if(transition.hasExitTime && table.Row("Exit Time", "クリップ長に対する割合")) {
            changed |= ImGui::DragFloat("##ExitTime", &transition.exitTime, .01f, 0, 100, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        }
        if(table.Row("Start Offset")) {
            changed |= ImGui::DragFloat("##Offset", &transition.offset, .01f, 0, 100000, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        }
    }
    ImGui::SeparatorText("Conditions");
    if(ImGui::Button("条件追加")) {
        transition.conditions.push_back({});
        changed = true;
    }
    for(size_t conditionIndex = 0; conditionIndex < transition.conditions.size(); ++conditionIndex) {
        ImGui::PushID(static_cast<int>(conditionIndex));
        auto& condition = transition.conditions[conditionIndex];
        {
            UI::PropertyTable table("ConditionRows");
            if(table.Row("Parameter")) {
                changed |= TextField("##Parameter", condition.parameter);
            }
            if(table.Row("Operator")) {
                changed |= Choice("##Operator", condition.operation, {">", "<", "==", "!=", "True", "False"});
            }
            if(table.Row("Value")) {
                changed |= ImGui::DragFloat("##Value", &condition.value, .01f);
            }
        }
        if(UI::IconButton("edit.delete", "Remove condition")) {
            transition.conditions.erase(transition.conditions.begin()+conditionIndex);
            changed = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
}
void AnimationStudioPanel::DrawBlendEditor(const EditorContext& context, const AnimatorDocument& controller,
    AnimatorState& state, bool& changed) {
    const bool twoAxes = state.blend == "2D";
    AnimationControllerPlayer inputs;
    const auto* live = ControllerInputs(context, document_);
    const auto parameterValue = [&](const std::string& name) {
        const auto definition = std::ranges::find(controller.parameters, name, &AnimatorParameter::name);
        if(definition == controller.parameters.end()) {
            return 0.0f;
        }
        return live ? live->GetParameter(controller, name, definition->type).value_or(definition->value) : definition->value;
    };
    const float x = parameterValue(state.parameterX);
    const float y = twoAxes ? parameterValue(state.parameterY) : 0;
    inputs.SetFloat(state.parameterX, x);
    if(twoAxes) {
        inputs.SetFloat(state.parameterY, y);
    }
    auto weights = inputs.Weights(state);
    ImGui::Text("%s: %.3g", live ? "Live X" : "Default X", x);
    if(twoAxes) {
        ImGui::Text("Y: %.3g", y);
    }
    if(!state.motions.empty()) {
        const ImVec2 size{(std::max)(1.0f, ImGui::GetContentRegionAvail().x), ImGui::GetFrameHeight() * (twoAxes ? 7 : 3)};
        ImGui::InvisibleButton("BlendCanvas", size);
        const auto start = ImGui::GetItemRectMin();
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(start, {start.x + size.x, start.y + size.y}, ImGui::GetColorU32(ImGuiCol_FrameBg));
        float lowX = (std::min)(0.0f, x), highX = (std::max)(1.0f, x);
        float lowY = (std::min)(0.0f, y), highY = (std::max)(1.0f, y);
        for(const auto& motion : state.motions) {
            lowX = (std::min)(lowX, motion.x);
            highX = (std::max)(highX, motion.x);
            lowY = (std::min)(lowY, motion.y);
            highY = (std::max)(highY, motion.y);
        }
        const float margin = (std::min)(12.0f, size.x * .20f);
        const float width = (std::max)(1.0f, size.x - 2 * margin), height = size.y - 2 * margin;
        const auto point = [&](float px, float py) {
            return ImVec2{start.x + margin + (px - lowX) * width / (highX - lowX),
                twoAxes ? start.y + size.y - margin - (py - lowY) * height / (highY - lowY) : start.y + size.y * .5f};
        };
        const auto axis = point(lowX, lowY);
        draw->AddLine(axis, point(highX, lowY), ImGui::GetColorU32(ImGuiCol_Border));
        if(twoAxes) {
            draw->AddLine(axis, point(lowX, highY), ImGui::GetColorU32(ImGuiCol_Border));
        }
        const auto mouse = ImGui::GetMousePos();
        if(ImGui::IsItemActivated()) {
            draggedMotion_ = -1;
            float closest = 144;
            for(size_t index = 0; index < state.motions.size(); ++index) {
                const auto& motion = state.motions[index];
                const auto marker = point(motion.x, motion.y);
                const float dx = mouse.x - marker.x, dy = mouse.y - marker.y;
                const float distance = dx * dx + dy * dy;
                if(distance < closest) {
                    draggedMotion_ = static_cast<int>(index);
                    closest = distance;
                }
            }
        }
        if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) &&
            draggedMotion_ >= 0 && draggedMotion_ < static_cast<int>(state.motions.size())) {
            auto& motion = state.motions[draggedMotion_];
            const float tx = std::clamp((mouse.x - start.x - margin) / width, 0.0f, 1.0f);
            const float ty = std::clamp((start.y + size.y - margin - mouse.y) / height, 0.0f, 1.0f);
            const float nextX = std::lerp(lowX, highX, tx), nextY = twoAxes ? std::lerp(lowY, highY, ty) : motion.y;
            if(std::ranges::none_of(state.motions, [&](const auto& other) {
                return &other != &motion && other.x == nextX && (!twoAxes || other.y == nextY);
            })) {
                changed |= motion.x != nextX || motion.y != nextY;
                motion.x = nextX;
                motion.y = nextY;
                weights = inputs.Weights(state);
            }
        }
        if(ImGui::IsItemDeactivated()) {
            draggedMotion_ = -1;
        }
        draw->AddCircle(point(x, y), 8, ImGui::GetColorU32(ImGuiCol_Text), 0, 2);
        for(size_t index = 0; index < state.motions.size(); ++index) {
            const auto& motion = state.motions[index];
            const auto marker = point(motion.x, motion.y);
            draw->AddCircleFilled(marker, 4 + weights[index] * 4, ImGui::GetColorU32(ImGuiCol_SliderGrabActive));
            const auto label = std::to_string(index + 1);
            draw->AddText({marker.x + 5, marker.y - ImGui::GetFontSize()}, ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        }
        ImGui::SetItemTooltip("マーカーをドラッグして Threshold を変更。白い輪は Parameter 値。");
    }
    const int columns = twoAxes ? 6 : 5;
    if(ImGui::BeginTable("MotionTable", columns, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInner)) {
        ImGui::TableSetupColumn("Motion Clip", ImGuiTableColumnFlags_WidthStretch, 2);
        ImGui::TableSetupColumn(twoAxes ? "X" : "Threshold");
        if(twoAxes) {
            ImGui::TableSetupColumn("Y");
        }
        ImGui::TableSetupColumn("Speed");
        ImGui::TableSetupColumn("Weight");
        ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        for(size_t index = 0; index < state.motions.size(); ++index) {
            auto& motion = state.motions[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= AssetField(context, "Motion Clip", motion.asset, ".nxanim");
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::DragFloat("##X", &motion.x, .01f);
            if(twoAxes) {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                changed |= ImGui::DragFloat("##Y", &motion.y, .01f);
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            changed |= ImGui::DragFloat("##Speed", &motion.speed, .01f, .001f, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TableNextColumn();
            ImGui::Text("%.0f%%", weights[index] * 100);
            ImGui::TableNextColumn();
            const bool remove = UI::IconButton("edit.delete", "Remove motion");
            ImGui::PopID();
            if(remove) {
                state.motions.erase(state.motions.begin() + index);
                changed = true;
                break;
            }
        }
        ImGui::EndTable();
    }
    if(ImGui::Button("+ Motion")) {
        AnimatorMotion motion;
        motion.asset = state.asset;
        if(!state.motions.empty()) {
            const auto highest = std::ranges::max_element(state.motions, {}, &AnimatorMotion::x);
            motion.x = highest->x + 1;
        }
        state.motions.push_back(std::move(motion));
        changed = true;
    }
}
bool AnimationStudioPanel::DrawParameterDetails(const EditorContext& context, AnimatorDocument& controller, AnimatorParameter& parameter, bool& changed) {
    {
    UI::PropertyTable table("ParameterRows");
    auto name = parameter.name;
    if(table.Row("Name", "名前を入力して Enter で確定") &&
        TextField("##Name", name, ImGuiInputTextFlags_EnterReturnsTrue) && name != parameter.name && !name.empty() &&
        std::ranges::none_of(controller.parameters, [&](const auto& other) { return other.name == name; })) {
        // 名前を確定した時点で参照元も同じUndo操作で更新する。
        for(auto& state : controller.states) {
            if(state.parameterX == parameter.name) {
                state.parameterX = name;
            }
            if(state.parameterY == parameter.name) {
                state.parameterY = name;
            }
        }
        for(auto& transition : controller.transitions) {
            for(auto& condition : transition.conditions) {
                if(condition.parameter == parameter.name) {
                    condition.parameter = name;
                }
            }
        }
        previewInputs_.erase(parameter.name);
        document_.previewParameterChanges.erase(parameter.name);
        parameter.name = std::move(name);
        changed = true;
    }
    if(table.Row("Type") && Choice("##Type", parameter.type, {"Float", "Int", "Bool", "Trigger"})) {
        if(parameter.type == "Bool") {
            parameter.value = parameter.value != 0 ? 1.0f : 0.0f;
        } else if(parameter.type == "Int") {
            parameter.value = std::trunc(parameter.value);
        } else if(parameter.type == "Trigger") {
            parameter.value = 0;
        }
        previewInputs_.erase(parameter.name);
        document_.previewParameterChanges.erase(parameter.name);
        changed = true;
    }
    if(table.Row("Default", "コントローラーに保存する既定値")) {
    if(parameter.type == "Bool") {
        bool enabled = parameter.value != 0;
        if(ImGui::Checkbox("##Default", &enabled)) {
            parameter.value = enabled ? 1.0f : 0.0f;
            changed = true;
        }
    } else if(parameter.type == "Int") {
        int value = static_cast<int>(std::clamp(parameter.value, -2147483648.0f, 2147483520.0f));
        if(ImGui::DragInt("##Default", &value, 1.0f, INT32_MIN, 2147483520)) {
            parameter.value = static_cast<float>(value);
            changed = true;
        }
    } else if(parameter.type == "Float") {
        changed |= ImGui::DragFloat("##Default", &parameter.value, .01f);
    } else {
        ImGui::TextDisabled("—");
    }
    }
    }
    if(const auto* live = ControllerInputs(context, document_)) {
        if(const auto value = live->GetParameter(controller, parameter.name, parameter.type)) {
            ImGui::TextDisabled("%s: %.3g", document_.PreviewLevel() ? "Preview" : "Runtime", *value);
        }
    }
    if(UI::IconButton("edit.copy", "Copy parameter name")) {
        ImGui::SetClipboardText(parameter.name.c_str());
    }
    ImGui::SameLine();
    const bool inUse = std::ranges::any_of(controller.states, [&](const auto& state) {
        return (state.blend != "Clip" && state.parameterX == parameter.name) ||
            (state.blend == "2D" && state.parameterY == parameter.name);
    }) || std::ranges::any_of(controller.transitions, [&](const auto& transition) {
        return std::ranges::any_of(transition.conditions, [&](const auto& condition) { return condition.parameter == parameter.name; });
    });
    ImGui::BeginDisabled(inUse);
    const bool remove = UI::IconButton("edit.delete", "Remove parameter");
    ImGui::EndDisabled();
    if(inUse && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("遷移条件またはブレンドで使用中");
    }
    return remove;
}
void AnimationStudioPanel::DrawControllerGraph(const EditorContext& context, AnimatorDocument& controller, bool& changed) {
    // ID空間はCanvasごとに独立する。1/2はEntry/Any State、10以降は実StateとTransition。
    // 保存対象はDocumentの論理座標だけで、倍率とpanは表示状態として分離する。
    UI::NodeEditorSession session(nodeEditor_);
    if(clearGraphSelection_) {
        nodeEditor_.ClearSelection();
        clearGraphSelection_ = false;
    }
    if(graphReference_ != document_.reference) {
        graphReference_ = document_.reference;
        nodeEditor_.ClearSelection();
        nodeEditor_.SetPanning({180,0});
        nodeZoom_ = 1;
        controllerSelection_ = false;
        contextState_ = contextTransition_ = -1;
    }
    std::vector<std::string> names;
    for(const auto& state : controller.states) {
        names.push_back(state.name);
    }
    if(names != graphStateNames_) {
        nodeEditor_.ClearSelection();
        graphStateNames_ = std::move(names);
    }
    bool frameAll = ImGui::Button("全ノードを表示");
    ImGui::SameLine();
    const bool resetZoom = ImGui::Button("100%");
    ImGui::SameLine();
    const bool zoomOut = ImGui::Button("-##GraphZoom");
    ImGui::SameLine();
    const bool zoomIn = ImGui::Button("+##GraphZoom");
    ImGui::SameLine();
    ImGui::Text("%.0f%%", nodeZoom_*100);
    ImGui::SameLine();
    if(ImGui::Button("Parameters")) {
        controllerDetailsOpen_ = parameterDetailsOpen_ = true;
        narrowDetailsActive_ = true;
    }
    ImGui::TextUnformatted("ピンで接続、中ドラッグで移動、ホイールでズーム。");
    std::string currentState;
    std::string nextState;
    float blend = 0;
    float progress = -1;
    auto* level = document_.PreviewLevel() ? document_.PreviewLevel() : context.session.GetPlayLevel();
    if(level) {
        auto actor = level->FindEntity(document_.PreviewLevel() ? document_.PreviewTarget() : context.session.GetSelection());
        const auto matchesAsset = [&](const std::string& reference) {
            const auto assigned = ResolveAnimationPath(document_.root, reference);
            const auto editing = ResolveAnimationPath(document_.root, document_.reference);
            return assigned && editing && *assigned == *editing;
        };
        if(const auto* skeletal = actor.GetComponent<SkeletalAnimationComponent>()) {
            if(!skeletal->directPlayback && matchesAsset(skeletal->controllerAsset)) {
                currentState = skeletal->controller.State();
                nextState = skeletal->controller.NextState();
                blend = skeletal->controller.BlendWeight();
            }
        } else if(const auto* keyframe = actor.GetComponent<KeyframeAnimationComponent>()) {
            if(!keyframe->directPlayback && matchesAsset(keyframe->controllerAsset)) {
                currentState = keyframe->controller.State();
                nextState = keyframe->controller.NextState();
                blend = keyframe->controller.BlendWeight();
            }
        } else if(const auto* animator = actor.GetComponent<AnimatorComponent>()) {
            if(matchesAsset(animator->controllerAsset)) {
                currentState = animator->state;
                nextState = animator->nextState;
            }
        }
        if(const auto* player = ControllerInputs(context, document_); player && !player->Samples().empty()) {
            const auto& sample = player->Samples().front();
            const auto clip = level->Animations().PlaybackClip(sample.asset);
            if(clip && (*clip)->duration > 0) {
                progress = std::clamp(sample.time / (*clip)->duration, 0.0f, 1.0f);
            }
        }
    }
    const auto region = ImGui::GetContentRegionAvail();
    const auto canvasHeight = (std::max)(230.0f, region.y - 8.0f);
    // ImNodesの子から来るホイールをこのWindowで受け止め、親の設定欄へ渡さない。
    // ImGuiのスクロール位置は毎フレーム原点へ戻し、倍率とpanはNodeEditorだけで管理する。
    ImGui::SetNextWindowContentSize({(std::max)(1.0f, region.x) + 2.0f, canvasHeight + 2.0f});
    ImGui::SetNextWindowScroll({0, 0});
    // 折りたたみや狭いドックで描画領域がクリップされている間はImNodesを更新しない。
    if(!ImGui::BeginChild("AnimatorCanvas", {0, canvasHeight}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::EndChild();
        return;
    }
    const float drawZoom = nodeZoom_;
    const auto origin = ImGui::GetCursorScreenPos();
    std::array<float,2> size{};
    bool hovered = false;
    std::vector<UI::NodeEditor::Layout> layouts{{1,{-160,20}},{2,{-160,140}}};
    {
        // 接続済みの出力ピンからも、新しい遷移のドラッグを開始できるようにする。
        UI::NodeEditorCanvas canvas(nodeEditor_, drawZoom, false);
        const auto available = ImGui::GetWindowSize();
        size = {available.x,available.y};
        for(int special : {1,2}) {
            const auto position = special == 1 ? std::array<float,2>{-160,20} : std::array<float,2>{-160,140};
            nodeEditor_.SetNodePosition(special,{position[0]*drawZoom,position[1]*drawZoom});
            nodeEditor_.PushTitleColor(special == 1 ? IM_COL32(48,105,65,255) : IM_COL32(37,99,110,255));
            nodeEditor_.BeginNode(special);
            nodeEditor_.SetDraggable(special,false);
            nodeEditor_.BeginTitle();
            ImGui::TextUnformatted(special == 1 ? "Entry" : "Any State");
            nodeEditor_.EndTitle();
            nodeEditor_.BeginOutput(special*3+1);
            ImGui::TextUnformatted(special == 1 ? "Start" : "Transition");
            nodeEditor_.EndOutput();
            nodeEditor_.EndNode();
            nodeEditor_.PopTitleColor();
        }
        for(size_t index = 0; index < controller.states.size(); ++index) {
            auto& state = controller.states[index];
            const int id = static_cast<int>(index)+10;
            layouts.push_back({id,state.position});
            nodeEditor_.SetNodePosition(id,{state.position[0]*drawZoom,state.position[1]*drawZoom});
            const uint32_t color = state.name == currentState ? IM_COL32(40,115,70,255) :
                state.name == nextState ? IM_COL32(130,83,35,255) :
                state.name == controller.entry ? IM_COL32(105,70,35,255) : IM_COL32(35,72,100,255);
            nodeEditor_.PushTitleColor(color);
            nodeEditor_.BeginNode(id);
            ImGui::PushID(id);
            nodeEditor_.BeginTitle();
            ImGui::TextUnformatted(state.name.c_str());
            nodeEditor_.EndTitle();
            nodeEditor_.BeginInput(id*3);
            ImGui::TextUnformatted("State");
            nodeEditor_.EndInput();
            nodeEditor_.BeginStatic(id*3+2);
            if(state.name == currentState) {
                ImGui::TextUnformatted("Active");
                if(progress >= 0) {
                    ImGui::ProgressBar(progress, {110 * drawZoom, 0});
                }
            }
            if(state.name == nextState) {
                ImGui::ProgressBar(blend, {120 * drawZoom, 0});
            }
            if(drawZoom >= .65f) {
                const auto oldName = state.name;
                ImGui::SetNextItemWidth(160 * drawZoom);
                if(TextField("##StateName", state.name)) {
                    if(controller.entry == oldName) {
                        controller.entry = state.name;
                    }
                    for(auto& transition : controller.transitions) {
                        if(transition.from == oldName) {
                            transition.from = state.name;
                        }
                        if(transition.to == oldName) {
                            transition.to = state.name;
                        }
                    }
                    changed = true;
                }
                ImGui::SetItemTooltip("State name");
                if(state.blend == "Clip") {
                    ImGui::SetNextItemWidth(160 * drawZoom);
                    changed |= AssetField(context, "Clip", state.asset, ".nxanim");
                } else {
                    ImGui::TextUnformatted(state.blend.c_str());
                }
                ImGui::SetNextItemWidth(96 * drawZoom);
                changed |= ImGui::DragFloat("Speed", &state.speed, .01f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                changed |= ImGui::Checkbox("Loop", &state.loop);
            }
            nodeEditor_.EndStatic();
            nodeEditor_.BeginOutput(id*3+1);
            ImGui::TextUnformatted("Transition");
            nodeEditor_.EndOutput();
            ImGui::PopID();
            nodeEditor_.EndNode();
            nodeEditor_.PopTitleColor();
        }
        const auto stateId = [&](const std::string& name) {
            const auto found = std::ranges::find(controller.states,name,&AnimatorState::name);
            return found == controller.states.end() ? -1 : static_cast<int>(found-controller.states.begin())+10;
        };
        const int entry = stateId(controller.entry);
        if(entry >= 10) {
            nodeEditor_.Link(1,4,entry*3);
        }
        for(size_t index = 0; index < controller.transitions.size(); ++index) {
            const auto& transition = controller.transitions[index];
            const int from = transition.from == "Any State" ? 2 : stateId(transition.from);
            const int to = stateId(transition.to);
            if(from >= 0 && to >= 10) {
                const bool active = transition.from == currentState && transition.to == nextState;
                nodeEditor_.Link(static_cast<int>(index)+10,from*3+1,to*3,active ? IM_COL32(250,180,63,255) : 0, true);
            }
        }
        nodeEditor_.MiniMap();
        hovered = ImGui::IsWindowHovered() && !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId);
        canvas.Close();
    }
    int start = 0, end = 0, destroyed = 0;
    if(nodeEditor_.LinkCreated(start,end)) {
        if(start%3 == 0) {
            std::swap(start,end);
        }
        const int from = start/3, to = end/3;
        if(start%3 == 1 && end%3 == 0 && to >= 10 && to-10 < static_cast<int>(controller.states.size()) && from != to) {
            if(from == 1) {
                controller.entry = controller.states[to-10].name;
                changed = true;
            } else if(from == 2 || (from >= 10 && from-10 < static_cast<int>(controller.states.size()))) {
                AnimatorTransition transition;
                transition.from = from == 2 ? "Any State" : controller.states[from-10].name;
                transition.to = controller.states[to-10].name;
                controller.transitions.push_back(std::move(transition));
                document_.selectedTransition = static_cast<int>(controller.transitions.size())-1;
                changed = true;
            }
        }
    }
    if(nodeEditor_.LinkDestroyed(destroyed) && destroyed >= 10 && destroyed-10 < static_cast<int>(controller.transitions.size())) {
        controller.transitions.erase(controller.transitions.begin()+destroyed-10);
        nodeEditor_.ClearSelection();
        changed = true;
    }
    const auto nodes = nodeEditor_.SelectedNodes(), links = nodeEditor_.SelectedLinks();
    if(hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && nodes.empty() && links.empty() && !ImGui::IsAnyItemActive()) {
        controllerSelection_ = false;
        document_.selectedTransition = -1;
    }
    if(nodes.size() == 1 && nodes[0] >= 10 && nodes[0]-10 < static_cast<int>(controller.states.size())) {
        if(!controllerSelection_ || document_.selected != nodes[0]-10) {
            parametersTab_ = false;
        }
        controllerSelection_ = true;
        document_.selected = nodes[0]-10;
        document_.selectedTransition = -1;
    }
    if(links.size() == 1 && links[0] >= 10 && links[0]-10 < static_cast<int>(controller.transitions.size())) {
        if(document_.selectedTransition != links[0]-10) {
            parametersTab_ = false;
        }
        document_.selectedTransition = links[0]-10;
    }
    int hoveredLink = 0;
    if(hovered && nodeEditor_.HoveredLink(hoveredLink) && hoveredLink >= 10 &&
        hoveredLink - 10 < static_cast<int>(controller.transitions.size())) {
        const auto& transition = controller.transitions[hoveredLink - 10];
        if(ImGui::BeginTooltip()) {
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            for(const auto& condition : transition.conditions) {
                ImGui::Text("%s %s %.3g", condition.parameter.c_str(), condition.operation.c_str(), condition.value);
            }
            ImGui::EndTooltip();
        }
        if(ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            document_.selectedTransition = hoveredLink - 10;
            ImGui::OpenPopup("Transition Settings");
        }
    }
    if(ImGui::BeginPopup("Transition Settings")) {
        const int index = document_.selectedTransition;
        if(index >= 0 && index < static_cast<int>(controller.transitions.size())) {
            auto& transition = controller.transitions[index];
            ImGui::Text("%s -> %s", transition.from.c_str(), transition.to.c_str());
            DrawTransitionSettings(transition, changed);
            // Runtimeは配列順に評価し、最初に成立した遷移を使う。
            ImGui::Text("Priority: %d", index + 1);
            ImGui::BeginDisabled(index == 0);
            if(ImGui::Button("Raise priority")) {
                std::swap(controller.transitions[index], controller.transitions[index - 1]);
                --document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(index + 1 >= static_cast<int>(controller.transitions.size()));
            if(ImGui::Button("Lower priority")) {
                std::swap(controller.transitions[index], controller.transitions[index + 1]);
                ++document_.selectedTransition;
                nodeEditor_.ClearSelection();
                changed = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndPopup();
    }
    // ドラッグ結果を論理座標へ戻す。pan/zoom操作そのものではアセットをdirtyにしない。
    for(size_t index = 0; index < controller.states.size(); ++index) {
        const auto position = nodeEditor_.NodePosition(static_cast<int>(index)+10);
        const std::array<float,2> logical{position[0]/drawZoom,position[1]/drawZoom};
        auto& state = controller.states[index];
        if(std::abs(logical[0]-state.position[0]) > .01f || std::abs(logical[1]-state.position[1]) > .01f) {
            state.position = logical;
            changed = true;
        }
    }
    if(hovered && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete,false)) {
        std::set<std::string> removed;
        for(int id : nodes) {
            if(id >= 10 && id-10 < static_cast<int>(controller.states.size())) {
                removed.insert(controller.states[id-10].name);
            }
        }
        // 最後のStateは残す。空Controllerは保存時に拒否されるため、編集操作でも壊さない。
        if(removed.size() < controller.states.size()) {
            std::erase_if(controller.states,[&](const auto& state) { return removed.contains(state.name); });
            std::erase_if(controller.transitions,[&](const auto& transition) { return removed.contains(transition.from) || removed.contains(transition.to); });
            if(removed.contains(controller.entry) && !controller.states.empty()) {
                controller.entry = controller.states.front().name;
            }
            changed |= !removed.empty();
        }
        if(removed.empty()) {
            auto ordered = links;
            std::ranges::sort(ordered,std::greater<>());
            for(int id : ordered) {
                if(id >= 10 && id-10 < static_cast<int>(controller.transitions.size())) {
                    controller.transitions.erase(controller.transitions.begin()+id-10);
                    changed = true;
                }
            }
        }
        nodeEditor_.ClearSelection();
    }
    if(hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !ImGui::IsAnyItemActive()) {
        int node = 0, link = 0;
        contextState_ = nodeEditor_.HoveredNode(node) && node >= 10 ? node - 10 : -1;
        contextTransition_ = contextState_ < 0 && nodeEditor_.HoveredLink(link) && link >= 10 ? link - 10 : -1;
        const auto mouse = ImGui::GetMousePos();
        const auto pan = nodeEditor_.Panning();
        contextGraphPosition_ = {(mouse.x - origin.x - pan[0]) / drawZoom, (mouse.y - origin.y - pan[1]) / drawZoom};
        ImGui::OpenPopup("Controller Context");
    }
    bool openTransition = false;
    if(ImGui::BeginPopup("Controller Context")) {
        const auto addState = [&](AnimatorState state, const std::string& prefix) {
            size_t suffix = 1;
            do {
                state.name = prefix + std::to_string(suffix++);
            } while(std::ranges::any_of(controller.states, [&](const auto& candidate) { return candidate.name == state.name; }));
            state.position = contextGraphPosition_;
            controller.states.push_back(std::move(state));
            controllerSelection_ = true;
            parametersTab_ = false;
            document_.selected = static_cast<int>(controller.states.size()) - 1;
            document_.selectedTransition = -1;
            nodeEditor_.ClearSelection();
            changed = true;
        };
        if(contextState_ >= 0 && contextState_ < static_cast<int>(controller.states.size())) {
            const auto state = controller.states[contextState_];
            if(ImGui::MenuItem("State Details")) {
                controllerDetailsOpen_ = true;
                narrowDetailsActive_ = true;
                controllerSelection_ = true;
                parametersTab_ = false;
                document_.selectedTransition = -1;
                document_.selected = contextState_;
                nodeEditor_.ClearSelection();
            }
            if(ImGui::MenuItem("Set as Entry")) {
                controller.entry = state.name;
                changed = true;
            }
            if(ImGui::MenuItem("Duplicate State", nullptr, false, controller.states.size() < 1024)) {
                contextGraphPosition_ = {state.position[0] + 40, state.position[1] + 40};
                addState(state, state.name + "_Copy");
            }
            if(ImGui::MenuItem("Delete State", nullptr, false, controller.states.size() > 1)) {
                controller.states.erase(controller.states.begin() + contextState_);
                std::erase_if(controller.transitions, [&](const auto& edge) { return edge.from == state.name || edge.to == state.name; });
                if(controller.entry == state.name) {
                    controller.entry = controller.states.front().name;
                }
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else if(contextTransition_ >= 0 && contextTransition_ < static_cast<int>(controller.transitions.size())) {
            if(ImGui::MenuItem("Edit Transition")) {
                parametersTab_ = false;
                document_.selectedTransition = contextTransition_;
                nodeEditor_.ClearSelection();
                openTransition = true;
            }
            if(ImGui::MenuItem("Delete Transition")) {
                controller.transitions.erase(controller.transitions.begin() + contextTransition_);
                document_.selectedTransition = -1;
                nodeEditor_.ClearSelection();
                changed = true;
            }
        } else {
            if(ImGui::MenuItem("Add State", nullptr, false, controller.states.size() < 1024)) {
                AnimatorState state;
                if(!controller.states.empty()) {
                    state.asset = controller.states.front().asset;
                }
                addState(std::move(state), "State");
            }
            if(ImGui::MenuItem("Parameters")) {
                controllerDetailsOpen_ = parameterDetailsOpen_ = true;
                narrowDetailsActive_ = true;
            }
            if(ImGui::MenuItem("Frame All")) {
                frameAll = true;
            }
        }
        ImGui::EndPopup();
    }
    if(openTransition) {
        ImGui::OpenPopup("Transition Settings");
    }
    if(frameAll) {
        nodeZoom_ = nodeEditor_.FrameAll(layouts,size,drawZoom);
    } else if(resetZoom) {
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom,1,{size[0]*.5f,size[1]*.5f});
    } else if(zoomIn || zoomOut) {
        const float targetZoom = zoomIn ? drawZoom * 1.15f : drawZoom / 1.15f;
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom, targetZoom, {size[0]*.5f,size[1]*.5f});
    } else if(hovered && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(0) && !ImGui::IsMouseDown(1) &&
        !ImGui::IsMouseDown(2) && ImGui::GetIO().MouseWheel != 0) {
        const auto mouse = ImGui::GetMousePos();
        const auto wheel = std::clamp(ImGui::GetIO().MouseWheel, -20.0f, 20.0f);
        nodeZoom_ = nodeEditor_.ZoomAt(drawZoom, drawZoom * std::pow(1.15f, wheel),
            {mouse.x - origin.x, mouse.y - origin.y});
    }
    ImGui::EndChild();
}
void AnimationStudioPanel::DrawTimeline(const EditorContext& context, TimelineDocument& timeline, bool& changed) {
    ImGui::SeparatorText("Timeline");
    changed |= ImGui::DragFloat("Timeline長さ（秒）", &timeline.duration, .1f, .1f, 100000, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::Checkbox("Timeline loop", &timeline.loop);
    if(ImGui::Button("Animation Track追加")) {
        timeline.tracks.push_back({});
        document_.selected = static_cast<int>(timeline.tracks.size())-1;
        changed = true;
    }
    ImGui::SameLine();
    if(ImGui::Button("Activation Track追加")) {
        TimelineTrack track;
        track.type = "Activation";
        track.name = "Activation";
        timeline.tracks.push_back(track);
        changed = true;
    }
    ImGui::SliderFloat("表示倍率", &zoom_, 1, 5, "%.1f");
    ImGui::TextUnformatted("上の目盛りでスクラブ。区間をドラッグで移動、両端をドラッグで長さを変更。");
    ImGui::BeginChild("TimelineCanvas", {0, 240}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const auto origin = ImGui::GetCursorScreenPos();
    const float labelWidth = 170;
    const float width = (std::max)(200.0f, ImGui::GetContentRegionAvail().x-labelWidth-20) * zoom_;
    const float scale = width / (std::max)(timeline.duration, .1f);
    auto* draw = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos({origin.x+labelWidth, origin.y});
    ImGui::InvisibleButton("TimelineRuler", {width, 28});
    if(ImGui::IsItemActive()) {
        document_.time = std::clamp((ImGui::GetIO().MousePos.x-origin.x-labelWidth)/scale, 0.0f, timeline.duration);
        document_.preview = true;
    }
    for(int tick = 0; tick <= 20; ++tick) {
        const float amount = static_cast<float>(tick)/20;
        const float x = origin.x+labelWidth+amount*width;
        draw->AddLine({x,origin.y}, {x,origin.y+28+static_cast<float>(timeline.tracks.size())*42}, IM_COL32(70,75,85,255));
        char label[32];
        std::snprintf(label,sizeof(label),"%.1f",amount*timeline.duration);
        draw->AddText({x+2,origin.y},IM_COL32(170,180,195,255),label);
    }
    for(size_t index = 0; index < timeline.tracks.size(); ++index) {
        auto& track = timeline.tracks[index];
        const float y = origin.y+28+static_cast<float>(index)*42;
        ImGui::PushID(static_cast<int>(index));
        ImGui::SetCursorScreenPos({origin.x,y});
        if(ImGui::Selectable(track.name.c_str(), document_.selected == static_cast<int>(index), 0, {labelWidth-8,36})) {
            document_.selected = static_cast<int>(index);
        }
        for(size_t clipIndex = 0; clipIndex < track.clips.size(); ++clipIndex) {
            auto& clip = track.clips[clipIndex];
            const ImVec2 start{origin.x+labelWidth+clip.start*scale,y+2};
            const float clipWidth = (std::max)(14.0f,clip.duration*scale);
            draw->AddRectFilled(start, {start.x+clipWidth,y+36}, document_.selected == static_cast<int>(index) && document_.key == static_cast<int>(clipIndex) ? IM_COL32(65,133,175,255) : IM_COL32(50,87,112,255), 4);
            draw->AddText({start.x+6,start.y+6},IM_COL32(235,240,245,255),clip.asset.empty() ? "Active" : clip.asset.c_str());
            ImGui::SetCursorScreenPos(start);
            ImGui::PushID(static_cast<int>(clipIndex));
            ImGui::InvisibleButton("TimelineClip",{clipWidth,34});
            if(ImGui::IsItemActivated()) {
                document_.selected = static_cast<int>(index);
                document_.key = static_cast<int>(clipIndex);
            }
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
                const float delta = ImGui::GetIO().MouseDelta.x/scale;
                const float click = ImGui::GetIO().MouseClickedPos[0].x-start.x;
                if(click < 8) {
                    const float end = clip.start+clip.duration;
                    clip.start = std::clamp(clip.start+delta,0.0f,end-.01f);
                    clip.duration = end-clip.start;
                } else if(click > clipWidth-8) {
                    clip.duration = std::clamp(clip.duration+delta,.01f,(std::max)(.01f,timeline.duration-clip.start));
                } else {
                    clip.start = std::clamp(clip.start+delta,0.0f,(std::max)(0.0f,timeline.duration-clip.duration));
                }
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    const float cursor = origin.x+labelWidth+document_.time*scale;
    draw->AddLine({cursor,origin.y},{cursor,origin.y+28+static_cast<float>(timeline.tracks.size())*42},IM_COL32(255,120,80,255),2);
    ImGui::SetCursorScreenPos({origin.x,origin.y+30+static_cast<float>(timeline.tracks.size())*42});
    ImGui::Dummy({width+labelWidth,1});
    ImGui::EndChild();
    if(timeline.tracks.empty()) {
        return;
    }
    document_.selected = std::clamp(document_.selected,0,static_cast<int>(timeline.tracks.size())-1);
    auto& track = timeline.tracks[document_.selected];
    changed |= TextField("Track名",track.name);
    changed |= TextField("対象（空=自身、子の名前/子の名前）",track.target);
    changed |= ImGui::Checkbox("ミュート",&track.muted);
    if(ImGui::Button("区間追加")) {
        TimelineClip clip;
        clip.start = std::clamp(document_.time,0.0f,(std::max)(0.0f,timeline.duration-1));
        clip.duration = (std::min)(1.0f,timeline.duration);
        track.clips.push_back(clip);
        document_.key = static_cast<int>(track.clips.size())-1;
        changed = true;
    }
    if(!track.clips.empty()) {
        document_.key = std::clamp(document_.key,0,static_cast<int>(track.clips.size())-1);
        auto& clip = track.clips[document_.key];
        if(track.type == "Animation") {
            changed |= AssetField(context, "アニメーション",clip.asset,".nxanim");
        }
        changed |= ImGui::DragFloat("開始（秒）",&clip.start,.01f,0,timeline.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("区間長（秒）",&clip.duration,.01f,.01f,timeline.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Clip In（秒）",&clip.clipIn,.01f,0,100000,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("区間の速度",&clip.speed,.01f,0,100,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Ease In（秒）",&clip.easeIn,.01f,0,clip.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Ease Out（秒）",&clip.easeOut,.01f,0,clip.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::Checkbox("区間内ループ",&clip.loop);
        if(ImGui::Button("区間削除")) {
            track.clips.erase(track.clips.begin()+document_.key);
            changed = true;
        }
    }
    if(ImGui::Button("Trackを削除")) {
        timeline.tracks.erase(timeline.tracks.begin()+document_.selected);
        changed = true;
    }
}
}
