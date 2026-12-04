#pragma once
#include "Foundation/Reflection/ReflectionMarkers.h"
#include <string>

NEXUS_REFLECT_COMPONENT(TimelinePlayerComponent, "TimelinePlayer", "component.timeline", timelineAsset, time, playing, loop, speed)
NEXUS_COMPONENT_EDITOR(TimelinePlayerComponent, "Animation", "componentBrowser.description.timeline", "details.Animation")
namespace NexusEngine {
/** Timelineが対象を制御する間だけAnimatorより優先する。timeは秒単位でシーク可能。 */
struct TimelinePlayerComponent {
    std::string timelineAsset;
    float time = 0;
    bool playing = true, loop = false;
    float speed = 1;
    bool IsValid() const noexcept;
    /** \brief 現在の位置から再生する。 */
    void Play() noexcept;
    /** \brief 現在の位置を維持して時計を停止する。 */
    void Pause() noexcept;
    /** \brief 一時停止位置から再開する。 */
    void Resume() noexcept;
    /** \brief 時計を止め、開始位置に戻る。 */
    void Stop() noexcept;
    /** \brief 開始位置から再生する。 */
    void Restart() noexcept;
    /** \brief 有限の非負秒を指定する。 */
    bool Seek(float seconds) noexcept;
    /** \brief ループなしで終端に達した場合に true。 */
    bool IsFinished(float duration, bool assetLoop) const noexcept;
};
}
