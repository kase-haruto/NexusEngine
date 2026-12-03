#pragma once
#include "Foundation/Error/Result.h"
#include "Foundation/Input/InputFrame.h"
#include "Public/Nexus/GameInput.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <memory>

namespace NexusEngine {
struct EnhancedInputDefinition;
struct InputDebugFrame;
class EnhancedInputRuntime;
/** 操作の値型。Buttonでも閾値を越えるアナログ入力を割り当てられる。 */
enum class InputActionType : uint32_t { Button, Axis1D, Axis2D, Axis3D };
enum class InputBindingSource : uint32_t {
    Key, GamepadButton, LeftX, LeftY, RightX, RightY,
    LeftTrigger, RightTrigger, MouseX, MouseY, Wheel
};
struct InputBinding {
    InputBindingSource source = InputBindingSource::Key;
    uint32_t code = 32;
    uint32_t slot = 0;
    std::array<float, 3> scale {1, 0, 0};
    friend bool operator==(const InputBinding&, const InputBinding&) = default;
};
/** Project共通の定義。デバイス状態やWorldへの参照を保存しない。 */
struct InputConfiguration {
    std::shared_ptr<const EnhancedInputDefinition> enhanced;
    bool IsValid() const noexcept;
    static InputConfiguration Defaults();
    static Result<InputConfiguration> Load(const std::filesystem::path& file, const std::filesystem::path& assets = {});
    Result<void> Save(const std::filesystem::path& file) const;
    friend bool operator==(const InputConfiguration&, const InputConfiguration&) = default;
};
/** Levelごとの評価状態。1回のframe採取から全言語が同じ非消費snapshotを読む。 */
class InputConfigurationRuntime {
public:
    InputConfigurationRuntime();
    ~InputConfigurationRuntime();
    void Configure(InputConfiguration map);
    void Advance(const InputFrame& input) noexcept;
    bool AddContext(std::string_view context, int32_t priority) noexcept;
    bool RemoveContext(std::string_view context) noexcept;
    void ClearContexts() noexcept;
    const NexusEnhancedInputFrameV1& EnhancedFrame() const noexcept;
    const NexusEnhancedInputFrameV2& EnhancedFrame3D() const noexcept;
    const NexusInputActionsFrameV1& Frame() const noexcept;
    const InputConfiguration& Map() const noexcept;
    /** @brief 次の入力frameに診断収集を要求する。 */
    const InputDebugFrame* RequestDebugFrame();
private:
    InputConfiguration map_;
    std::unique_ptr<EnhancedInputRuntime> enhanced_;
};
}
