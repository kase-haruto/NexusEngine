#include "TimelinePlayerComponent.h"
#include <cmath>
namespace NexusEngine {
bool TimelinePlayerComponent::IsValid() const noexcept {
    return std::isfinite(time) && time >= 0 && std::isfinite(speed) && speed >= 0;
}
void TimelinePlayerComponent::Play() noexcept {
    playing = true;
}
void TimelinePlayerComponent::Pause() noexcept {
    playing = false;
}
void TimelinePlayerComponent::Resume() noexcept {
    Play();
}
void TimelinePlayerComponent::Stop() noexcept {
    Pause();
    time = 0;
}
void TimelinePlayerComponent::Restart() noexcept {
    time = 0;
    Play();
}
bool TimelinePlayerComponent::Seek(float seconds) noexcept {
    if(!std::isfinite(seconds) || seconds < 0) {
        return false;
    }
    time = seconds;
    return true;
}
bool TimelinePlayerComponent::IsFinished(float duration, bool assetLoop) const noexcept {
    return !loop && !assetLoop && duration > 0 && time >= duration;
}
}
