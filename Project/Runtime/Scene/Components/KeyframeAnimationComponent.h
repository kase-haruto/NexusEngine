#pragma once
#include "Foundation/Reflection/ReflectionMarkers.h"
#include "Runtime/Animation/AnimationPlayback.h"
#include "Runtime/Animation/AnimationControllerPlayer.h"
#include <string>

NEXUS_REFLECT_COMPONENT(KeyframeAnimationComponent, "KeyframeAnimation", "component.keyframeAnimation", clipAsset, speedCurveAsset, playbackSpeed, loop, playing, elapsed, speedCurveDuration, controllerAsset, controllerParameters, reverseEvents)
NEXUS_COMPONENT_EDITOR(KeyframeAnimationComponent, "Animation", "componentBrowser.description.keyframe", "details.Animation")

namespace NexusEngine {
/** \brief Entityの数値プロパティclipを再生する。骨格姿勢と描画資源は所有しない。 */
struct KeyframeAnimationComponent {
    std::string clipAsset; //< Assets相対.nxanim
    std::string speedCurveAsset; //< 空なら等速。共有.curve参照
    float playbackSpeed = 1; //< 基本速度。負値で逆再生
    bool loop = true; //< clip時刻をwrapする
    bool playing = true; //< ユーザーの再生要求
    float elapsed = 0; //< 速度に依存しない経過秒。scrubの入力
    float speedCurveDuration = 0; //< 0はclip長
    AnimationPlayback playback; //< Entity専有のclock。Reflection/assetには保存しない
    std::string activeClip; //< 再選択検出。保存しない
    std::string controllerAsset, controllerParameters = "{}";
    AnimationControllerPlayer controller;
    std::string activeController;
    bool directPlayback = false; //< スクリプトの直接再生中は Controller の時計を評価しない
    bool paused = false; //< 一時停止と初期停止を区別する実行時フラグ
    bool explicitlyStopped = false; //< Stop後は姿勢を適用しない。Seekは停止中の編集プレビューを再開する。
    bool runtimeDriven = false;
    bool timelineDriven = false; //< frame内のTimeline所有権。controller時計は借用中に進めない
    std::vector<ControllerEventRange> timelineRanges;
    std::vector<AnimationPoseSample> samples;
    bool reverseEvents = false; //< 逆方向のイベント通知を明示許可する
    bool IsValid() const;
    /** \brief 明示的な一時停止中の場合に true。 */
    bool IsPaused() const noexcept;
    void Play();
    void Pause();
    void Resume();
    void Restart();
    void PlayClip(const std::string& asset);
    void UseController();
    /** \brief 割り当て済みControllerのステートを再生し、自動遷移を再開する。 */
    Result<void> PlayState(const AnimatorDocument& document, const std::string& name);
    void Stop();
    /** \brief 独立経過秒へ移動する。再生要求を変更せず次の評価で積分し直す。 */
    void Seek(float seconds);
    /** \brief 等速の直接Clip再生を0〜1の位置へ移す。 */
    Result<void> SeekNormalized(float position, float duration);
};
}
