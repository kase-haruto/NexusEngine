#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "AnimationStudioDocument.h"
#include "Editor/Core/EditorSession.h"
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Renderer/RenderScene.h"
#include "Runtime/Scene/Components/AnimationPlayerComponent.h"
#include "Runtime/Scene/Components/AnimatorComponent.h"
#include "Runtime/Scene/Components/TimelinePlayerComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include <algorithm>
#include <cmath>
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
AnimationStudioDocument::AnimationStudioDocument() = default;
AnimationStudioDocument::~AnimationStudioDocument() = default;
Level* AnimationStudioDocument::PreviewLevel() const noexcept {
    return previewLevel_.get();
}
PersistentId AnimationStudioDocument::PreviewTarget() const noexcept {
    return previewTarget_;
}
const std::string& AnimationStudioDocument::PreviewClipReference() {
    static const std::string reference = "__NexusStudioPreview__/Draft.nxanim";
    return reference;
}
void AnimationStudioDocument::Initialize(const std::filesystem::path& assetRoot) {
    root = std::filesystem::weakly_canonical(assetRoot);
}
void AnimationStudioDocument::New(int kind) {
    Activate(AnimationStudioDraft{});
    value = kind == 0 ? Value{AnimationClipDocument{}} : kind == 1 ? Value{AnimatorDocument{}} : Value{TimelineDocument{}};
    if(kind == 0) {
        std::get<AnimationClipDocument>(value).kind = AnimationClipKind::Keyframe;
    }
    if(kind == 1) {
        auto& controller = std::get<AnimatorDocument>(value);
        controller.states.push_back({});
        const auto clips = Assets(".nxanim");
        if(!clips.empty()) {
            controller.states.front().asset = clips.front();
        }
    }
    reference = kind == 0 ? "Animations/NewAnimation.nxanim" : kind == 1 ? "Animations/NewController.nxcontroller" : "Animations/NewTimeline.nxtimeline";
    identity_.clear();
    identityPath_.clear();
    const auto extension = std::filesystem::path(reference).extension().string();
    const auto prefix = reference.substr(0, reference.size() - extension.size());
    const auto inUse = [&] {
        return std::filesystem::exists(root / reference) ||
            std::ranges::any_of(parked_, [&](const auto& draft) { return draft.reference == reference; });
    };
    for(size_t index = 2; inUse(); ++index) {
        reference = prefix + std::to_string(index) + extension;
    }
    dirty = true;
    time = 0;
    selected = key = 0;
    undo_.clear();
    redo_.clear();
    ++revision;
}
Result<void> AnimationStudioDocument::Open(const std::filesystem::path& file) {
    const auto relative = file.lexically_relative(root);
    const auto text = relative.generic_u8string();
    const std::string path(reinterpret_cast<const char*>(text.data()), text.size());
    auto checked = ResolveAnimationPath(root, path);
    if(!checked) {
        return std::unexpected(checked.error());
    }
    Value candidate;
    if(file.extension() == ".nxanim") {
        auto loaded = LoadAnimationClipDocument(*checked);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        candidate = std::move(*loaded);
    } else if(file.extension() == ".nxcontroller") {
        auto loaded = LoadAnimatorDocument(*checked);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        candidate = std::move(*loaded);
    } else if(file.extension() == ".nxtimeline") {
        auto loaded = LoadTimelineDocument(*checked);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        candidate = std::move(*loaded);
    } else {
        return std::unexpected(Error(ErrorCategory::Resource, 393, "Unsupported animation document."));
    }
    value = std::move(candidate);
    reference = path;
    const auto identity = EnsureAssetIdentity(root, *checked);
    identity_ = identity ? *identity : "";
    identityPath_ = reference;
    dirty = false;
    selected = key = 0;
    selectedTransition = -1;
    time = 0;
    undo_.clear();
    redo_.clear();
    ++revision;
    return {};
}
void AnimationStudioDocument::Activate(AnimationStudioDraft draft) {
    auto& current = static_cast<AnimationStudioDraft&>(*this);
    // 初期の空テンプレートにはファイルも編集履歴もない。
    if(dirty || !identity_.empty()) {
        parked_.push_back(std::move(current));
    }
    current = std::move(draft);
    editing_ = false;
    previewLevel_.reset();
    preview = playing = recording = false;
    previewParameterChanges.clear();
    previewTimelineTarget.clear();
    time = 0;
    ++revision;
}
Result<void> AnimationStudioDocument::SwitchTo(const std::filesystem::path& file) {
    if(const auto current = ResolveAnimationPath(root, reference); current && *current == file &&
        (dirty || !identity_.empty())) {
        return {};
    }
    for(auto it = parked_.begin(); it != parked_.end(); ++it) {
        if(const auto parked = ResolveAnimationPath(root, it->reference); parked && *parked == file) {
            auto draft = std::move(*it);
            parked_.erase(it);
            Activate(std::move(draft));
            return {};
        }
    }
    // 読み込みに失敗した場合もアクティブな内容とUndo履歴を保持する。
    AnimationStudioDocument candidate;
    candidate.root = root;
    if(auto loaded = candidate.Open(file); !loaded) {
        return loaded;
    }
    Activate(std::move(static_cast<AnimationStudioDraft&>(candidate)));
    return {};
}
bool AnimationStudioDocument::RestoreMode(size_t kind) {
    for(auto index = parked_.size(); index > 0; --index) {
        auto it = parked_.begin() + (index - 1);
        if(it->value.index() == kind) {
            auto draft = std::move(*it);
            parked_.erase(it);
            Activate(std::move(draft));
            return true;
        }
    }
    return false;
}
bool AnimationStudioDocument::HasUnsaved() const {
    return dirty || std::ranges::any_of(parked_, [](const auto& draft) { return draft.dirty; });
}
Result<void> AnimationStudioDocument::SaveAll() {
    auto& current = static_cast<AnimationStudioDraft&>(*this);
    if(dirty) {
        if(auto saved = Save(); !saved) {
            return saved;
        }
    }
    for(auto& draft : parked_) {
        if(draft.dirty) {
            std::swap(current, draft);
            auto saved = Save();
            std::swap(current, draft);
            if(!saved) {
                return saved;
            }
        }
    }
    return {};
}
// タブを閉じても他のドラフトの履歴は破棄しない。
bool AnimationStudioDocument::DraftDirty(const std::string& path) const {
    if (reference == path) {
        return dirty;
    }
    for (const auto& draft : parked_) {
        if (draft.reference == path) {
            return draft.dirty;
        }
    }
    return false;
}
void AnimationStudioDocument::CloseActive() {
    dirty = false;
    identity_.clear();
    Activate(AnimationStudioDraft{});
}
void AnimationStudioDocument::DiscardOnExit() {
    dirty = false;
    parked_.clear();
}
std::vector<std::string> AnimationStudioDocument::OpenableAssets(const std::string& extension) const {
    auto assets = Assets(extension);
    for(const auto& draft : parked_) {
        if(std::filesystem::path(reinterpret_cast<const char8_t*>(draft.reference.c_str())).extension() == extension &&
            std::ranges::find(assets, draft.reference) == assets.end()) {
            assets.push_back(draft.reference);
        }
    }
    std::ranges::sort(assets);
    return assets;
}
Result<void> AnimationStudioDocument::Save() {
    RefreshLocation();
    auto path = ResolveAnimationPath(root, reference);
    if(!path) {
        return std::unexpected(path.error());
    }
    const std::string expected = value.index() == 0 ? ".nxanim" : value.index() == 1 ? ".nxcontroller" : ".nxtimeline";
    if(path->extension() != expected) {
        return std::unexpected(Error(ErrorCategory::Resource, 393, "File extension must be " + expected));
    }
    std::error_code failure;
    std::filesystem::create_directories(path->parent_path(), failure);
    if(failure) {
        return std::unexpected(Error(ErrorCategory::FileSystem, 393, failure.message()));
    }
    auto saved = std::visit([&](const auto& document) { return SaveAnimationDocument(*path, document); }, value);
    if(saved) {
        const auto identity = EnsureAssetIdentity(root, *path);
        identity_ = identity ? *identity : "";
        identityPath_ = reference;
        dirty = false;
        savedRevision = ++revision;
        status = "Saved: " + reference;
        error = false;
    }
    return saved;
}
Result<void> AnimationStudioDocument::SaveAs(const std::string& destination) {
    const auto path = ResolveAnimationPath(root, destination);
    if(!path) {
        return std::unexpected(path.error());
    }
    std::error_code failure;
    const bool exists = std::filesystem::exists(*path, failure);
    if(failure) {
        return std::unexpected(Error(ErrorCategory::FileSystem, 393, failure.message()));
    }
    if(exists || std::ranges::any_of(parked_, [&](const auto& draft) {
        const auto reserved = ResolveAnimationPath(root, draft.reference);
        return reserved && *reserved == *path;
    })) {
        return std::unexpected(Error(ErrorCategory::Resource, 393, "Choose an unused animation asset path."));
    }
    const auto previous = reference;
    reference = destination;
    auto saved = Save();
    if(!saved) {
        reference = previous;
    }
    return saved;
}
void AnimationStudioDocument::RefreshLocation() {
    if(!identity_.empty() && reference == identityPath_) {
        const auto path = ResolveAssetIdentity(root, identity_);
        if(path) {
            const auto encoded = path->lexically_relative(root).generic_u8string();
            reference.assign(reinterpret_cast<const char*>(encoded.data()), encoded.size());
            identityPath_ = reference;
        }
    }
}
void AnimationStudioDocument::Changed(const Value& before, bool continuous) {
    if(!editing_) {
        undo_.push_back(before);
        if(undo_.size() > 100) {
            undo_.erase(undo_.begin());
        }
    }
    editing_ = continuous;
    redo_.clear();
    dirty = true;
    ++revision;
}
void AnimationStudioDocument::EndEdit() {
    editing_ = false;
}
void AnimationStudioDocument::Undo() {
    if(!undo_.empty()) {
        redo_.push_back(value);
        value = std::move(undo_.back());
        undo_.pop_back();
        dirty = true;
        ++revision;
    }
}
void AnimationStudioDocument::Redo() {
    if(!redo_.empty()) {
        undo_.push_back(value);
        value = std::move(redo_.back());
        redo_.pop_back();
        dirty = true;
        ++revision;
    }
}
std::vector<std::string> AnimationStudioDocument::Assets(const std::string& extension) const {
    std::vector<std::string> result;
    std::error_code errorCode;
    std::filesystem::recursive_directory_iterator iterator(root, std::filesystem::directory_options::skip_permission_denied, errorCode), end;
    for(; !errorCode && iterator != end && result.size() < 4096; iterator.increment(errorCode)) {
        const auto suffix = iterator->path().extension();
        const bool model = extension == "model" && (suffix == ".gltf" || suffix == ".glb");
        if(iterator->is_regular_file(errorCode) && (suffix == extension || model)) {
            const auto text = iterator->path().lexically_relative(root).generic_u8string();
            result.emplace_back(reinterpret_cast<const char*>(text.data()), text.size());
        }
    }
    std::ranges::sort(result);
    return result;
}
Result<void> AnimationStudioDocument::ImportModel(const std::filesystem::path& model) {
    ModelAssetLibrary library(root, ModelAssetData{});
    auto referenceResult = library.Reference(model);
    if(!referenceResult) {
        return std::unexpected(referenceResult.error());
    }
    auto loaded = library.Model(*referenceResult);
    if(!loaded) {
        return std::unexpected(loaded.error());
    }
    const auto folder = root / "Animations" / model.stem();
    std::filesystem::create_directories(folder);
    size_t created = 0;
    for(const auto& clip : (*loaded)->animations) {
        auto name = clip.name;
        for(auto& character : name) {
            if(std::string_view("<>:\"/\\|?*").find(character) != std::string_view::npos || static_cast<unsigned char>(character) < 32) {
                character = '_';
            }
        }
        if(name.empty()) {
            name = "Animation";
        }
        auto file = folder / std::filesystem::path(reinterpret_cast<const char8_t*>(name.c_str()));
        file += ".nxanim";
        if(std::filesystem::exists(file)) {
            continue;
        }
        AnimationClipDocument document;
        document.kind = AnimationClipKind::Skeletal;
        const auto sourceIdentity = EnsureAssetIdentity(root, model);
        document.source = sourceIdentity ? *sourceIdentity : *referenceResult;
        document.clip = clip.name;
        document.duration = clip.duration;
        auto result = SaveAnimationDocument(file, document);
        if(!result) {
            return result;
        }
        (void)EnsureAssetIdentity(root, file);
        ++created;
    }
    status = "Imported " + std::to_string(created) + " clips; existing assets were preserved.";
    return {};
}
Result<void> AnimationStudioDocument::MakeEditable() {
    auto* document = std::get_if<AnimationClipDocument>(&value);
    if(!document || document->source.empty()) {
        return {};
    }
    ModelAssetLibrary library(root, ModelAssetData{});
    auto source = library.Animation(document->source + "#animation/" + document->clip);
    if(!source) {
        return std::unexpected(source.error());
    }
    const Value before = value;
    document->skeletonSource = document->source;
    document->duration = (*source)->clip.duration;
    for(const auto& channel : (*source)->clip.channels) {
        const auto add = [&](const auto& keys, const char* property, AnimationInterpolation interpolation) {
            if(keys.empty()) {
                return;
            }
            AnimationTrack track;
            track.target = (*source)->nodePaths.at(channel.nodeIndex);
            track.component = "$node";
            track.property = property;
            track.interpolation = interpolation;
            for(const auto& frame : keys) {
                AnimationKey keyframe;
                keyframe.time = frame.time;
                keyframe.value = {frame.value.x, frame.value.y, frame.value.z};
                keyframe.inTangent = {frame.inTangent.x, frame.inTangent.y, frame.inTangent.z};
                keyframe.outTangent = {frame.outTangent.x, frame.outTangent.y, frame.outTangent.z};
                if constexpr(requires { frame.value.w; }) {
                    keyframe.value.push_back(frame.value.w);
                    keyframe.inTangent.push_back(frame.inTangent.w);
                    keyframe.outTangent.push_back(frame.outTangent.w);
                }
                track.keys.push_back(std::move(keyframe));
            }
            document->tracks.push_back(std::move(track));
        };
        add(channel.translations, "translation", channel.translationInterpolation);
        add(channel.rotations, "rotation", channel.rotationInterpolation);
        add(channel.scales, "scale", channel.scaleInterpolation);
        if(!channel.weights.empty()) {
            AnimationTrack track;
            track.target = (*source)->nodePaths.at(channel.nodeIndex);
            track.component = "$node";
            track.property = "weights";
            track.interpolation = channel.weightsInterpolation;
            for(const auto& frame : channel.weights) {
                track.keys.push_back({frame.time, frame.value, frame.inTangent, frame.outTangent});
            }
            document->tracks.push_back(std::move(track));
        }
    }
    document->source.clear();
    Changed(before, false);
    return {};
}
Result<void> AnimationStudioDocument::Attach(EditorSession& session) {
    auto saved = Save();
    if(!saved) {
        return saved;
    }
    auto entity = session.GetSelectedEntity();
    if(!entity.IsAlive()) {
        return std::unexpected(Error(ErrorCategory::Scene, 393, "Select an Entity first."));
    }
    const auto assetReference = identity_.empty() ? reference : identity_;
    if(value.index() == 0) {
        const auto kind = std::get<AnimationClipDocument>(value).kind;
        if(kind == AnimationClipKind::Keyframe) {
            auto* component = entity.GetComponent<KeyframeAnimationComponent>();
            if(!component) {
                component = entity.AddComponent<KeyframeAnimationComponent>();
            }
            component->clipAsset = assetReference;
            session.MarkDirty();
            return {};
        }
        if(kind == AnimationClipKind::Skeletal) {
            auto* component = entity.GetComponent<SkeletalAnimationComponent>();
            if(!component) {
                component = entity.AddComponent<SkeletalAnimationComponent>();
            }
            component->clipAsset = assetReference;
            session.MarkDirty();
            return {};
        }
        auto* player = entity.GetComponent<AnimationPlayerComponent>();
        if(!player) {
            player = entity.AddComponent<AnimationPlayerComponent>();
        }
        player->PlayAsset(assetReference);
    } else if(value.index() == 1) {
        if(auto* skeletal = entity.GetComponent<SkeletalAnimationComponent>()) {
            skeletal->controllerAsset = assetReference;
        } else if(auto* keyframe = entity.GetComponent<KeyframeAnimationComponent>()) {
            keyframe->controllerAsset = assetReference;
        } else {
            auto* animator = entity.GetComponent<AnimatorComponent>();
            if(!animator) {
                animator = entity.AddComponent<AnimatorComponent>();
            }
            animator->controllerAsset = assetReference;
        }
    } else {
        auto* timeline = entity.GetComponent<TimelinePlayerComponent>();
        if(!timeline) {
            timeline = entity.AddComponent<TimelinePlayerComponent>();
        }
        timeline->timelineAsset = assetReference;
    }
    session.MarkDirty();
    return {};
}
Result<void> AnimationStudioDocument::Preview(EditorSession& session, float deltaTime) {
    if(!preview || session.IsPlaying()) {
        return {};
    }
    auto valid = std::visit([](const auto& document) { return ValidateAnimationDocument(document); }, value);
    if(!valid) {
        return valid;
    }
    if(!previewLevel_ || previewReference_ != reference || previewKind_ != value.index() || activePreviewMesh_ != previewMesh) {
        auto created = session.CreateInstancePreview(root);
        if(!created) {
            return std::unexpected(created.error());
        }
        auto& level = **created;
        auto actor = level.CreateEntity("Preview Instance");
        auto* model = actor.AddComponent<PrimitiveRenderComponent>();
        if(!model) {
            return std::unexpected(Error(ErrorCategory::Scene, 393, "Cannot create the preview mesh component."));
        }
        // Meshを明示指定した場合はアセット由来の既定Meshより優先する。
        std::string mesh = previewMesh;
        if(mesh.empty()) {
            const auto setDefaultMesh = [&](const AnimationClipDocument& clip) {
                mesh = clip.skeletonSource.empty() ? clip.source : clip.skeletonSource;
            };
            if(const auto* clip = std::get_if<AnimationClipDocument>(&value)) {
                setDefaultMesh(*clip);
            } else if(const auto* controller = std::get_if<AnimatorDocument>(&value)) {
                const auto entry = std::ranges::find(controller->states, controller->entry, &AnimatorState::name);
                if(entry != controller->states.end()) {
                    const auto& asset = entry->blend == "Clip" || entry->motions.empty() ? entry->asset : entry->motions.front().asset;
                    if(const auto entryClip = level.Animations().PlaybackClip(asset)) {
                        setDefaultMesh(**entryClip);
                    }
                }
            }
        }
        model->shape = mesh.empty() ? PrimitiveShape::Sphere : PrimitiveShape::Asset;
        model->meshAsset = std::move(mesh);
        model->staticLighting = false;
        previewTarget_ = actor.GetComponent<PersistentIdComponent>()->value;
        previewReference_ = reference;
        previewKind_ = value.index();
        activePreviewMesh_ = previewMesh;
        previewLevel_ = std::move(*created);
    }
    auto* level = previewLevel_.get();
    auto target = level->FindEntity(previewTarget_);
    const float step = playing ? deltaTime * previewSpeed : 0.0f;
    // Clip/Timelineは再生ヘッドを共通時計で進め、インスタンスへ時刻を明示的に渡す。
    if(const auto* clip = std::get_if<AnimationClipDocument>(&value)) {
        time = AnimationClipTime(time + step, clip->duration, playing && previewLoop);
        playing = playing && (previewLoop ? clip->duration > 0 : time < clip->duration);
    } else if(const auto* timeline = std::get_if<TimelineDocument>(&value)) {
        time = AnimationClipTime(time + step, timeline->duration, playing && previewLoop);
        playing = playing && (previewLoop ? timeline->duration > 0 : time < timeline->duration);
    }
    if(auto* clip = std::get_if<AnimationClipDocument>(&value)) {
        level->Animations().OverrideClip(PreviewClipReference(), *clip);
        target.RemoveComponent<AnimatorComponent>();
        target.RemoveComponent<TimelinePlayerComponent>();
        if(clip->kind == AnimationClipKind::Keyframe) {
            target.RemoveComponent<AnimationPlayerComponent>();
            target.RemoveComponent<SkeletalAnimationComponent>();
            auto* component = target.GetComponent<KeyframeAnimationComponent>();
            if(!component) {
                component = target.AddComponent<KeyframeAnimationComponent>();
            }
            // アセット再生をStudioの時計で駆動する。
            component->directPlayback = true;
            component->clipAsset = PreviewClipReference();
            component->speedCurveAsset = previewSpeedCurve;
            component->elapsed = time;
            component->playing = false;
            component->loop = false;
            return level->Update(0);
        }
        if(clip->kind == AnimationClipKind::Skeletal) {
            target.RemoveComponent<AnimationPlayerComponent>();
            target.RemoveComponent<KeyframeAnimationComponent>();
            auto* component = target.GetComponent<SkeletalAnimationComponent>();
            if(!component) {
                component = target.AddComponent<SkeletalAnimationComponent>();
            }
            // アセット再生をStudioの時計で駆動する。
            component->directPlayback = true;
            component->clipAsset = PreviewClipReference();
            component->speedCurveAsset = previewSpeedCurve;
            component->elapsed = time;
            component->playing = false;
            component->loop = false;
            component->blendClipAsset.clear();
            component->layerAsset.clear();
            component->applyRootMotion = false;
            return level->Update(0);
        }
        target.RemoveComponent<KeyframeAnimationComponent>();
        target.RemoveComponent<SkeletalAnimationComponent>();
        auto* player = target.GetComponent<AnimationPlayerComponent>();
        if(!player) {
            player = target.AddComponent<AnimationPlayerComponent>();
        }
        target.RemoveComponent<AnimatorComponent>();
        target.RemoveComponent<TimelinePlayerComponent>();
        player->PlayAsset(PreviewClipReference());
        player->time = time;
        player->loop = false;
        player->playing = false;
    } else if(auto* controller = std::get_if<AnimatorDocument>(&value)) {
        // Controller/Timelineの未保存draftは評価器のoverrideから使用する。
        level->Animations().OverrideController(reference, *controller);
        const auto entry = std::ranges::find(controller->states, controller->entry, &AnimatorState::name);
        if(entry != controller->states.end()) {
            const auto& asset = entry->blend == "Clip" || entry->motions.empty() ? entry->asset : entry->motions.front().asset;
            if(const auto entryClip = level->Animations().PlaybackClip(asset)) {
                const auto kind = EffectiveAnimationClipKind(**entryClip);
                if(kind == AnimationClipKind::Skeletal) {
                    target.RemoveComponent<KeyframeAnimationComponent>();
                    if(!target.GetComponent<SkeletalAnimationComponent>()) {
                        static_cast<void>(target.AddComponent<SkeletalAnimationComponent>());
                    }
                } else if(kind == AnimationClipKind::Keyframe) {
                    target.RemoveComponent<SkeletalAnimationComponent>();
                    if(!target.GetComponent<KeyframeAnimationComponent>()) {
                        static_cast<void>(target.AddComponent<KeyframeAnimationComponent>());
                    }
                }
            }
        }
        // 変更した入力だけを渡し、Runtime が消費した Trigger を次フレームで再設定しない。
        const auto applyParameters = [&](auto& component) {
            if(const auto loaded = component.controller.SetParameters(component.controllerParameters); !loaded) {
                return;
            }
            for(const auto& [name, input] : previewParameterChanges) {
                component.controller.SetFloat(name, input);
            }
            if(!previewParameterChanges.empty()) {
                component.controllerParameters = component.controller.Parameters();
            }
            previewParameterChanges.clear();
        };
        if(auto* skeletal = target.GetComponent<SkeletalAnimationComponent>()) {
            skeletal->directPlayback = false;
            skeletal->controllerAsset = reference;
            skeletal->playing = playing;
            applyParameters(*skeletal);
            target.RemoveComponent<AnimatorComponent>();
            target.RemoveComponent<TimelinePlayerComponent>();
            return level->Update(step);
        }
        if(auto* keyframe = target.GetComponent<KeyframeAnimationComponent>()) {
            keyframe->directPlayback = false;
            keyframe->controllerAsset = reference;
            keyframe->playing = playing;
            applyParameters(*keyframe);
            target.RemoveComponent<AnimatorComponent>();
            target.RemoveComponent<TimelinePlayerComponent>();
            return level->Update(step);
        }
        auto* animator = target.GetComponent<AnimatorComponent>();
        if(!animator) {
            animator = target.AddComponent<AnimatorComponent>();
        }
        target.RemoveComponent<TimelinePlayerComponent>();
        animator->controllerAsset = reference;
        animator->playing = playing;
        for(const auto& [name, input] : previewParameterChanges) {
            animator->SetFloat(name, input);
        }
        previewParameterChanges.clear();
    } else {
        const auto& timelineDocument = std::get<TimelineDocument>(value);
        auto previewTimeline = timelineDocument;
        previewTimeline.loop = false;
        // 選択したターゲットのトラックだけを、専用インスタンスのルートへ割り当てる。
        std::erase_if(previewTimeline.tracks, [&](const auto& track) { return track.target != previewTimelineTarget; });
        for(auto& track : previewTimeline.tracks) {
            track.target.clear();
        }
        if(!target.GetComponent<CameraComponent>()) {
            // Cameraプロパティも同じインスタンスで評価し、FOVを独立カメラへ反映する。
            if(auto* camera = target.AddComponent<CameraComponent>()) {
                camera->enabled = false;
                camera->verticalFieldOfViewRadians = .785398f;
            }
        }
        level->Animations().OverrideTimeline(reference, previewTimeline);
        auto* timeline = target.GetComponent<TimelinePlayerComponent>();
        if(!timeline) {
            timeline = target.AddComponent<TimelinePlayerComponent>();
        }
        timeline->timelineAsset = reference;
        timeline->playing = false;
        timeline->time = time;
    }
    return level->Update(value.index() == 1 ? step : 0);
}
void AnimationStudioDocument::PreparePreviewCamera(Level& level, RenderScene& scene) const {
    scene.grid = MakeEditorPreviewFloor(previewGrid);
    const auto actor = level.FindEntity(previewTarget_);
    const auto* model = actor.GetComponent<PrimitiveRenderComponent>();
    const bool sphere = model && model->shape == PrimitiveShape::Sphere;
    scene.grid.height = sphere ? -.5f : 0.0f;
    scene.directionalLight.direction = {.36f, .8f, -.48f};
    scene.directionalLight.intensity = 2.0f;
    scene.ambientIrradiance = {.12f, .12f, .12f};
    Vector3 center = previewPan + Vector3{0, sphere ? 0.0f : .8f, 0};
    if(const auto* transform = actor.GetComponent<TransformComponent>()) {
        center = center + Vector3{transform->worldMatrix.elements[12], transform->worldMatrix.elements[13],
            transform->worldMatrix.elements[14]};
    }
    const auto* camera = actor.GetComponent<CameraComponent>();
    const float fov = camera ? std::clamp(camera->verticalFieldOfViewRadians, .01f, 3.0f) : .785398f;
    const auto forward = UI::PreviewOrbitForward(previewYaw, previewPitch);
    const auto world = MakeAffineMatrix(Vector3::One(), Quaternion::FromEulerRadians({previewPitch, previewYaw, 0}),
        center - forward * previewDistance);
    if(const auto view = TryInverse(world)) {
        const auto projection = MakePerspectiveFovMatrix(fov, 16.0f / 9, .02f, 10000);
        scene.camera = RenderCamera{{}, *view, projection, Multiply(*view, projection)};
    }
}
void AnimationStudioDocument::StopPreview(EditorSession&) {
    preview = playing = false;
    previewImageVisible = false;
    previewParameterChanges.clear();
    previewLevel_.reset();
}
void AnimationStudioDocument::Report(const Result<void>& result) {
    if(!result) {
        status = result.error().GetMessageText();
        error = true;
    } else {
        if(error) {
            status.clear();
        }
        error = false;
    }
}
}
