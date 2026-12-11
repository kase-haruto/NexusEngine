#include "KeyframeAnimationComponent.h"
#include <cmath>

namespace NexusEngine {
bool KeyframeAnimationComponent::IsValid() const {
    return std::isfinite(playbackSpeed) && std::abs(playbackSpeed) <= 1e6f &&
        std::isfinite(elapsed) && elapsed >= 0 && elapsed <= 1e12f &&
        std::isfinite(speedCurveDuration) && speedCurveDuration >= 0 && speedCurveDuration <= 1e12f;
}
bool KeyframeAnimationComponent::IsPaused() const noexcept {
    return paused && !playing;
}
void KeyframeAnimationComponent::Play() {
    explicitlyStopped = false;
    paused = false;
    playing = true;
}
void KeyframeAnimationComponent::Pause() {
    paused = paused || playing;
    playing = false;
}
void KeyframeAnimationComponent::Stop() {
    explicitlyStopped = true;
    paused = false;
    playing = false;
    elapsed = 0;
    playback.Stop();
    controller.Stop();
}
void KeyframeAnimationComponent::Resume() {
    Play();
}
void KeyframeAnimationComponent::Restart() {
    Stop();
    Play();
}
void KeyframeAnimationComponent::PlayClip(const std::string& asset) {
    if(asset.empty()) {
        return;
    }
    // Controller のアセット参照と個体パラメータは復帰時にも使用する。
    clipAsset = asset;
    activeClip.clear();
    directPlayback = true;
    Restart();
}
Result<void> KeyframeAnimationComponent::PlayState(const AnimatorDocument& document, const std::string& name) {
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
    Play();
    return {};
}
void KeyframeAnimationComponent::UseController() {
    directPlayback = false;
    Restart();
}
Result<void> KeyframeAnimationComponent::SeekNormalized(float position, float duration) {
    if((!directPlayback && !controllerAsset.empty()) || timelineDriven || !speedCurveAsset.empty()) {
        return std::unexpected(Error(ErrorCategory::Scene, 397, "Normalized seek requires a constant-speed direct clip."));
    }
    const auto normalized = NormalizedAnimationElapsed(position, duration, playbackSpeed);
    if(!normalized) {
        return std::unexpected(normalized.error());
    }
    Seek(*normalized);
    return {};
}
void KeyframeAnimationComponent::Seek(float seconds) {
    if(std::isfinite(seconds) && seconds >= 0 && seconds <= 1e12f) {
        explicitlyStopped = false;
        elapsed = seconds;
        controller.Seek(seconds);
    }
}
}
