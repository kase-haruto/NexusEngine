#pragma once
#include "InputConfiguration.h"
#include <memory>

namespace NexusEngine {
// Actionは操作の意味と評価方法、Contextはdeviceとの対応だけを所有する。
enum class InputModifierKind : uint32_t { Scale, Negate, Swizzle, DeadZone, Normalize, ResponseCurve };
struct InputModifier {
    InputModifierKind kind = InputModifierKind::Scale;
    std::array<float, 2> value{1, 1};
    friend bool operator==(const InputModifier&, const InputModifier&) = default;
};
enum class InputTriggerKind : uint32_t { Down, Pressed, Released, Hold, Tap, Chord };
struct InputTrigger {
    InputTriggerKind kind = InputTriggerKind::Down;
    float threshold = .5f;
    float seconds = .5f;
    std::string chord; //< 他Actionの安定した操作ID。同じContext内で先に列挙する必要はない。
    friend bool operator==(const InputTrigger&, const InputTrigger&) = default;
};
struct InputActionAsset {
    std::string name = "Action"; //< コードから参照するID。ファイル名と分離し、改名で変更しない。
    InputActionType type = InputActionType::Button;
    bool consumeInput = true;
    std::vector<InputModifier> modifiers;
    InputTrigger trigger;
    friend bool operator==(const InputActionAsset&, const InputActionAsset&) = default;
};
struct InputAssetMapping {
    std::string action; //< Assets rootからの相対参照、または共通AssetIdentityのUUID参照。
    InputBinding binding;
    std::vector<InputModifier> modifiers;
    friend bool operator==(const InputAssetMapping&, const InputAssetMapping&) = default;
};
struct InputMappingContextAsset {
    std::string name = "Gameplay";
    std::vector<InputAssetMapping> mappings;
    friend bool operator==(const InputMappingContextAsset&, const InputMappingContextAsset&) = default;
};
struct InputContextReference {
    std::string asset;
    int32_t priority = 0;
    bool active = true;
    friend bool operator==(const InputContextReference&, const InputContextReference&) = default;
};
struct EnhancedInputContext {
    InputContextReference reference;
    InputMappingContextAsset value;
    std::vector<size_t> actions; //< 検証済みmappingに対応するAction index。
};
struct EnhancedInputDefinition {
    std::vector<InputActionAsset> actions;
    std::vector<EnhancedInputContext> contexts;
};
/** CPUのみのAsset serializer。読込ではディスクへ書き込まず、既存AssetIdentityで参照を解決する。 */
class InputAssets final {
public:
    static bool IsValid(const EnhancedInputDefinition& definition) noexcept;
    static Result<InputActionAsset> LoadAction(const std::filesystem::path& file);
    static Result<InputMappingContextAsset> LoadContext(const std::filesystem::path& file);
    static Result<void> Save(const std::filesystem::path& file, const InputActionAsset& value);
    static Result<void> Save(const std::filesystem::path& file, const InputMappingContextAsset& value);
    static Result<InputConfiguration> LoadProject(const std::filesystem::path& file, const std::filesystem::path& assets);
    static Result<void> SaveProject(const std::filesystem::path& file, const std::vector<InputContextReference>& contexts);

};
/** Levelごとの時間・Context・trigger状態。Asset定義とは分け、Play停止と再構成で破棄する。 */
class EnhancedInputRuntime final {
public:
    explicit EnhancedInputRuntime(std::shared_ptr<const EnhancedInputDefinition> definition);
    void Advance(const InputFrame& input) noexcept;
    bool AddContext(std::string_view name, int32_t priority) noexcept;
    bool RemoveContext(std::string_view name) noexcept;
    void ClearContexts() noexcept;
    const NexusInputActionsFrameV1& Frame() const noexcept;
    const NexusEnhancedInputFrameV1& EnhancedFrame() const noexcept;
private:
    std::shared_ptr<const EnhancedInputDefinition> definition_;
    NexusEnhancedInputFrameV1 frame_{};
    std::array<bool, 32> pending_{};
    std::array<int32_t, 32> pendingPriorities_{};
    std::array<float, 32> held_{};
    std::array<bool, 32> actuated_{}, triggered_{};
    std::array<std::array<bool, 256>, 32> blocked_{}, suppressedBindings_{};
};
}
