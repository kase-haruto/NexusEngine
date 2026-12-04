#include "SkeletalAnimationComponent.h"
#include <cmath>
#include <algorithm>

namespace NexusEngine {
bool SkeletalAnimationComponent::IsValid() const {
    return std::isfinite(rootMotionAxes.x) && rootMotionAxes.x >= 0 && rootMotionAxes.x <= 1 &&
        std::isfinite(rootMotionAxes.y) && rootMotionAxes.y >= 0 && rootMotionAxes.y <= 1 &&
        std::isfinite(rootMotionAxes.z) && rootMotionAxes.z >= 0 && rootMotionAxes.z <= 1 &&
        std::isfinite(playbackSpeed) && std::abs(playbackSpeed) <= 1e6f &&
        std::isfinite(blendSpeed) && std::abs(blendSpeed) <= 1e6f &&
        std::isfinite(elapsed) && elapsed >= 0 && elapsed <= 1e12f &&
        std::isfinite(speedCurveDuration) && speedCurveDuration >= 0 && speedCurveDuration <= 1e12f &&
        std::isfinite(blendWeight) && blendWeight >= 0 && blendWeight <= 1 &&
        std::isfinite(crossfadeDuration) && crossfadeDuration >= 0 && crossfadeDuration <= 1e12f &&
        std::isfinite(blendElapsed) && blendElapsed >= 0 && blendElapsed <= 1e12f &&
        std::isfinite(transitionElapsed) && transitionElapsed >= 0 && transitionElapsed <= 1e12f;
}
bool SkeletalAnimationComponent::IsPaused() const noexcept {
    return paused && !playing;
}
void SkeletalAnimationComponent::Play() {
    paused = false;
    playing = true;
}
void SkeletalAnimationComponent::Pause() {
    paused = paused || playing;
    playing = false;
}
void SkeletalAnimationComponent::Stop() {
    paused = false;
    playing = false;
    elapsed = blendElapsed = transitionElapsed = 0;
    transitioning = false;
    playback.Stop();
    controller.Stop();
    blendPlayback.Stop();
    samples.clear();
    rootRanges.clear();
    frozenSource.clear();
    for(auto& layer : layers) {
        layer.elapsed = 0;
        layer.clock.Stop();
    }
}
void SkeletalAnimationComponent::Resume() {
    Play();
}
void SkeletalAnimationComponent::Restart() {
    Stop();
    Play();
}
void SkeletalAnimationComponent::PlayClip(const std::string& asset) {
    if(asset.empty()) {
        return;
    }
    // Controller のアセット参照と個体パラメータは復帰時にも使用する。
    blendClipAsset.clear();
    blendWeight = 0;
    clipAsset = asset;
    activeClip.clear();
    directPlayback = true;
    Restart();
}
void SkeletalAnimationComponent::CrossFadeClip(const std::string& asset, float seconds, float speed, bool shouldLoop) {
    if(asset.empty() || !std::isfinite(seconds) || seconds < 0 || !std::isfinite(speed) || std::abs(speed) > 1e6f) {
        return;
    }
    if(clipAsset.empty() && samples.empty()) {
        playbackSpeed = speed;
        loop = shouldLoop;
        PlayClip(asset);
        return;
    }
    // Controller の最終評価姿勢を遷移中の入力として保持する。
    const bool leavingController = !directPlayback && !controllerAsset.empty();
    if(leavingController && !samples.empty()) {
        clipAsset = samples.front().asset;
    }
    CrossFade(asset, seconds, speed, shouldLoop);
    if(leavingController) {
        frozenSource = samples;
    }
    directPlayback = true;
}
Result<void> SkeletalAnimationComponent::PlayState(const AnimatorDocument& document, const std::string& name) {
    if(controllerAsset.empty()) {
        return std::unexpected(Error(ErrorCategory::Scene, 397, "No animation controller assigned."));
    }
    auto selected = controller.PlayState(document, name);
    if(!selected) {
        return selected;
    }
    // 評価器に現在の割り当てを伝え、次の更新でEntryに戻されないようにする。
    directPlayback = false;
    activeController = controllerAsset;
    elapsed = 0;
    transitioning = false;
    blendClipAsset.clear();
    frozenSource.clear();
    blendWeight = 0;
    Play();
    return {};
}
void SkeletalAnimationComponent::UseController() {
    directPlayback = false;
    Restart();
}
Result<void> SkeletalAnimationComponent::SeekNormalized(float position, float duration) {
    if((!directPlayback && !controllerAsset.empty()) || timelineDriven || !speedCurveAsset.empty() || transitioning || !blendClipAsset.empty()) {
        return std::unexpected(Error(ErrorCategory::Scene, 397, "Normalized seek requires a constant-speed direct clip."));
    }
    const auto normalized = NormalizedAnimationElapsed(position, duration, playbackSpeed);
    if(!normalized) {
        return std::unexpected(normalized.error());
    }
    Seek(*normalized);
    return {};
}
void SkeletalAnimationComponent::Seek(float seconds) {
    if(!std::isfinite(seconds) || seconds < 0 || seconds > 1e12f) {
        return;
    }
    const float delta = seconds - elapsed;
    controller.Seek(seconds);
    for(auto& layer : layers) {
        layer.elapsed = (std::max)(0.0f, layer.elapsed + delta);
    }
    elapsed = seconds;
    blendElapsed = transitioning ? (std::max)(0.0f, blendElapsed + delta) : seconds;
    if(transitioning) {
        transitionElapsed = (std::max)(0.0f, transitionElapsed + delta);
    }
}
void SkeletalAnimationComponent::CrossFade(const std::string& target, float seconds, float targetSpeed, bool targetLoop) {
    if(target.empty() || !std::isfinite(seconds) || seconds < 0 || !std::isfinite(targetSpeed) || std::abs(targetSpeed) > 1e6f) {
        return;
    }
    // 直前frameで評価した入力の時刻/比率を固定する。支配clipへの切替によるjumpを作らない。
    if((transitioning || blendWeight > 0) && !samples.empty()) {
        frozenSource.clear();
        for(const auto& sample : samples) {
            if(sample.weight > 0 && sample.mode == PoseBlendMode::Normalized) {
                frozenSource.push_back(sample);
            }
        }
    } else {
        frozenSource.clear();
    }
    blendClipAsset = target;
    blendSpeed = targetSpeed;
    blendLoop = targetLoop;
    blendElapsed = transitionElapsed = 0;
    blendPlayback.Stop();
    crossfadeDuration = seconds;
    blendWeight = seconds == 0 ? 1.0f : 0.0f;
    transitioning = true;
    Play();
}
}
