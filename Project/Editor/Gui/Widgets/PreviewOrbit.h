#pragma once
#include "ThirdParty/imgui/imgui.h"
#include "Foundation/Math/Vector3.h"
#include <string_view>

namespace NexusEngine::UI {
/** 16:9ターゲットと、ドラッグ・ホイール入力を所有する共通プレビュー領域。 */
bool DrawPreviewOrbitSurface(ImTextureID texture, ImVec2 size, std::string_view hint,
    float& yaw, float& pitch, float& distance, Vector3& pan, float minDistance, float maxDistance);
/** モデル中心からのパンを解除し、ブラウズ中の角度を保ってフレームし直す。 */
void FocusPreviewOrbit(float& distance, Vector3& pan, float homeDistance);
/** カメラから注視点を向く方向を、両プレビューで同じEuler規約に揃える。 */
Vector3 PreviewOrbitForward(float yaw, float pitch);
}
