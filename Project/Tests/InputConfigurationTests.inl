#include "Runtime/Input/InputAssets.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Project/ProjectJson.h"
#include <algorithm>
// 別Assetの実読込と公開APIを使い、評価の順序・時間・Contextの境界を確認する。
void InputConfigurationOperations() {
    const auto id = CreateUuid();
    assert(id);
    const auto root = std::filesystem::absolute("Generated/EnhancedInputTests") / *id;
    const auto assets = root / "Assets";
    std::filesystem::create_directories(assets / "Input");
    std::filesystem::create_directories(root / "Config");
    const auto templates = std::filesystem::absolute("Project/Templates/Samples/Shared/Input");
    for(const auto& entry : std::filesystem::directory_iterator(templates)) {
        const auto destination = entry.path().filename() == "Input.settings" ? root / "Config/Input.settings" : assets / "Input" / entry.path().filename();
        std::filesystem::copy_file(entry.path(), destination);
    }
    const auto file = root / "Config/Input.settings";
    auto map = InputConfiguration::Load(file, assets);
    assert(map && map->IsValid() && map->enhanced->actions.size() == 7);
    // 旧versionを受理せず、設定欠落は明示的な空構成になる。
    const auto invalid = root / "Config/Invalid.settings";
    assert(ProjectJson::Write(invalid, {{"version", 1}, {"actions", ProjectJson::Json::array()}}));
    assert(!InputConfiguration::Load(invalid, assets));
    assert(InputConfiguration::Load(root / "Config/Missing.settings", assets)->enhanced->actions.empty());
    Level level, other;
    assert(level.LoadEmpty() && other.LoadEmpty());
    assert(level.SetResourceRoot(root));
    assert(level.SetInputConfiguration(file, assets));
    GameApiBridge bridge(level), foreign(other);
    const auto api = GameApiBridge::Services();
    uint64_t client = 0, foreignClient = 0;
    assert(GameApiBridge::OpenNativeServices(bridge.World(), &client) == NEXUS_GAME_OK);
    assert(GameApiBridge::OpenNativeServices(foreign.World(), &foreignClient) == NEXUS_GAME_OK);
    NexusGame::Input input({1, sizeof(NexusGameServicesContextV1), bridge.World(), client, api});
    NexusGame::ActionFrame actions, again;
    InputFrame raw;
    raw.focused = true;
    raw.deltaSeconds = .2f;
    raw.Key(32, true);
    raw.Key('W', true);
    raw.Key('D', true);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK);
    assert(actions.Pressed("Jump") && actions.HasEvent("Jump", NEXUS_INPUT_STARTED));
    assert(actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    assert(input.ReadActions(again) == NEXUS_GAME_OK && again.Pressed("Jump"));
    assert(std::abs(actions.Vector2("Move")[0] - .7071067f) < .0001f);
    // マウス差分は設定したScaleのみを適用し、1へ暗黙clampしない。
    raw.ClearTransitions();
    raw.deltaX = 100;
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.Vector2("Look")[0] == 10);
    // Context要求は次の入力採取境界まで現在のsnapshotを変更しない。
    assert(input.AddMappingContext("Menu", 100) == NEXUS_GAME_OK);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.Context() == "Gameplay");
    raw.ClearTransitions();
    raw.Key(27, true);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.Context() == "Menu");
    assert(actions.Pressed("Cancel") && !actions.Pressed("Pause"));
    assert(input.RemoveMappingContext("Menu") == NEXUS_GAME_OK);
    raw.ClearTransitions();
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && !actions.Pressed("Pause"));
    raw.Key(27, false);
    level.SetFrameInput(raw);
    raw.ClearTransitions();
    raw.Key(27, true);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.Pressed("Pause"));
    assert(input.AddMappingContext("Unknown") == NEXUS_GAME_INVALID_ARGUMENT);
    // Holdはdtで評価し、複数回Readしても時間を進めない。
    const auto jumpFile = assets / "Input/IA_Jump.inputaction";
    auto jump = InputAssets::LoadAction(jumpFile);
    assert(jump);
    jump->trigger.kind = InputTriggerKind::Hold;
    jump->trigger.seconds = .4f;
    assert(InputAssets::Save(jumpFile, *jump));
    assert(level.SetInputConfiguration(file));
    raw = {};
    raw.focused = true;
    raw.deltaSeconds = .2f;
    raw.Key(32, true);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_ONGOING));
    assert(input.ReadActions(again) == NEXUS_GAME_OK && !again.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    raw.ClearTransitions();
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    raw.Key(32, false);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_COMPLETED));
    raw.ClearTransitions();
    raw.Key(32, true);
    level.SetFrameInput(raw);
    raw.LoseFocus();
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_CANCELED));
    // Tapの短押し・同一frame tap、Context解除の取消。
    jump->trigger.kind = InputTriggerKind::Tap;
    jump->trigger.seconds = .3f;
    assert(InputAssets::Save(jumpFile, *jump));
    assert(level.SetInputConfiguration(file));
    raw = {};
    raw.focused = true;
    raw.deltaSeconds = .1f;
    raw.Key(32, true);
    level.SetFrameInput(raw);
    raw.ClearTransitions();
    raw.Key(32, false);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    raw.ClearTransitions();
    raw.Key(32, true);
    raw.Key(32, false);
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    assert(input.ClearMappingContexts() == NEXUS_GAME_OK);
    raw.ClearTransitions();
    level.SetFrameInput(raw);
    assert(input.ReadActions(actions) == NEXUS_GAME_OK && !actions.HasEvent("Jump", NEXUS_INPUT_TRIGGERED));
    // Modifier列は登録順で評価する。マウスの未加工値と任意の正規化を区別する。
    auto definition = std::make_shared<EnhancedInputDefinition>();
    InputActionAsset axis;
    axis.name = "Axis";
    axis.type = InputActionType::Axis2D;
    axis.trigger.threshold = 0;
    axis.modifiers = {{InputModifierKind::Scale, {2, 3}}, {InputModifierKind::Negate},
        {InputModifierKind::Swizzle}, {InputModifierKind::ResponseCurve, {2, 1}}};
    definition->actions.push_back(axis);
    EnhancedInputContext axisContext;
    axisContext.reference = {"Axis.inputcontext", 0, true};
    axisContext.value.name = "AxisContext";
    axisContext.value.mappings = {{"Axis.inputaction", {InputBindingSource::MouseX, 0, 0, {1, 0}}},
        {"Axis.inputaction", {InputBindingSource::MouseY, 0, 0, {0, 1}}}};
    axisContext.actions = {0, 0};
    definition->contexts.push_back(axisContext);
    InputConfigurationRuntime evaluation;
    evaluation.Configure({definition});
    InputFrame sample;
    sample.focused = true;
    sample.deltaX = sample.deltaY = 1;
    evaluation.Advance(sample);
    assert(evaluation.Frame().actions[0].value[0] == -9 && evaluation.Frame().actions[0].value[1] == -4);
    definition->actions[0].modifiers = {{InputModifierKind::DeadZone, {.2f, 1}}};
    evaluation.Configure({definition});
    sample.deltaX = .6f;
    sample.deltaY = 0;
    evaluation.Advance(sample);
    assert(std::abs(evaluation.Frame().actions[0].value[0] - .5f) < .0001f);
    // Chordは単にキーが保持されているだけでなく、参照ActionのTrigger完了を要求する。
    auto chordDefinition = std::make_shared<EnhancedInputDefinition>(*map->enhanced);
    const auto findAction = [&](const char* name) -> InputActionAsset& {
        return *std::ranges::find(chordDefinition->actions, std::string(name), &InputActionAsset::name);
    };
    findAction("Jump").trigger = {InputTriggerKind::Hold, .2f, .4f, ""};
    findAction("Attack").trigger = {InputTriggerKind::Chord, .2f, .5f, "Jump"};
    evaluation.Configure({chordDefinition});
    sample = {};
    sample.focused = true;
    sample.deltaSeconds = .2f;
    sample.Key(32, true);
    sample.Key(1, true);
    evaluation.Advance(sample);
    const auto attack = static_cast<size_t>(&findAction("Attack") - chordDefinition->actions.data());
    assert(!(evaluation.EnhancedFrame().events[attack] & NEXUS_INPUT_TRIGGERED));
    sample.ClearTransitions();
    evaluation.Advance(sample);
    assert(evaluation.EnhancedFrame().events[attack] & NEXUS_INPUT_TRIGGERED);
    findAction("Jump").trigger = {InputTriggerKind::Chord, .2f, .5f, "Attack"};
    assert(!InputConfiguration{chordDefinition}.IsValid());
    // UUID参照は共通AssetIdentityの移動へ追従する。
    auto context = InputAssets::LoadContext(assets / "Input/IMC_Gameplay.inputcontext");
    assert(context);
    const auto reference = EnsureAssetIdentity(assets, jumpFile);
    assert(reference);
    context->mappings[0].action = *reference;
    context->mappings[1].action = *reference;
    assert(InputAssets::Save(assets / "Input/IMC_Gameplay.inputcontext", *context));
    assert(RenameAssetWithIdentity(assets, jumpFile, assets / "Input/Renamed.inputaction"));
    assert(InputConfiguration::Load(file, assets));
    // 不正参照・値は元snapshotを交換する前に拒否する。
    auto bad = *context;
    bad.mappings[0].action = "../Outside.inputaction";
    assert(InputAssets::Save(assets / "Input/IMC_Gameplay.inputcontext", bad));
    assert(!level.SetInputConfiguration(file));
    assert(input.ReadActions(actions) == NEXUS_GAME_OK);
    assert(api.close(client) == NEXUS_GAME_OK);
    assert(input.ReadActions(actions) == NEXUS_GAME_INVALID_HANDLE);
    assert(api.close(foreignClient) == NEXUS_GAME_OK);
    std::cout << "PASS: Enhanced Input assets, validation, snapshots, modifiers, context priority/consumption, hold/tap/cancel, UUID rename and ABI\n";
}
