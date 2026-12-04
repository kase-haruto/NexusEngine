#pragma once
#include "InputConfiguration.h"
#include <memory>

namespace NexusEngine {
// Actionは操作の意味と評価方法、Contextはdeviceとの対応だけを所有する。
enum class InputModifierKind : uint32_t { Scale, Negate, Swizzle, DeadZone, Normalize, ResponseCurve, ClampMagnitude, UnitNormalize };
struct InputModifier {
    InputModifierKind kind = InputModifierKind::Scale;
    std::array<float, 2> value{1, 1};
    friend bool operator==(const InputModifier&, const InputModifier&) = default;
};
enum class InputTriggerKind : uint32_t { Down, Pressed, Released, Hold, Tap, Chord, DoubleTap };
struct InputTrigger {
    InputTriggerKind kind = InputTriggerKind::Down;
    float threshold = .5f;
    float seconds = .5f;
    std::string chord; //< 他Actionの安定した操作ID。同じContext内で先に列挙する必要はない。
    friend bool operator==(const InputTrigger&, const InputTrigger&) = default;
};
enum class InputAxisAggregation : uint32_t { Sum, Strongest };
/** 入力操作の型、合成方法と評価設定を保持するアセット。 */
struct InputActionAsset {
    std::string name = "Action"; //< コードから参照するID。ファイル名と分離し、改名で変更しない。
    InputActionType type = InputActionType::Button;
    bool consumeInput = true;
    std::vector<InputModifier> modifiers;
    InputTrigger trigger;
    std::string displayName; //< 空なら操作IDを表示する。
    std::string description; //< Actionの用途を説明する編集用メタデータ。
    InputAxisAggregation aggregation = InputAxisAggregation::Sum; //< 軸のMapping値合成。
    std::string assetReference; //< 構成読込時に取得したUUID。Action JSONには格納しない。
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
    std::string assetReference; //< 登録済みUUID。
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
    /** @brief 解決前のContext参照を読み込む。参照切れもEditorから編集できる。
     *  @param file Projectの入力設定ファイル。
     */
    static Result<std::vector<InputContextReference>> LoadProjectReferences(const std::filesystem::path& file);
    static Result<InputConfiguration> LoadProject(const std::filesystem::path& file, const std::filesystem::path& assets);
    static Result<void> SaveProject(const std::filesystem::path& file, const std::vector<InputContextReference>& contexts);

};
/** 明示的に要求された入力frameの診断。文字列はRuntimeのアセット定義を参照する。 */
struct InputDebugFrame {
    enum class MappingState { Evaluated, Shadowed, Consumed, Disconnected, Suppressed, Invalid };
    struct Context {
        std::string_view name;
        int32_t priority;
    };
    struct Mapping {
        std::string_view context, action;
        size_t index;
        MappingState state;
        std::array<float, 3> before{}, after{};
    };
    std::vector<Context> contexts;
    std::vector<Mapping> mappings;
    std::array<std::array<float, 3>, 32> beforeActionModifiers{};
    std::array<std::array<float, 3>, 32> afterActionModifiers{};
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
    const NexusEnhancedInputFrameV2& EnhancedFrame3D() const noexcept;
    /** @brief 次の評価で診断を収集し、直前に収集したframeを取得する。 */
    const InputDebugFrame* RequestDebugFrame();
private:
    std::unique_ptr<InputDebugFrame> debugFrame_; //< 診断を開いたRuntimeだけ確保する。
    bool debugRequested_ = false, debugAvailable_ = false;
    std::shared_ptr<const EnhancedInputDefinition> definition_;
    NexusEnhancedInputFrameV2 frame3D_{}; //< 3D応答のXYとイベントは従来snapshotと共有する。
    NexusEnhancedInputFrameV1& frame_ = frame3D_.base;
    std::array<size_t, 32> chordActions_{}; //< 構成時に解決したChordのAction index。
    std::array<bool, 32> pending_{};
    std::array<int32_t, 32> pendingPriorities_{};
    struct DoubleTapState {
        size_t context = 0; //< 進行中のジェスチャーを所有するContext。
        float elapsed = 0; //< 最初の短押しを解放してからの経過秒数。
        bool pending = false; //< ジェスチャーが進行中。
        bool firstReleased = false; //< 最初の短押しを解放済み。
    };
    std::array<DoubleTapState, 32> doubleTaps_{}; //< Actionごとのジェスチャー状態。
    std::array<float, 32> held_{};
    std::array<bool, 32> actuated_{}, triggered_{};
    std::array<std::array<bool, 256>, 32> blocked_{}, suppressedBindings_{};
    bool inputWasSuppressed_ = false; //< 初回入力とfocus復帰を区別する。
};
}
