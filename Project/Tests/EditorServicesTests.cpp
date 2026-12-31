#include "Editor/Gui/ContentBrowser/ContentAssetInspector.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Foundation/Logging/Logger.h"
#include "Editor/Services/EditorDocumentService.h"
#include "Editor/Services/SceneEditService.h"
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Gui/Panels/PanelRegistry.h"
#include "Editor/Gui/PropertyDrawerRegistry.h"
#include "Editor/Gui/ReflectedPropertyEditor.h"
#include "Editor/Services/CollisionLayerEditor.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Gui/Widgets/SourceAttachment.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Gui/ViewportTools.h"
#include "Editor/Services/TransformGizmoTransaction.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/ImGuizmo/ImGuizmo.h"
#include "Runtime/Rendering/RenderSceneExtractor.h"
#include "Runtime/Application/DisplaySettings.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/AnimationPlayerComponent.h"
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Model/ModelThumbnail.h"
#include "Graphics/Model/PrimitiveMeshBuilder.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyRendererComponent.h"
#include "Runtime/Scene/Components/SkyAtmosphereComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ExponentialHeightFogComponent.h"

#include "Runtime/Scene/Components/FogComponent.h"
#include "Runtime/Scene/Components/ColliderComponent.h"
#include "Runtime/Scene/Components/ScriptComponent.h"
#include "Editor/Core/EditorWorkspace.h"
#include "Editor/Gui/Panels/OutlinerPanel.h"
#include "Editor/Gui/Panels/DetailsPanel.h"
#include "Editor/Gui/Widgets/InspectorPinState.h"
#include "Editor/Gui/Panels/UtilityPanels.h"
#include "Editor/Gui/Properties/MaterialPage.h"
#include "Editor/Gui/Properties/MaterialSlots.h"
#include "Runtime/Level/LevelSerializer.h"
#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include "Runtime/Scene/Components/HierarchyComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include <cassert>
#include <iostream>
#include <limits>
#include <cstring>
#include <fstream>
#include <sstream>
#include <memory>
#include <crtdbg.h>

using namespace NexusEngine;
namespace {
struct CustomComponent { std::string value = "preserved"; };
struct MoveOnlyComponent { std::unique_ptr<int> value = std::make_unique<int>(7); };
PersistentId Id(Entity entity) { return entity.GetComponent<PersistentIdComponent>()->value; }
struct Fixture {
    EditorSession session;
    TypeRegistry types;
    PropertyEditService properties{types};
    SceneEditService edits{session, properties};
    EditorDocumentService documents{session, properties};
    explicit Fixture(ReflectionRegistration reflection = {}) : session(std::move(reflection)) {
        assert(session.Create());
        RegisterSceneTypes(types);
        properties.Reset(session.GetLevel());
    }
};
void EditableModelNodes() {
    Fixture f;
    auto* level = f.session.GetLevel();
    const auto originalCount = level->GetScene()->GetEntityCount();
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto assets = std::filesystem::temp_directory_path() / ("NexusEditableNodes-" + *uuid);
    std::filesystem::create_directories(assets);
    const auto file = assets / "Room.glb";
    const std::array<float, 9> vertices{-.5f, -.5f, 0, .5f, -.5f, 0, 0, .5f, 0};
    const std::array<uint16_t, 4> indices{0, 1, 2, 0};
    const auto binarySize = static_cast<uint32_t>(sizeof(vertices) + sizeof(indices));
    std::string json = R"({
        "asset":{"version":"2.0"}, "scene":0, "scenes":[{"nodes":[0]}],
        "nodes":[{"name":"Room","children":[1,2],"translation":[1,0,0],"rotation":[0,0.247404,0,0.968912],"scale":[2,1,3]},
                 {"name":"Door","mesh":0,"translation":[1,0,2],"rotation":[0,0.124675,0,0.992198]},
                 {"name":"Wall","mesh":1,"translation":[2,0,2],"rotation":[0,0.124675,0,0.992198]}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0},{"attributes":{"POSITION":0},"indices":1,"material":1}]},{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":1}]}],
        "materials":[{"name":"BlockoutRed","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},{"name":"Trim"}],
        "buffers":[{"byteLength":42}], "bufferViews":[{"buffer":0,"byteLength":36,"target":34962},
          {"buffer":0,"byteOffset":36,"byteLength":6,"target":34963}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-0.5,-0.5,0],"max":[0.5,0.5,0]},
          {"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]
    })";
    while (json.size() % 4 != 0) {
        json.push_back(' ');
    }
    {
        std::ofstream glb(file, std::ios::binary);
        const auto appendWord = [&](uint32_t value) {
            glb.write(reinterpret_cast<const char*>(&value), sizeof(value));
        };
        const auto jsonSize = static_cast<uint32_t>(json.size());
        appendWord(0x46546c67); // glTF header
        appendWord(2);
        appendWord(28 + jsonSize + binarySize);
        appendWord(jsonSize);
        appendWord(0x4e4f534a); // JSON chunk
        glb.write(json.data(), jsonSize);
        appendWord(binarySize);
        appendWord(0x004e4942); // BIN chunk
        glb.write(reinterpret_cast<const char*>(vertices.data()), sizeof(vertices));
        glb.write(reinterpret_cast<const char*>(indices.data()), sizeof(indices));
        assert(glb.good());
    }
    AssetCatalog catalog(assets);
    const auto reference = catalog.StableReference(file);
    assert(reference);
    ModelAssetLibrary library(assets, ModelAssetData{});
    const auto modelAsset = library.Model(*reference);
    assert(modelAsset && (*modelAsset)->nodes.size() == 3);
    ModelAssetData source = **modelAsset;
    auto* model = &source;
    assert(!model->materials.empty() && model->materials.front().name == "BlockoutRed");
    model->animations.emplace_back();
    assert(!f.edits.PlaceModelNodes("Animated", *reference, *model));
    assert(level->GetScene()->GetEntityCount() == originalCount);
    model->animations.clear();
    assert(f.edits.PlaceModelNodes("GLB Room", *reference, *model, {10, 0, 0}));
    const auto group = f.session.GetSelection();
    assert(level->GetScene()->GetEntityCount() == originalCount + 4);
    const auto findNode = [&](uint32_t index) {
        PersistentId found{};
        level->GetScene()->ForEach<PrimitiveRenderComponent>([&](Entity entity, const auto& render) {
            if (render.meshAsset == *reference && render.nodeIndex == index) {
                found = Id(entity);
            }
        });
        return found;
    };
    const auto door = findNode(1), wall = findNode(2);
    assert(door.IsValid() && wall.IsValid() && door != wall);
    assert(f.properties.Undo());
    assert(!level->FindEntity(group).IsAlive() && !level->FindEntity(door).IsAlive());
    assert(f.properties.Redo());
    assert(level->FindEntity(group).IsAlive() && level->FindEntity(door).IsAlive());
    ModelInstance bind;
    assert(bind.Initialize(*model));
    RenderScene frame;
    const auto world = [&](uint32_t index) {
        assert(level->Update(0));
        assert(RenderSceneExtractor{}.ExtractInto(*level->GetScene(), 1, frame, false));
        for (const auto& item : frame.primitives) {
            if (item.meshAsset == *reference && item.nodeIndex == index) {
                return Multiply(bind.GetNodeWorldTransforms()[index], item.worldMatrix);
            }
        }
        assert(false);
        return Matrix4x4{};
    };
    const auto equal = [](const Matrix4x4& left, const Matrix4x4& right) {
        for (size_t row = 0; row < 4; ++row) {
            for (size_t column = 0; column < 4; ++column) {
                assert(std::abs(left.At(row, column) - right.At(row, column)) < .0001f);
            }
        }
    };
    const auto doorBefore = world(1), wallBefore = world(2);
    equal(doorBefore, Multiply(bind.GetNodeWorldTransforms()[1], MakeTranslationMatrix({10, 0, 0})));
    equal(wallBefore, Multiply(bind.GetNodeWorldTransforms()[2], MakeTranslationMatrix({10, 0, 0})));
    f.session.Select(door);
    ViewportTools tools(f.session, f.properties);
    assert(tools.GetSelectionPivot());
    equal(*tools.GetSelectionPivot(), level->FindEntity(door).GetComponent<TransformComponent>()->worldMatrix);
    tools.SetModel(*model, bind);
    const auto pickMeshCenter = [&](const Matrix4x4& matrix) {
        // Point the orthographic ray at the triangle centroid in world space.
        const Vector3 center{matrix.At(3, 0) - matrix.At(1, 0) / 6,
            matrix.At(3, 1) - matrix.At(1, 1) / 6, matrix.At(3, 2) - matrix.At(1, 2) / 6};
        tools.Prepare(frame, 1);
        frame.camera = RenderCamera{};
        frame.camera->viewProjectionMatrix = MakeTranslationMatrix({-center.x, -center.y, .5f - center.z});
        return tools.HitTest(.5f, .5f);
    };
    assert(pickMeshCenter(doorBefore) == door);
    assert(pickMeshCenter(wallBefore) == wall);
    level->FindEntity(door).GetComponent<TransformComponent>()->translation.x += 3;
    const auto doorAfter = world(1);
    equal(doorAfter, Multiply(doorBefore, MakeTranslationMatrix({3, 0, 0})));
    equal(world(2), wallBefore);
    assert(pickMeshCenter(doorAfter) == door);
    assert(pickMeshCenter(wallBefore) == wall);
    std::stringstream archive;
    assert(LevelSerializer::Save(archive, *level));
    assert(archive.str().starts_with("NEXUS_LEVEL 20\n"));
    Level reloaded;
    assert(LevelSerializer::Load(archive, reloaded));
    const auto* persisted = reloaded.FindEntity(door).GetComponent<PrimitiveRenderComponent>();
    const auto* original = level->FindEntity(door).GetComponent<PrimitiveRenderComponent>();
    assert(persisted && persisted->useModelNodePivot && persisted->nodeIndex == 1);
    assert(original && persisted->nodePivotOffset == original->nodePivotOffset);
    auto rootRender = level->FindEntity(group).AddComponent<PrimitiveRenderComponent>();
    rootRender->shape = PrimitiveShape::Cube;
    auto outside = level->CreateEntity("Outside");
    outside.AddComponent<PrimitiveRenderComponent>()->shape = PrimitiveShape::Sphere;
    auto collision = level->CreateEntity("Collider only");
    collision.AddComponent<HierarchyComponent>()->parent = level->FindEntity(group).GetId();
    collision.AddComponent<ColliderComponent>()->halfExtent = {4, 2, 3};
    ContentBrowserServices browser;
    browser.AddRoot("Content", "Project Content", "content", catalog);
    const auto material = browser.CreateMaterial(assets, "Bulk", "Blockout");
    assert(material);
    const auto base = browser.Reference(*material);
    assert(base);
    const auto instance = browser.CreateMaterial(assets, "BulkInstance", {}, base->reference);
    assert(instance);
    const auto variant = browser.Reference(*instance);
    assert(variant);
    const std::array roots{group, door}; // Overlapping roots still edit each mesh once.
    assert(!f.edits.AssignHierarchyMaterial(roots, assets, {}, "Missing.nxmat"));
    const auto changed = f.edits.AssignHierarchyMaterial(roots, assets, {}, variant->reference);
    assert(changed && *changed == 3);
    const auto render = [&](PersistentId id) {
        return level->FindEntity(id).GetComponent<PrimitiveRenderComponent>();
    };
    assert(render(group)->materialAsset == variant->reference && render(group)->submeshMaterials.empty());
    assert(render(door)->materialAsset == variant->reference && !render(door)->submeshMaterials.empty());
    for (const auto& binding : render(door)->submeshMaterials) assert(binding.second == variant->reference);
    assert(render(wall)->materialAsset == variant->reference && render(wall)->submeshMaterials.empty());
    assert(render(wall)->materialSlotName == "Trim");
    assert(outside.GetComponent<PrimitiveRenderComponent>()->materialAsset.empty());
    assert(!collision.HasComponent<PrimitiveRenderComponent>());
    assert(collision.GetComponent<ColliderComponent>()->halfExtent[0] == 4);
    const auto unchanged = f.edits.AssignHierarchyMaterial(roots, assets, {}, variant->reference);
    assert(unchanged && *unchanged == 0);
    assert(f.properties.Undo());
    for (auto id : {group, door, wall}) {
        assert(render(id)->materialAsset.empty() && render(id)->submeshMaterials.empty() && render(id)->materialSlotName.empty());
    }
    assert(f.properties.Redo());
    assert(render(wall)->materialAsset == variant->reference && render(wall)->materialSlotName == "Trim");
    auto* wallRenderer = render(wall);
    wallRenderer->meshAsset = "Missing.glb";
    assert(!f.edits.AssignHierarchyMaterial(roots, assets, {}, base->reference));
    assert(render(group)->materialAsset == variant->reference && render(door)->materialAsset == variant->reference);
    std::cout << "PASS: batch material/instance assignment, non-render isolation, imported slots, one Undo and atomic rejection.\n";
    std::filesystem::remove_all(assets);
    std::cout << "PASS: GLB import, editable node placement and picking, pivot, sibling isolation, Undo/Redo and level round trip.\n";
}
void PrefabEditorTransactions() {
    static int registrationsBeforeReloadFailure = -1;
    ReflectionRegistration reflection;
    reflection.components = [](ComponentReflection& registry) {
        if (registrationsBeforeReloadFailure == 0) {
            throw std::runtime_error("Injected Prefab reload failure.");
        }
        if (registrationsBeforeReloadFailure > 0) {
            --registrationsBeforeReloadFailure;
        }
        RegisterGeneratedComponents(registry);
    };
    Fixture fixture(reflection);
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto project = std::filesystem::temp_directory_path() / ("NexusPrefabEditor-" + *uuid);
    const auto assets = project / "Assets";
    std::filesystem::create_directories(assets);
    assert(fixture.session.SetResourceRoot(project));
    assert(fixture.edits.Create("Entity", "Root"));
    const auto root = fixture.session.GetSelection();
    assert(fixture.edits.Create("Entity", "Child"));
    const auto child = fixture.session.GetSelection();
    assert(fixture.edits.Reparent(child, root));
    const auto folder = assets / "Prefabs";
    std::filesystem::create_directories(folder);
    assert(fixture.edits.CreatePrefab(assets, folder, root));
    const auto file = folder / "Prefab1.nxprefab";
    const std::array ids{ReadAssetIdentity(assets, file)};
    assert(!ids.front().empty());
    auto* level = fixture.session.GetLevel();
    assert(level->FindEntity(root).HasComponent<PrefabInstanceComponent>());
    assert(fixture.properties.Undo());
    assert(!level->FindEntity(root).HasComponent<PrefabInstanceComponent>());
    assert(fixture.properties.Redo());
    assert(fixture.edits.PlacePrefabs(ids));
    assert(level->GetScene()->GetEntityCount() == 4);
    assert(fixture.properties.Undo());
    assert(level->GetScene()->GetEntityCount() == 2);
    assert(fixture.properties.Redo());
    const auto placed = fixture.session.GetSelection();
    assert(fixture.edits.UnpackPrefab(placed));
    assert(!level->FindEntity(placed).HasComponent<PrefabInstanceComponent>());
    assert(fixture.properties.Undo());
    assert(level->FindEntity(placed).HasComponent<PrefabInstanceComponent>());

    // 元アセットの読込・マージ・保存用コピー・書き出しには成功し、保存予定データの再読込で失敗させる。
    const auto readAsset = [&] {
        std::ifstream input(NativeFilePath(file), std::ios::binary);
        assert(input);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const auto assetBefore = readAsset();
    const auto revisionBefore = fixture.properties.History().Revision();
    level->FindEntity(placed).GetComponent<NameComponent>()->name = "Applied name";
    registrationsBeforeReloadFailure = 4;
    const auto applyFailure = fixture.edits.UpdatePrefab(assets, placed, PrefabSerializer::Update::Apply);
    registrationsBeforeReloadFailure = -1;
    assert(!applyFailure);
    assert(applyFailure.error().GetMessageText() == "Component registration failed: Injected Prefab reload failure.");
    assert(readAsset() == assetBefore);
    assert(fixture.properties.History().Revision() == revisionBefore);
    assert(fixture.session.GetSelection() == placed);
    assert(level->GetScene()->GetEntityCount() == 4);
    assert(level->FindEntity(placed).GetComponent<NameComponent>()->name == "Applied name");
    assert(level->FindEntity(root).GetComponent<NameComponent>()->name == "Root");

    assert(fixture.edits.UpdatePrefab(assets, placed, PrefabSerializer::Update::Apply));
    Level applied;
    assert(PrefabSerializer::Load(file, applied));
    assert(applied.FindEntity(root).GetComponent<NameComponent>()->name == "Applied name");
    assert(level->FindEntity(root).GetComponent<NameComponent>()->name == "Applied name");
    assert(fixture.properties.Undo());
    assert(PrefabSerializer::Load(file, applied));
    assert(applied.FindEntity(root).GetComponent<NameComponent>()->name == "Root");
    assert(level->FindEntity(root).GetComponent<NameComponent>()->name == "Root");
    assert(fixture.properties.Redo());
    assert(PrefabSerializer::Load(file, applied));
    assert(applied.FindEntity(root).GetComponent<NameComponent>()->name == "Applied name");

    assert(fixture.edits.CreatePrefabVariant(assets, file));
    const auto variantFile = folder / "Prefab1 Variant.nxprefab";
    assert(std::filesystem::exists(variantFile));
    assert(fixture.documents.Save(project / "Main.level"));
    fixture.documents.Request(EditorDocumentService::Action::Open, file);
    assert(fixture.session.IsEditingPrefab() && !fixture.session.StartPlay());
    assert(fixture.session.GetLevel()->GetScene()->GetEntityCount() == 2);
    assert(!fixture.edits.PlacePrefabs(ids));
    assert(fixture.edits.Create("Entity", "New Root"));
    assert(!fixture.documents.Save());
    assert(fixture.properties.Undo());
    assert(fixture.documents.Save());
    fixture.documents.Request(EditorDocumentService::Action::Open, project / "Main.level");
    assert(!fixture.session.IsEditingPrefab());
    assert(fixture.session.GetLevel()->GetScene()->GetEntityCount() == 4);
    std::filesystem::remove_all(project);
}

void PrefabThumbnailComposition() {
    const auto cube = PrimitiveMeshBuilder::Build(PrimitiveShape::Cube);
    assert(cube);
    const ModelThumbnailPart parts[] = {
        {&*cube, -1, MakeTranslationMatrix({-3, 0, 0}), {1, 0, 0, 1}},
        {&*cube, -1, MakeTranslationMatrix({3, 0, 0}), {0, 1, 0, 1}},
    };
    const auto preview = CreateModelThumbnail(parts);
    assert(preview && preview->width == 160 && preview->height == 160);
    bool red = false, green = false;
    for (size_t offset = 0; offset < preview->rgbaPixels.size(); offset += 4) {
        const auto* pixel = preview->rgbaPixels.data() + offset;
        // PBR近似の無彩色Fresnelを許し、複数部材が実際に識別できることを維持する。
        red = red || (pixel[0] > 43 && pixel[0] > pixel[1] * 2 && pixel[0] > pixel[2] * 2);
        green = green || (pixel[1] > 43 && pixel[1] > pixel[0] * 2 && pixel[1] > pixel[2] * 2);
    }
    assert(red && green);
}

void RuntimePropertyEditing() {
    Fixture fixture;
    assert(fixture.edits.Create("Sky"));
    const auto id = fixture.session.GetSelection();
    const PropertyHandle name{id, "Name", "name"};
    const PropertyHandle intensity{id, "SkyRenderer", "intensity"};
    const auto original = fixture.properties.Read(name);
    fixture.properties.MarkSaved();
    assert(fixture.session.StartPlay());
    auto* level = fixture.session.GetPlayLevel();
    PropertyEditService runtime(fixture.types);
    runtime.BindRuntime(level, fixture.properties, true);
    assert(runtime.Preview(name, std::string("First")));
    assert(runtime.Preview(name, std::string("Second")));
    assert(runtime.RuntimeChanges().size() == 1);
    assert(fixture.properties.Read(name) == original);
    assert(!fixture.properties.IsDirty());

    fixture.session.TogglePause();
    assert(fixture.session.IsPaused());
    assert(runtime.Preview(intensity, 0.75f));
    // 通常のゲーム更新が同じ値を上書きしても、採用されるのは最後のユーザー入力だけ。
    level->FindEntity(id).GetComponent<SkyRendererComponent>()->intensity = 0.25f;
    assert(!runtime.Preview(intensity, -1.0f));
    assert(runtime.RuntimeChanges().size() == 2);
    assert(runtime.ResetRuntimeChange(name));
    assert(runtime.RuntimeChanges().size() == 1);
    assert(runtime.Preview(name, std::string("Final")));
    const auto spawned = level->CreateEntity("Spawned during Play");
    const PropertyHandle spawnedName{Id(spawned), "Name", "name"};
    assert(runtime.Preview(spawnedName, std::string("Runtime only")));
    const auto* transient = runtime.FindRuntimeChange(spawnedName);
    assert(transient && runtime.RuntimeApplyBlock(*transient));
    assert(runtime.ApplyRuntimeChanges());
    fixture.session.StopPlay();
    runtime.ClearRuntimeChanges();

    assert(!fixture.session.GetLevel()->FindEntity(spawnedName.entity).IsAlive());
    assert(fixture.properties.IsDirty());
    assert(fixture.properties.Read(name) == std::optional<PropertyValue>{std::string("Final")});
    assert(fixture.properties.Read(intensity) == std::optional<PropertyValue>{0.75f});
    assert(fixture.properties.Undo());
    assert(fixture.properties.Read(name) == original);
    assert(fixture.properties.Read(intensity) == std::optional<PropertyValue>{1.0f});
    assert(!fixture.properties.IsDirty());
    assert(fixture.properties.Redo());
    assert(fixture.properties.Read(intensity) == std::optional<PropertyValue>{0.75f});
    std::cout << "PASS: Play and Pause property isolation, reset, last accepted value and grouped Undo/Redo.\n";
}
void SkyEntityEditing() {
    Fixture f;
    assert(f.edits.Create("Sky"));
    const auto id = f.session.GetSelection();
    assert(f.session.GetLevel()->FindEntity(id).HasComponent<SkyRendererComponent>());
    assert(f.properties.Undo());
    assert(!f.session.GetLevel()->FindEntity(id).IsAlive());
    assert(f.properties.Redo());
    const PropertyHandle intensity{id, "SkyRenderer", "intensity"};
    assert(f.properties.Preview(intensity, 0.4f)); f.properties.Commit();
    assert(!f.properties.Preview(intensity, -1.0f));
    assert(f.properties.Undo());
    assert(std::get<float>(*f.properties.Read(intensity)) == 1);
    assert(f.properties.Redo());
    assert(f.edits.Create("Sky"));
    const auto second = f.session.GetSelection();
    const PropertyHandle enabled{second, "SkyRenderer", "enabled"};
    assert(!std::get<bool>(*f.properties.Read(enabled)));
    assert(!f.properties.Preview(enabled, true));
    const auto path = std::filesystem::path("Generated/EditorTests/Sky.level");
    std::filesystem::create_directories(path.parent_path());
    assert(f.documents.Save(path));
    assert(f.session.StartPlay());
    assert(f.session.GetPreviewLevel()->FindEntity(id).GetComponent<SkyRendererComponent>()->intensity == 0.4f);
    f.session.StopPlay();
    assert(f.session.Open(path)); f.properties.Reset(f.session.GetLevel());
    assert(f.session.GetLevel()->FindEntity(id).GetComponent<SkyRendererComponent>()->intensity == 0.4f);
    f.session.Select(id);
    assert(f.edits.DeleteSelection());
    RenderScene scene;
    assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetLevel()->GetScene(), 1, scene));
    assert(!scene.skyIntensity);
    assert(f.properties.Undo());
    assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetLevel()->GetScene(), 1, scene));
    assert(scene.skyIntensity == 1.0f && scene.atmosphere.enabled);
    std::cout << "PASS: sky entity creation, properties, uniqueness, save/load, PIE, deletion and undo.\n";
}
void FixedAtmosphereEditing() {
    Fixture f; assert(f.edits.Create("Sky"));
    const auto id = f.session.GetSelection();
    assert(f.session.GetSelectedEntity().HasComponent<SkyAtmosphereComponent>());
    assert(f.session.GetSelectedEntity().HasComponent<SkyLightComponent>());
    assert(f.session.GetSelectedEntity().HasComponent<ExponentialHeightFogComponent>());
    const PropertyHandle time{id, "SkyAtmosphere", "timeOfDay"};
    assert(f.properties.Preview(time, 17.5f)); f.properties.Commit();
    assert(!f.properties.Preview(time, 25.0f));
    assert(f.properties.Undo()); assert(std::get<float>(*f.properties.Read(time)) == 12);
    assert(f.properties.Redo());
    assert(f.session.StartPlay()); assert(f.session.UpdatePreview(120));
    assert(f.session.GetPlayLevel()->FindEntity(id).GetComponent<SkyAtmosphereComponent>()->timeOfDay == 17.5f);
    f.session.StopPlay();
    auto* fog = f.types.Find("ExponentialHeightFog"); assert(fog);
    assert(f.edits.Create("Entity")); assert(!f.edits.AddComponent(*fog));
}
void AnimationPlayerEditing() {
    Fixture f;
    RegisterGeneratedInspectorTypes(f.types);
    assert(f.edits.Create("Model")); const auto id = f.session.GetSelection();
    const auto* type = f.types.Find("AnimationPlayer"); assert(type && type->properties.size() == 13);
    assert(f.edits.AddComponent(*type));
    assert(f.properties.Undo());
    assert(!f.session.GetSelectedEntity().HasComponent<AnimationPlayerComponent>());
    assert(f.properties.Redo());
    const PropertyHandle speed{id, "AnimationPlayer", "playbackSpeed"};
    assert(f.properties.Preview(speed, 2.0f)); f.properties.Commit();
    assert(!f.properties.Preview(speed, -1.0f));
    assert(f.properties.Undo()); assert(std::get<float>(*f.properties.Read(speed)) == 1);
    assert(f.properties.Redo());
    assert(f.session.UpdatePreview(1));
    assert(f.session.GetSelectedEntity().GetComponent<AnimationPlayerComponent>()->time == 0);
    assert(f.session.StartPlay()); assert(f.session.UpdatePreview(.25f));
    auto* playing = f.session.GetPlayLevel()->FindEntity(id).GetComponent<AnimationPlayerComponent>();
    assert(playing && playing->time == .5f);
    f.session.TogglePause(); assert(f.session.UpdatePreview(1)); assert(playing->time == .5f);
    f.session.StopPlay();
    assert(f.session.GetSelectedEntity().GetComponent<AnimationPlayerComponent>()->time == 0);
}
void FogComponentEditing() {
    Fixture f;
    assert(f.edits.Create("Entity", "Fog"));
    const auto id = f.session.GetSelection();
    const auto* type = f.types.Find("Fog"); assert(type && type->add);
    assert(f.edits.AddComponent(*type));
    assert(f.session.GetLevel()->FindEntity(id).HasComponent<FogComponent>());
    assert(f.properties.Undo());
    assert(!f.session.GetLevel()->FindEntity(id).HasComponent<FogComponent>());
    assert(f.properties.Redo());
    const PropertyHandle start{id, "Fog", "startDistance"};
    assert(f.properties.Preview(start, 4.0f)); f.properties.Commit();
    assert(!f.properties.Preview(start, 40.0f));
    assert(f.properties.Undo()); assert(std::get<float>(*f.properties.Read(start)) == 8);
    assert(f.properties.Redo());
    const PropertyHandle color{id, "Fog", "color"};
    assert(f.properties.Preview(color, std::array<float,4>{.5f,.5f,.5f,1})); f.properties.Commit();
    assert(std::abs(f.session.GetLevel()->FindEntity(id).GetComponent<FogComponent>()->color[0] - .214041f) < 1e-5f);
    assert(f.edits.Create("Entity", "Second Fog"));
    assert(f.edits.AddComponent(*type));
    const PropertyHandle enabled{f.session.GetSelection(), "Fog", "enabled"};
    assert(!std::get<bool>(*f.properties.Read(enabled)));
    assert(!f.properties.Preview(enabled, true));
    RenderScene frame; RenderSceneExtractor extractor;
    assert(extractor.ExtractInto(*f.session.GetLevel()->GetScene(), 1, frame));
    assert(frame.fog.enabled && frame.fog.startDistance == 4);
}
void ComponentAndAssetEditing() {
    Fixture f;
    auto a = f.session.GetLevel()->CreateEntity("A"), b = f.session.GetLevel()->CreateEntity("B");
    const auto first=Id(a), second=Id(b);
    f.session.Selection().Replace(std::vector<PersistentId>{first,second});
    const auto* primitive=f.types.Find("PrimitiveRender");
    assert(primitive && primitive->add && f.edits.AddComponent(*primitive));
    assert(f.session.GetLevel()->FindEntity(first).HasComponent<PrimitiveRenderComponent>());
    assert(f.session.GetLevel()->FindEntity(second).HasComponent<PrimitiveRenderComponent>());
    assert(!f.edits.AddComponent(*primitive));
    assert(f.properties.Undo());
    assert(!f.session.GetLevel()->FindEntity(first).HasComponent<PrimitiveRenderComponent>());
    assert(f.properties.Redo());
    assert(f.edits.AddComponent(*f.types.Find("Camera")));
    assert(f.edits.AddComponent(*f.types.Find("DirectionalLight")));
    assert(f.session.GetLevel()->Update(0));
    assert(RenderSceneExtractor{}.Extract(*f.session.GetLevel()->GetScene(),1));
    assert(f.session.StartPlay()); assert(!f.edits.AddComponent(*primitive)); f.session.StopPlay();
    const std::vector<PropertyHandle> handles{{first,"PrimitiveRender","meshAsset"},{first,"PrimitiveRender","nodeIndex"},
        {first,"PrimitiveRender","baseColorTexture"}};
    const std::vector<PropertyValue> values{std::string("Models/テスト mesh.obj"),-1,std::string("Textures/test image.bmp")};
    assert(f.properties.PreviewValues(handles,values)); f.properties.Commit();
    const auto folder=std::filesystem::path("Generated/EditorTests/Asset Editing");
    std::filesystem::create_directories(folder);
    const auto file=folder/"Level.json";
    assert(f.documents.Save(file));
    assert(f.properties.Undo());
    assert(std::get<std::string>(*f.properties.Read(handles[0])).empty());
    assert(f.properties.Redo());
    assert(f.session.Open(file));
    const auto* saved=f.session.GetLevel()->FindEntity(first).GetComponent<PrimitiveRenderComponent>();
    assert(saved && saved->meshAsset==std::get<std::string>(values[0]) && saved->baseColorTexture==std::get<std::string>(values[2]));

    const auto mesh=folder/"triangle.obj";
    { std::ofstream output(mesh); output << "v -1 -1 0\nv 0 1 0\nv 1 -1 0\nf 1 2 3\n"; }
    ModelAssetData empty;
    ModelAssetLibrary library(folder,empty);
    assert(!library.Reference(folder/"../outside.obj"));
    auto reference=library.Reference(std::filesystem::absolute(mesh)); assert(reference && *reference=="triangle.obj");
    auto model=library.Model(*reference); assert(model && !(*model)->meshes.empty());
    auto range=library.Resolve(*reference,""); assert(range && range->end>range->begin);
    const auto revision=library.Revision();
    auto again=library.Resolve(*reference,""); assert(again && again->begin==range->begin && library.Revision()==revision);
    ModelInstance pose; assert(pose.Initialize(library.Snapshot()));
    assert(!library.Resolve(*reference,"missing.bmp")); assert(library.Revision()==revision);
    auto image=CreateModelThumbnail(**model); assert(image && image->rgbaPixels.size()==160*160*4);
    bool colored=false;
    for(size_t pixel=0;pixel<160*160;++pixel) colored |= image->rgbaPixels[pixel*4]>43;
    assert(colored);
    std::vector<uint8_t> bitmap(70);
    bitmap[0]='B'; bitmap[1]='M'; bitmap[2]=70; bitmap[10]=54; bitmap[14]=40;
    bitmap[18]=2; bitmap[22]=2; bitmap[26]=1; bitmap[28]=24; bitmap[34]=16;
    bitmap[56]=255; bitmap[59]=255; bitmap[64]=255; bitmap[67]=255;
    const auto texture=folder/"red.bmp";
    { std::ofstream output(texture,std::ios::binary); output.write(reinterpret_cast<const char*>(bitmap.data()),static_cast<std::streamsize>(bitmap.size())); }
    auto textured=library.Resolve(*reference,"red.bmp"); assert(textured && textured->begin>=range->end);
    assert(textured->materialBegin == range->materialBegin + (*model)->materials.size());
    assert(library.Snapshot().materials.back().baseColorImageData==bitmap);
    pose.Shutdown(); assert(pose.Initialize(library.Snapshot()));
    auto bytes=library.Texture("red.bmp"); assert(bytes);
    auto decoded=WicImageDecoder{}.Decode(**bytes); assert(decoded && decoded->width==2);
    auto texturePreview=CreateImageThumbnail(*decoded); assert(texturePreview.width==160);
    std::filesystem::remove(texture);
    std::filesystem::remove(mesh); std::filesystem::remove(file);
}
void AssetDropInteraction() {
    const auto folder=std::filesystem::absolute("Generated/EditorTests/Drop");
    std::filesystem::create_directories(folder);
    const auto mesh=folder/"triangle.obj";
    { std::ofstream output(mesh); output << "v -1 -1 0\nv 0 1 0\nv 1 -1 0\nf 1 2 3\n"; }
    ModelAssetLibrary library(folder,{});
    AssetPropertyWidget widget;
    widget.Configure(folder,[&](const auto& path,bool texture) -> Result<std::string> {
        auto reference=library.Reference(path); if(!reference) return std::unexpected(reference.error());
        if(texture) { auto image=library.Texture(*reference); if(!image) return std::unexpected(image.error()); }
        else { auto model=library.Model(*reference); if(!model) return std::unexpected(model.error()); }
        return reference;
    },{},{});
    ImGui::CreateContext();
    auto& io=ImGui::GetIO(); io.DisplaySize={640,480}; io.DeltaTime=1.0f/60;
    io.IniFilename=nullptr;
    unsigned char* fontPixels; int width,height;
    io.Fonts->GetTexDataAsRGBA32(&fontPixels,&width,&height); io.Fonts->SetTexID(1);
    LocalizationService text;
    PropertyValue value=std::string{};
    PropertyDescriptor descriptor{"mesh","property.mesh",PropertyKind::MeshAsset,{},{},{}};
    UI::ItemOptions options; options.id=UI::ItemId::FromString("mesh"); options.label="Mesh";
    const auto path=AssetCatalog::Utf8(mesh);
    ImVec2 target{100,100}; bool delivered=false;
    const auto frame=[&](bool source,bool down) {
        io.AddMousePosEvent(target.x,target.y); io.AddMouseButtonEvent(0,down);
        ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({400,300});
        ImGui::Begin("Drop test",nullptr,ImGuiWindowFlags_NoSavedSettings);
        const auto cursor=ImGui::GetCursorScreenPos();
        target={cursor.x+60,cursor.y+ImGui::GetTextLineHeightWithSpacing()+ImGui::GetFrameHeight()*.5f};
        if(source && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            ImGui::SetDragDropPayload("NEXUS_ASSET_PATH",path.c_str(),path.size()+1);
            ImGui::TextUnformatted("triangle.obj"); ImGui::EndDragDropSource();
        }
        const auto result=widget.Draw(options,value,descriptor,text,"",-1);
        delivered |= result.Changed() && result.EditFinished();
        ImGui::End(); ImGui::Render();
    };
    frame(false,false); frame(true,true); frame(true,true); frame(true,false);
    assert(delivered && std::get<std::string>(value)=="triangle.obj");
    // 同じPayloadをTexture欄へ落としても、型検証が元の値を保つ。
    descriptor.kind=PropertyKind::TextureAsset; value=std::string("unchanged.png"); delivered=false;
    frame(false,false); frame(true,true); frame(true,true); frame(true,false);
    assert(!delivered && std::get<std::string>(value)=="unchanged.png");
    ImGui::DestroyContext(); std::filesystem::remove(mesh);
}
void GizmoWorldTransactions() {
    Fixture f;
    auto* level=f.session.GetLevel();
    auto parent=level->CreateEntity("Parent"), child=level->CreateEntity("Child"), other=level->CreateEntity("Other");
    const auto parentId=Id(parent), childId=Id(child), otherId=Id(other);
    parent.GetComponent<TransformComponent>()->translation={3,1,0};
    parent.GetComponent<TransformComponent>()->rotation=Quaternion::FromEulerRadians({0,0,.7f});
    parent.GetComponent<TransformComponent>()->scale={2,2,2};
    child.GetComponent<TransformComponent>()->translation={1,0,0};
    assert(f.edits.Reparent(childId,parentId));
    assert(level->Update(0));
    f.session.Selection().Replace(std::vector<PersistentId>{childId,otherId});
    TransformGizmoTransaction gizmo(f.session,f.properties);
    const auto pivot=level->FindEntity(childId).GetComponent<TransformComponent>()->worldMatrix;
    const auto originalWorld=pivot;
    assert(gizmo.Begin(pivot,true));
    assert(gizmo.Preview(Multiply(pivot,MakeTranslationMatrix({1,2,3}))));
    assert(gizmo.Preview(Multiply(pivot,MakeTranslationMatrix({2,3,4}))));
    gizmo.Commit(); assert(!gizmo.IsActive()); assert(level->Update(0));
    auto moved=level->FindEntity(childId).GetComponent<TransformComponent>()->worldMatrix;
    for(size_t axis=0;axis<3;++axis) assert(std::abs(moved.At(3,axis)-originalWorld.At(3,axis)-static_cast<float>(axis+2))<1e-4f);
    assert(f.properties.Undo()); assert(level->Update(0));
    assert(std::abs(level->FindEntity(otherId).GetComponent<TransformComponent>()->translation.x)<1e-5f);
    assert(f.properties.Redo()); assert(f.properties.Undo()); assert(level->Update(0));

    // 選択親と選択子を同時に移動しても、子のLocal値に差分を重ねない。
    f.session.Selection().Replace(std::vector<PersistentId>{parentId,childId});
    const auto parentPivot=level->FindEntity(parentId).GetComponent<TransformComponent>()->worldMatrix;
    assert(gizmo.Begin(parentPivot,true));
    assert(gizmo.Preview(Multiply(parentPivot,MakeTranslationMatrix({4,0,0}))));
    assert(std::abs(level->FindEntity(childId).GetComponent<TransformComponent>()->translation.x-1)<1e-4f);
    gizmo.Cancel(); assert(level->Update(0));
    assert(std::abs(level->FindEntity(parentId).GetComponent<TransformComponent>()->translation.x-3)<1e-4f);

    f.session.Select(otherId); auto* transform=level->FindEntity(otherId).GetComponent<TransformComponent>();
    transform->translation={2,0,0}; assert(level->Update(0));
    auto start=transform->worldMatrix;
    assert(gizmo.Begin(start,false));
    assert(gizmo.Preview(Multiply(start,MakeAffineMatrix(Vector3::One(),Quaternion::FromEulerRadians({0,0,.4f}),{}))));
    gizmo.Commit(); assert(f.properties.Undo()); assert(level->Update(0));
    start=transform->worldMatrix;
    assert(gizmo.Begin(start,false));
    assert(gizmo.Preview(Multiply(start,MakeScaleMatrix({1.5f,2,1})))); gizmo.Cancel();
    Matrix4x4 shear=start; shear.At(0,1)=.25f;
    assert(gizmo.Begin(start,false)); assert(!gizmo.Preview(shear)); gizmo.Cancel();
    transform->scale={-1,2,3}; assert(level->Update(0)); start=transform->worldMatrix;
    assert(gizmo.Begin(start,true)); assert(gizmo.Preview(Multiply(start,MakeTranslationMatrix({1,0,0}))));
    assert(transform->scale.x==-1 && transform->scale.y==2); gizmo.Cancel();
}
void ImGuizmoInteraction() {
    Fixture f;
    auto entity=f.session.GetLevel()->CreateEntity("Gizmo"); const auto id=Id(entity);
    entity.GetComponent<TransformComponent>()->translation={0,0,4};
    f.session.Select(id);
    ViewportTools tools(f.session,f.properties);
    ImGui::CreateContext();
    auto& io=ImGui::GetIO(); io.DisplaySize={640,480}; io.DeltaTime=1.0f/60; io.IniFilename=nullptr;
    unsigned char* pixels; int w,h; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h); io.Fonts->SetTexID(1);
    RenderScene scene; scene.camera=RenderCamera{};
    const auto frame=[&](float x,bool down) {
        assert(f.session.GetLevel()->Update(0)); tools.Prepare(scene,4.0f/3);
        io.AddMousePosEvent(x,250); io.AddMouseButtonEvent(0,down);
        ImGui::NewFrame(); ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext()); ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({640,480});
        ImGui::Begin("Viewport test",nullptr,ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetCursorScreenPos({100,100}); ImGui::Dummy({400,300});
        tools.DrawOverlay(100,100,400,300);
        ImGui::End(); ImGui::Render();
    };
    frame(330,false); frame(330,false); frame(330,true);
    assert(tools.IsManipulating());
    frame(350,true); frame(370,true);
    assert(entity.GetComponent<TransformComponent>()->translation.x>0);
    frame(370,false); assert(!tools.IsManipulating());
    assert(f.properties.Undo()); assert(std::abs(entity.GetComponent<TransformComponent>()->translation.x)<1e-5f);
    assert(!f.properties.CanUndo());
    ImGui::DestroyContext();
}
void OffsetMeshGizmoInteraction() {
    Fixture f;
    auto* level=f.session.GetLevel();
    auto entity=level->CreateEntity("Offset mesh"), background=level->CreateEntity("Behind handles");
    const auto id=Id(entity), backgroundId=Id(background);
    assert(entity.AddComponent<PrimitiveRenderComponent>());
    assert(background.AddComponent<PrimitiveRenderComponent>());
    entity.GetComponent<PrimitiveRenderComponent>()->meshAsset = kStartupModelAssetReference;
    background.GetComponent<PrimitiveRenderComponent>()->meshAsset = kStartupModelAssetReference;
    entity.GetComponent<TransformComponent>()->translation={-3,0,4};
    background.GetComponent<TransformComponent>()->translation={-300,0,8};
    background.GetComponent<TransformComponent>()->scale={100,100,1};
    std::array<ModelVertex,3> vertices{};
    const float positions[3][3]{{1.9f,-.1f,0},{2,.1f,0},{2.1f,-.1f,0}};
    for(size_t i=0;i<3;++i) std::copy(std::begin(positions[i]),std::end(positions[i]),vertices[i].position);
    const std::array<uint16_t,3> indices{0,1,2};
    ModelAssetData model;
    MeshAssetData mesh; mesh.vertexStride=sizeof(ModelVertex);
    const auto* vertexBytes=reinterpret_cast<const uint8_t*>(vertices.data());
    mesh.vertexData.assign(vertexBytes,vertexBytes+sizeof(vertices));
    const auto* indexBytes=reinterpret_cast<const uint8_t*>(indices.data());
    mesh.indexData.assign(indexBytes,indexBytes+sizeof(indices));
    mesh.indexFormat=IndexFormat::UInt16; mesh.submeshes.push_back({0,3,0,0}); model.meshes.push_back(std::move(mesh));
    ModelNodeAssetData node; node.meshIndices={0}; node.localTransform.translation={1,0,0};
    model.nodes.push_back(node);
    ModelInstance pose; assert(pose.Initialize(model));
    f.session.Select(id);
    ViewportTools tools(f.session,f.properties); tools.SetModel(model,pose);
    ImGui::CreateContext();
    auto& io=ImGui::GetIO(); io.DisplaySize={640,480}; io.DeltaTime=1.0f/60; io.IniFilename=nullptr;
    unsigned char* pixels; int w,h; io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h); io.Fonts->SetTexID(1);
    RenderScene scene;
    const auto frame=[&](ImVec2 mouse,bool down,ImGuiKey key=ImGuiKey_None,bool keyDown=false) {
        assert(level->Update(0));
        assert(RenderSceneExtractor{}.ExtractInto(*level->GetScene(),4.0f/3,scene));
        scene.camera=RenderCamera{}; tools.Prepare(scene,4.0f/3);
        io.AddMousePosEvent(mouse.x,mouse.y); io.AddMouseButtonEvent(0,down);
        if(key!=ImGuiKey_None) io.AddKeyEvent(key,keyDown);
        ImGui::NewFrame(); ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext()); ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({640,480}); ImGui::SetNextWindowFocus();
        ImGui::Begin("Offset viewport",nullptr,ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetCursorScreenPos({100,100}); ImGui::Dummy({400,300});
        tools.DrawOverlay(100,100,400,300);
        ImGui::End(); ImGui::Render();
    };
    const ImVec2 outside{110,110};
    const auto setMode=[&](ImGuiKey key) { frame(outside,false,key,true); frame(outside,false,key,false); };
    const auto assertCenter=[&] {
        assert(level->Update(0));
        const auto pivot=tools.GetSelectionPivot(); assert(pivot);
        assert(std::abs(pivot->At(3,0))<1e-4f && std::abs(pivot->At(3,1))<1e-4f && std::abs(pivot->At(3,2)-4)<1e-4f);
    };
    frame(outside,false); frame(outside,false); assertCenter();
    // ギズモの位置には別Entityがあることを先に確認する。
    assert(tools.Pick(.575f,.5f,false)); assert(f.session.GetSelection()==backgroundId); f.session.Select(id);

    // ホバーを挟まず外側から直接click。軸の背後を選択してはいけない。
    frame(outside,false); frame({330,250},true);
    assert(tools.IsManipulating() && f.session.GetSelection()==id);
    assert(!tools.Pick(.575f,.5f,false)); assert(f.session.GetSelection()==id);
    frame({350,250},true); frame({370,250},true); frame({370,250},false);
    assert(entity.GetComponent<TransformComponent>()->translation.x>-3);
    assert(f.properties.Undo()); assert(!f.properties.CanUndo()); assertCenter();

    const auto findHandle=[&](ImGuizmo::MOVETYPE type) {
        std::array<int,18> hovered{};
        for(int y=170;y<=330;y+=4) for(int x=220;x<=380;x+=4) {
            frame({static_cast<float>(x),static_cast<float>(y)},false);
            ++hovered[static_cast<size_t>(ImGuizmo::GetHoveredHandleType())];
            if(ImGuizmo::GetHoveredHandleType()==type) return ImVec2{static_cast<float>(x),static_cast<float>(y)};
        }
        std::cerr << "Missing gizmo handle " << static_cast<int>(type) << "; hovered:";
        for(size_t i=0;i<hovered.size();++i) if(hovered[i]) std::cerr << ' ' << i << '=' << hovered[i];
        std::cerr << '\n';
        assert(false && "Expected ImGuizmo handle was not found"); return ImVec2{};
    };
    setMode(ImGuiKey_E);
    const auto ring=findHandle(ImGuizmo::MT_ROTATE_Z);
    frame(outside,false); frame(ring,true);
    assert(tools.IsManipulating() && f.session.GetSelection()==id);
    const ImVec2 rotated{300-(ring.y-250),250+(ring.x-300)};
    frame(rotated,true); frame(rotated,false);
    assert(std::abs(entity.GetComponent<TransformComponent>()->rotation.z)>.01f); assertCenter();
    assert(f.properties.Undo()); assert(!f.properties.CanUndo()); assertCenter();

    setMode(ImGuiKey_R);
    const auto handle=findHandle(ImGuizmo::MT_SCALE_X);
    frame(outside,false); frame(handle,true);
    assert(tools.IsManipulating() && f.session.GetSelection()==id);
    const ImVec2 scaled{handle.x+30,handle.y}; frame(scaled,true); frame(scaled,false);
    const auto scaledX=entity.GetComponent<TransformComponent>()->scale.x;
    assert(scaledX>1.01f && scaledX<10); assertCenter();
    assert(f.properties.Undo()); assert(!f.properties.CanUndo()); assertCenter();

    setMode(ImGuiKey_W); frame({330,250},true); frame({350,250},true);
    frame({350,250},true,ImGuiKey_Escape,true);
    assert(!tools.IsManipulating() && f.session.GetSelection()==id); assertCenter();
    frame({400,260},true,ImGuiKey_Escape,false); assert(f.session.GetSelection()==id);
    frame({400,260},false); frame({400,260},true); frame({400,260},false);
    assert(f.session.GetSelection()==backgroundId);
    ImGui::DestroyContext();
}
void PropertyTransactions() {
    Fixture f;
    auto a = f.session.GetLevel()->CreateEntity("A"), b = f.session.GetLevel()->CreateEntity("B");
    const PropertyHandle position{Id(a), "Transform", "translation"};
    const std::vector<PropertyHandle> handles{position, {Id(b), "Transform", "translation"}};
    f.properties.Begin(handles);
    assert(f.properties.Preview(handles, std::array<float, 3>{1, 2, 3}));
    assert(f.properties.Preview(handles, std::array<float, 3>{4, 5, 6}));
    assert(!f.properties.Preview(handles, std::array<float, 3>{std::numeric_limits<float>::infinity(), 0, 0}));
    f.properties.Commit(); assert(f.properties.IsDirty());
    assert(f.properties.Undo());
    for(const auto& handle : handles) assert((std::get<std::array<float, 3>>(*f.properties.Read(handle))[0] == 0));
    assert(!f.properties.IsDirty()); assert(f.properties.Redo());
    f.properties.MarkSaved(); assert(!f.properties.IsDirty());
    assert(f.properties.Preview(position, std::array<float, 3>{9, 0, 0}));
    assert(f.properties.Cancel()); assert(!f.properties.IsDirty());
    assert((std::get<std::array<float, 3>>(*f.properties.Read(position))[0] == 4));
    assert(f.properties.Undo()); assert(f.properties.IsDirty());
    assert(f.properties.Preview(position, std::array<float, 3>{2, 0, 0})); f.properties.Commit();
    assert(!f.properties.CanRedo() && f.properties.IsDirty());

    // 後の対象だけが拒否するsetterでも、先行対象を更新したまま残さない。
    const auto rejected = Id(b);
    TypeDescriptor limited{"Limited", "test", [](Entity) { return true; }, {}};
    limited.properties.push_back({"name", "test", PropertyKind::String,
        [](Entity entity) -> std::optional<PropertyValue> { return entity.GetComponent<NameComponent>()->name; },
        [rejected](Entity entity, const PropertyValue& value) {
            if(Id(entity) == rejected) return false;
            entity.GetComponent<NameComponent>()->name = std::get<std::string>(value); return true;
        }, {}});
    f.types.Register(std::move(limited));
    const std::vector<PropertyHandle> names{{Id(a), "Limited", "name"}, {Id(b), "Limited", "name"}};
    assert(!f.properties.Preview(names, std::string("rejected")));
    assert(a.GetComponent<NameComponent>()->name == "A"); f.properties.Commit();
    const std::vector<PropertyHandle> heterogeneous{{Id(a),"Name","name"}, position};
    const std::vector<PropertyValue> values{std::string("Renamed"),std::array<float,3>{7,8,9}};
    assert(f.properties.PreviewValues(heterogeneous,values)); f.properties.Commit();
    assert(a.GetComponent<NameComponent>()->name == "Renamed");
    assert(f.properties.Undo()); assert(a.GetComponent<NameComponent>()->name == "A");
    assert((std::get<std::array<float,3>>(*f.properties.Read(position))[0] == 2));
}
void StructuralHistory() {
    Fixture f;
    assert(f.edits.Create("Entity")); const auto parent = f.session.GetSelection();
    auto entity = f.session.GetLevel()->FindEntity(parent);
    assert(entity.AddComponent<CustomComponent>());
    assert(f.edits.Create("Entity")); const auto child = f.session.GetSelection();
    assert(f.edits.Reparent(child, parent));
    assert(!f.edits.Reparent(parent, child));
    assert(f.session.GetLevel()->Update(0));
    f.properties.MarkSaved();
    f.session.Select(parent); assert(f.edits.DeleteSelection());
    assert(!f.session.GetLevel()->FindEntity(parent).IsAlive());
    assert(!f.session.GetLevel()->FindEntity(child).IsAlive());
    assert(f.properties.Undo()); assert(!f.properties.IsDirty());
    auto restored = f.session.GetLevel()->FindEntity(parent);
    assert(restored.GetComponent<CustomComponent>()->value == "preserved");
    assert(f.session.GetLevel()->FindEntity(child).GetComponent<HierarchyComponent>()->parent == restored.GetId());
    assert(f.session.GetSelection() == parent);
    assert(f.properties.Redo()); assert(f.properties.Undo());
    assert(f.properties.Undo()); // 親子変更を取り消す
    auto* hierarchy = f.session.GetLevel()->FindEntity(child).GetComponent<HierarchyComponent>();
    assert(!hierarchy || !hierarchy->parent.IsValid());
    assert(f.properties.Undo()); assert(!f.session.GetLevel()->FindEntity(child).IsAlive());
    assert(f.properties.Redo()); assert(f.session.GetLevel()->FindEntity(child).IsAlive());
    auto current = f.session.GetLevel()->FindEntity(parent);
    assert(current.AddComponent<MoveOnlyComponent>());
    f.session.Select(parent);
    assert(!f.edits.DeleteSelection()); assert(f.session.GetLevel()->FindEntity(parent).IsAlive());
}
void DeleteHierarchyHistory() {
    Fixture f;
    const auto create = [&]() {
        assert(f.edits.Create("Entity"));
        return f.session.GetSelection();
    };
    const auto root = create();
    const auto child = create();
    const auto grandchild = create();
    const auto sibling = create();
    const auto untouched = create();
    const auto untouchedChild = create();
    assert(f.edits.Reparent(child, root));
    assert(f.edits.Reparent(grandchild, child));
    assert(f.edits.Reparent(sibling, root));
    assert(f.edits.Reparent(untouchedChild, untouched));

    const std::vector<PersistentId> selected{child, root};
    f.session.Selection().Replace(selected);
    const auto find = [&](PersistentId id) { return f.session.GetLevel()->FindEntity(id); };
    const auto checkRemoved = [&]() {
        for (const auto id : {root, child, grandchild, sibling}) {
            assert(!find(id).IsAlive());
        }
        assert(find(untouched).IsAlive());
        assert(find(untouchedChild).GetComponent<HierarchyComponent>()->parent == find(untouched).GetId());
        assert(f.session.Selection().All().empty());
    };
    assert(f.edits.DeleteSelection());
    checkRemoved();
    assert(f.properties.Undo());
    assert(find(child).GetComponent<HierarchyComponent>()->parent == find(root).GetId());
    assert(find(grandchild).GetComponent<HierarchyComponent>()->parent == find(child).GetId());
    assert(find(sibling).GetComponent<HierarchyComponent>()->parent == find(root).GetId());
    assert(std::ranges::equal(f.session.Selection().All(), selected));
    assert(f.properties.Redo());
    checkRemoved();
}
void DocumentsAndPlay() {
    Fixture f;
    const auto folder = std::filesystem::path("Generated/EditorTests");
    std::filesystem::create_directories(folder);
    const auto file = folder / "SavedLevel.json";
    assert(f.edits.Create("Entity")); const auto selected = f.session.GetSelection();
    f.documents.Request(EditorDocumentService::Action::New);
    assert(f.documents.ConfirmationRequired()); f.documents.Cancel();
    assert(f.session.GetLevel()->FindEntity(selected).IsAlive());
    assert(f.session.StartPlay());
    auto* edit = f.session.GetLevel(); auto* play = f.session.GetPreviewLevel();
    assert(edit != play);
    play->FindEntity(selected).GetComponent<TransformComponent>()->translation.x = 99;
    assert(edit->FindEntity(selected).GetComponent<TransformComponent>()->translation.x == 0);
    assert(!f.edits.DeleteSelection()); f.session.TogglePause(); assert(f.session.IsPaused());
    f.session.StopPlay(); assert(f.session.GetPreviewLevel() == edit);
    f.documents.Request(EditorDocumentService::Action::Exit);
    assert(f.documents.ConfirmationRequired());
    assert(!f.documents.Save()); assert(f.documents.NeedsSaveAs());
    assert(!f.documents.Save(folder)); // directoryへの保存失敗でも終了しない
    assert(!f.documents.ExitRequested() && f.documents.IsDirty());
    f.documents.Cancel();
    assert(f.documents.Save(file)); assert(!f.documents.IsDirty());
    f.documents.Request(EditorDocumentService::Action::Open, folder / "Missing.json");
    assert(!f.documents.Error().empty()); assert(f.session.GetLevel()->FindEntity(selected).IsAlive());
    assert(f.edits.DeleteSelection());
    f.documents.Request(EditorDocumentService::Action::Open, file);
    assert(f.documents.ConfirmationRequired()); f.documents.Discard();
    assert(f.session.GetLevel()->FindEntity(selected).IsAlive()); assert(!f.documents.IsDirty());
    f.documents.Request(EditorDocumentService::Action::Exit); assert(f.documents.ExitRequested());
    std::filesystem::remove(file);
}
void HistoryBoundsAndCommands() {
    EditorHistory history;
    int value = 0;
    for(int i = 0; i < 300; ++i) {
        ++value; history.Record({"test", [&] { --value; return true; }, [&] { ++value; return true; }});
    }
    int count = 0; while(history.Undo()) ++count;
    assert(count == 256 && value == 44 && history.IsDirty());
    history.MarkSaved(); assert(history.Redo()); assert(history.IsDirty());
    assert(history.Undo() && !history.IsDirty());
    history.Record({"failure", [] { return false; }, [] { return false; }});
    auto revision = history.Revision(); assert(!history.Undo() && history.Revision() == revision);
    EditorCommandRegistry commands;
    bool enabled = false;
    assert(commands.Register("test", {[&] { ++value; }, [&] { return enabled; }}));
    assert(!commands.Register("test", {[]{}, {}}));
    assert(commands.Bind("test", 1, true, false, false, "Ctrl+Test"));
    assert(commands.Register("other", {[]{}, {}}));
    assert(!commands.Bind("other", 1, true, false, false, "conflict"));
    const auto before = value;
    commands.Dispatch(true, false, false, [](int) { return true; }); assert(value == before);
    enabled = true; commands.Dispatch(false, false, false, [](int) { return true; }); assert(value == before);
    commands.Dispatch(true, false, false, [](int) { return true; }); assert(value == before + 1);
}
class TestPanel final : public IEditorPanel {
public:
    std::string_view Id() const noexcept override { return "Test"; }
    std::string_view TitleKey() const noexcept override { return "panel.test"; }
    void Draw(const EditorContext&) override { ++draws; registry->Unregister("Test"); }
    PanelRegistry* registry = nullptr;
    static inline int draws = 0;
};
void LazyPanelLifecycle() {
    Fixture f; PanelRegistry panels; PropertyDrawerRegistry drawers; LocalizationService text; EditorCommandRegistry commands;
    int created = 0;
    assert(panels.RegisterFactory("Test", "panel.test", [&] {
        ++created; auto panel = std::make_unique<TestPanel>(); panel->registry = &panels; return panel;
    }, false));
    assert(!panels.RegisterFactory("Test", "duplicate", [] { return std::make_unique<TestPanel>(); }));
    assert(created == 0);
    ImGui::CreateContext(); auto& io = ImGui::GetIO(); io.DisplaySize = {800, 600}; io.IniFilename = nullptr;
    unsigned char* pixels; int width, height; io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    ImGui::NewFrame(); panels.Draw(context); ImGui::Render(); assert(created == 0);
    panels.Open("Test");
    ImGui::NewFrame(); panels.Draw(context); ImGui::Render();
    assert(created == 1 && TestPanel::draws == 1 && panels.Entries().empty());
    auto* firstWindow = ImGui::FindWindowByName("###Test");
    assert(firstWindow && firstWindow->SizeFull.x >= 300 && firstWindow->SizeFull.y >= 300);
    ImGui::DestroyContext();
}
// GPUだけを代替し、ブラウザの単一ファイルPayloadを実際のViewport画像へ届ける。
std::string DeliverViewportMaterial(Fixture& fixture, ViewportTools& tools, bool instance = false) {
    class PreviewTextures final : public UI::ITextureProvider {
    public:
        std::optional<UI::ResolvedTexture> Resolve(UI::TextureHandle) const noexcept override {
            return UI::ResolvedTexture{1, 640, 480};
        }
    } textures;
    ViewportSession viewport;
    assert(viewport.AttachLocalPreview(textures, {1}, [](uint32_t, uint32_t) {
        return true;
    }));
    ViewportPanel panel(viewport, tools);
    LocalizationService text;
    PropertyDrawerRegistry drawers;
    EditorCommandRegistry commands;
    EditorContext context{fixture.session, fixture.session.Selection(), fixture.properties, fixture.types,
                          drawers, text, commands, fixture.edits};
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/EditorTests/Submesh") / *uuid;
    std::filesystem::create_directories(root);
    AssetCatalog catalog(root);
    ContentBrowserServices browser;
    browser.AddRoot("Content", "Content", "content", catalog);
    context.browser = &browser;
    context.content = &catalog;
    const auto material = browser.CreateMaterial(root, "Surface", "StandardPBR");
    assert(material);
    auto file = material;
    if (instance) {
        const auto parent = catalog.StableReference(*material);
        assert(parent);
        file = browser.CreateMaterial(root, "SurfaceVariation", {}, *parent);
        assert(file);
    }
    const auto path = AssetCatalog::Utf8(*file);
    const std::array files{*file};
    const auto payload = ContentDragPayload::Encode(files);
    assert(payload);
    const auto* renderer = fixture.session.GetSelectedEntity().GetComponent<PrimitiveRenderComponent>();
    const auto previousParts = renderer->submeshMaterials;
    const auto previousMaterial = renderer->materialAsset;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 480};
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(2);
    const auto draw = [&](bool source, bool down) {
        io.AddMousePosEvent(320, 250);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
        ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({640, 480});
        ImGui::Begin("Submesh drop", nullptr, ImGuiWindowFlags_NoSavedSettings);
        if (source && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            if (instance) ImGui::SetDragDropPayload("NEXUS_CONTENT_ITEMS", payload->data(), payload->size());
            else ImGui::SetDragDropPayload("NEXUS_ASSET_PATH", path.c_str(), path.size() + 1);
            ImGui::TextUnformatted("Surface");
            ImGui::EndDragDropSource();
        }
        panel.Draw(context);
        ImGui::End();
        ImGui::Render();
    };
    draw(false, false);
    draw(true, true);
    draw(true, true);
    assert(renderer->submeshMaterials == previousParts && renderer->materialAsset == previousMaterial);
    draw(true, false);
    ImGui::DestroyContext();
    viewport.Detach();
    const auto reference = catalog.StableReference(*file);
    assert(reference);
    return *reference;
}

void TemporaryViewportRestrictions() {
    Fixture f;
    auto* level = f.session.GetLevel();
    auto parent = level->CreateEntity("Parent");
    auto child = level->CreateEntity("Child camera");
    auto other = level->CreateEntity("Other");
    assert(child.AddComponent<CameraComponent>());
    assert(child.AddComponent<PrimitiveRenderComponent>());
    child.GetComponent<PrimitiveRenderComponent>()->meshAsset = kStartupModelAssetReference;
    assert(other.AddComponent<PrimitiveRenderComponent>());
    other.GetComponent<PrimitiveRenderComponent>()->meshAsset = kStartupModelAssetReference;
    const auto parentId = Id(parent), childId = Id(child), otherId = Id(other);
    assert(f.edits.Reparent(childId, parentId));
    parent = level->FindEntity(parentId);
    child = level->FindEntity(childId);
    other = level->FindEntity(otherId);
    assert(level->Update(0));
    assert(ClassifyOutlinerEntity(child) == (OutlinerCamera | OutlinerModel));
    assert(ClassifyOutlinerEntity(parent) == OutlinerOther);
    assert(MatchesOutlinerFilter(ClassifyOutlinerEntity(child), OutlinerCamera | OutlinerLight, "Child camera", "Child"));
    assert(!MatchesOutlinerFilter(ClassifyOutlinerEntity(child), OutlinerLight, "Child camera", "Child"));
    assert(!MatchesOutlinerFilter(ClassifyOutlinerEntity(child), OutlinerCamera, "Child camera", "missing"));

    // 同じLevelを保存した結果とPlay cloneの抽出物を比較し、表示制限が保存・ゲームに漏れないことを確認。
    std::stringstream before, after;
    assert(LevelSerializer::Save(before, *level));
    const bool dirtyBefore = f.session.IsDirty();
    auto& restrictions = f.session.ViewportRestrictions();
    restrictions.Set(parent.GetId(), SceneViewRestriction::Hidden, true);
    restrictions.Set(child.GetId(), SceneViewRestriction::Locked, true);
    assert(restrictions.Effective(child.GetId()).hidden && restrictions.Effective(child.GetId()).locked);
    assert(!restrictions.Effective(other.GetId()).BlocksPicking());
    RenderScene frame;
    std::vector<uint8_t> sources;
    assert(RenderSceneExtractor{}.ExtractInto(*level->GetScene(), 1.f, frame, false, &sources));
    const size_t count = frame.primitives.size();
    assert(count == 2 && sources.size() == count);
    const auto retained = std::ranges::find_if(frame.primitives, [&](const auto& item) {
        return static_cast<uint32_t>(item.sourceObject.value) == other.GetId().index;
    });
    assert(retained != frame.primitives.end());
    const auto source = sources[static_cast<size_t>(retained - frame.primitives.begin())];
    f.session.FilterEditorViewport(frame, &sources);
    assert(frame.primitives.size() == 1 && sources == std::vector<uint8_t>{source});
    f.session.Select(childId);
    assert(!f.session.CanManipulateViewportSelection());
    TransformGizmoTransaction gizmo(f.session, f.properties);
    assert(!gizmo.Begin(child.GetComponent<TransformComponent>()->worldMatrix, true));
    f.session.Selection().Replace(std::vector<PersistentId>{otherId, childId});
    assert(!f.session.CanManipulateViewportSelection());
    assert(LevelSerializer::Save(after, *level) && before.str() == after.str());
    assert(f.session.IsDirty() == dirtyBefore);
    assert(f.session.StartPlay());
    assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetPreviewLevel()->GetScene(), 1.f, frame, false));
    f.session.FilterEditorViewport(frame);
    assert(frame.primitives.size() == count);
    f.session.StopPlay();
    assert(f.session.ViewportRestriction(child.GetId()).hidden);
    restrictions.Clear(SceneViewRestriction::Hidden);
    assert(!restrictions.Effective(child.GetId()).hidden && restrictions.Effective(child.GetId()).locked);
    restrictions.Clear(SceneViewRestriction::Locked);
    assert(f.session.CanManipulateViewportSelection());
    // Retained抽出でも2件と対応するprovenanceへ戻る。
    assert(RenderSceneExtractor{}.ExtractInto(*level->GetScene(), 1.f, frame, false, &sources, true, true));
    f.session.FilterEditorViewport(frame, &sources);
    assert(frame.primitives.size() == count && sources.size() == count);
    restrictions.Set(other.GetId(), SceneViewRestriction::Hidden, true);
    const auto old = other.GetId();
    assert(level->DestroyEntity(other));
    auto replacement = level->CreateEntity("Replacement");
    assert(replacement.GetId() != old && !restrictions.Effective(replacement.GetId()).hidden);
    restrictions.Set(parent.GetId(), SceneViewRestriction::Hidden, true);
    assert(f.session.Create());
    assert(f.session.ViewportRestrictions().Empty());
    std::cout << "PASS: temporary viewport restrictions, hierarchy, snapshot provenance, persistence, Play, generation and type filters.\n";
}
void ViewportPickingAndValidation() {
    Fixture f;
    assert(f.edits.Create("Model")); const auto selected = f.session.GetSelection();
    auto entity = f.session.GetSelectedEntity();
    ModelAssetData model; model.nodes.resize(1); model.nodes[0].meshIndices = {0}; model.meshes.resize(1);
    auto& mesh = model.meshes[0]; mesh.vertexStride = 12;
    const float vertices[]{-2,0,0, 2,0,0, 0,4,0}; const uint16_t indices[]{0,1,2};
    mesh.vertexData.resize(sizeof(vertices)); std::memcpy(mesh.vertexData.data(),vertices,sizeof(vertices));
    mesh.indexData.resize(sizeof(indices)); std::memcpy(mesh.indexData.data(),indices,sizeof(indices));
    mesh.submeshes.push_back({0,3,0,0});
    ModelInstance pose; assert(pose.Initialize(model));
    assert(f.session.GetLevel()->Update(0));
    RenderScene frame; assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetLevel()->GetScene(),1,frame));
    ViewportTools tools{f.session,f.properties}; tools.SetModel(model,pose); tools.Prepare(frame,1);
    f.session.Selection().Clear();
    assert(!tools.Pick(0.5f,0.5f,false));
    assert(f.session.Selection().All().empty());
    entity.GetComponent<PrimitiveRenderComponent>()->meshAsset = kStartupModelAssetReference;
    assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetLevel()->GetScene(),1,frame));
    tools.Prepare(frame,1);
    f.session.Selection().Clear(); assert(tools.Pick(0.5f,0.5f,false)); assert(f.session.GetSelection() == selected);
    auto& temporary = f.session.ViewportRestrictions();
    temporary.Set(entity.GetId(), SceneViewRestriction::Locked, true);
    assert(!tools.Pick(.5f, .5f, false) && f.session.Selection().All().empty());
    assert(tools.SelectRectangle(0.f, 0.f, 1.f, 1.f) && f.session.Selection().All().empty());
    assert(tools.QuerySurface(.5f, .5f)); // locked surfaces remain valid for placement snapping
    temporary.Set(entity.GetId(), SceneViewRestriction::Hidden, true);
    assert(!tools.QuerySurface(.5f, .5f));
    f.session.Select(selected);
    assert(!tools.GetSelectionPivot()); // Outliner can inspect the locked entity, never manipulate it.
    temporary.Clear(SceneViewRestriction::Hidden);
    temporary.Clear(SceneViewRestriction::Locked);
    assert(tools.Pick(.5f, .5f, false) && f.session.GetSelection() == selected);
    // 先頭範囲を空にし、同じSlotを使う二番目の範囲だけに適用されることを確認する。
    mesh.submeshes.insert(mesh.submeshes.begin(), SubmeshRange{0, 0, 0, 0});
    tools.SetSubmeshMode(true);
    const auto droppedReference = DeliverViewportMaterial(f, tools);
    const SubmeshKey target{0, 1};
    const auto* renderer = entity.GetComponent<PrimitiveRenderComponent>();
    assert(renderer->submeshMaterials.size() == 1 && renderer->submeshMaterials.front().second == droppedReference);
    assert(f.properties.Undo() && renderer->submeshMaterials.empty());
    assert(f.properties.Redo() && renderer->submeshMaterials.front().first == target);
    assert(ParseSubmeshMaterials(SerializeSubmeshMaterials(renderer->submeshMaterials)) == renderer->submeshMaterials);
    std::stringstream partArchive;
    Level restoredParts;
    assert(LevelSerializer::Save(partArchive, *f.session.GetLevel()));
    assert(LevelSerializer::Load(partArchive, restoredParts));
    const auto* loadedRenderer = restoredParts.FindEntity(selected).GetComponent<PrimitiveRenderComponent>();
    assert(loadedRenderer && loadedRenderer->submeshMaterials == renderer->submeshMaterials);
    frame.primitives.front().selected = true;
    tools.Prepare(frame, 1);
    assert(frame.primitives.front().selectedSubmesh == target);
    assert(tools.EditSelectedSubmesh({}) && renderer->submeshMaterials.empty());
    tools.SetSubmeshMode(false);
    tools.Prepare(frame, 1);
    assert(!frame.primitives.front().selectedSubmesh);
    // The normal mode accepts the real multi-format Browser payload with one Instance.
    // The second drawn span uses a distinct imported material and must also change.
    mesh.submeshes.push_back({0,3,0,1});
    tools.SetModel(model, pose);
    auto* editable = entity.GetComponent<PrimitiveRenderComponent>();
    editable->materialSlotName = "Old Slot";
    const auto wholeReference = DeliverViewportMaterial(f, tools, true);
    assert(renderer->materialAsset == wholeReference && renderer->materialSlotName.empty());
    assert((renderer->submeshMaterials == SubmeshMaterials{{{0,2}, wholeReference}}));
    assert(f.properties.Undo() && renderer->materialAsset.empty() && renderer->submeshMaterials.empty());
    assert(renderer->materialSlotName == "Old Slot");
    assert(f.properties.Redo() && renderer->materialAsset == wholeReference && renderer->submeshMaterials.size() == 1);
    assert(!tools.AssignDroppedMaterial(0, 0, droppedReference) && renderer->materialAsset == wholeReference);
    assert(f.properties.Undo());
    mesh.submeshes.pop_back();
    mesh.submeshes.erase(mesh.submeshes.begin());
    tools.SetModel(model, pose);
    AnimationClip clip; clip.duration = 1;
    NodeAnimationChannel channel; channel.translations = {{0,{0,0,0},{},{}},{1,{100,0,0},{},{}}};
    clip.channels.push_back(channel); model.animations.push_back(clip);
    frame.primitives[0].animation = PrimitiveRenderItem::AnimationSample{0,1,false};
    assert(!tools.Pick(.5f,.5f,false)); // Selection follows the sampled pose, not the bind pose.
    frame.primitives[0].animation->time = 0;
    assert(tools.Pick(.5f,.5f,false));
    frame.primitives[0].animation.reset();
    assert(tools.Pick(0.5f,0.5f,true)); assert(f.session.Selection().All().empty());
    assert(!tools.Pick(0,0,false)); assert(!tools.Pick(-1,0,false));
    // Only the submitted index range is selectable, with the draw's base vertex.
    const float offsetVertices[]{20,0,0, 24,0,0, 22,4,0, -2,0,0, 2,0,0, 0,4,0};
    const uint16_t offsetIndices[]{0,0,0,0,1,2};
    mesh.vertexData.resize(sizeof(offsetVertices)); std::memcpy(mesh.vertexData.data(),offsetVertices,sizeof(offsetVertices));
    mesh.indexData.resize(sizeof(offsetIndices)); std::memcpy(mesh.indexData.data(),offsetIndices,sizeof(offsetIndices));
    mesh.submeshes = {{3,3,3,0}};
    tools.SetModel(model,pose);
    assert(tools.Pick(.5f,.5f,false) && f.session.GetSelection() == selected);
    mesh.submeshes = {{0,3,0,0}};
    assert(!tools.Pick(.5f,.5f,false));
    mesh.submeshes.clear(); assert(!tools.Pick(.5f,.5f,false));
    // Skinning uses the current palette and must not apply the mesh node twice.
    model.nodes[0].localTransform.translation = {40,0,0};
    model.nodes.resize(2); model.nodes[1].localTransform.translation = {-22,0,0};
    model.skins.push_back({"skin",{1},{Matrix4x4::Identity()}});
    std::array<ModelVertex,3> skinned{};
    for(size_t v = 0; v < skinned.size(); ++v) {
        std::copy_n(offsetVertices+v*3,3,skinned[v].position);
        skinned[v].position[1] = vertices[v*3+1];
        skinned[v].jointWeights[0] = 1;
    }
    mesh.vertexStride = sizeof(ModelVertex); mesh.vertexData.resize(sizeof(skinned));
    std::memcpy(mesh.vertexData.data(),skinned.data(),sizeof(skinned));
    mesh.submeshes = {{3,3,0,0}}; mesh.skinIndex = 0;
    pose.Shutdown(); assert(pose.Initialize(model)); tools.SetModel(model,pose);
    assert(tools.Pick(.5f,.5f,false) && f.session.GetSelection() == selected);
    model.nodes[1].localTransform.translation.x = 0;
    pose.Shutdown(); assert(pose.Initialize(model));
    assert(!tools.Pick(.5f,.5f,false));
    assert(!f.properties.Preview({selected,"Transform","rotation"},std::array<float,4>{0,0,0,0}));
    assert(f.properties.Preview({selected,"Transform","rotation"},std::array<float,4>{0,2,0,2})); f.properties.Commit();
    assert(std::abs(f.session.GetLevel()->FindEntity(selected).GetComponent<TransformComponent>()->rotation.LengthSquared()-1) < 1e-5f);
    assert(f.properties.Undo());
    assert(f.edits.Create("Camera")); const auto firstCamera = f.session.GetSelection();
    assert(f.session.GetSelectedEntity().GetComponent<CameraComponent>()->primary);
    assert(f.edits.Create("Camera")); const auto secondCamera = f.session.GetSelection();
    assert(!f.session.GetSelectedEntity().GetComponent<CameraComponent>()->primary);
    assert(!f.properties.Preview({secondCamera,"Camera","primary"},true));
    assert(!f.properties.Preview({firstCamera,"Camera","near"},10000.0f));
    assert(f.properties.Preview({firstCamera,"Camera","near"},100.0f)); f.properties.Commit();
    const std::vector<PropertyHandle> clips{{firstCamera,"Camera","near"},{firstCamera,"Camera","far"}};
    const std::vector<PropertyValue> clipping{1.0f,50.0f};
    assert(f.properties.PreviewValues(clips,clipping)); f.properties.Commit();
    assert(f.properties.Undo());
    auto* camera = f.session.GetLevel()->FindEntity(firstCamera).GetComponent<CameraComponent>();
    assert(camera->nearClip == 100 && camera->farClip == 1000); assert(f.properties.Redo());
    assert(f.edits.Create("DirectionalLight")); assert(f.session.GetSelectedEntity().GetComponent<DirectionalLightComponent>()->enabled);
    assert(f.edits.Create("DirectionalLight")); assert(!f.session.GetSelectedEntity().GetComponent<DirectionalLightComponent>()->enabled);
    assert(f.session.GetLevel()->Update(0));
    assert(RenderSceneExtractor{}.ExtractInto(*f.session.GetLevel()->GetScene(),1,frame));
}
/** \brief 同名ソースの誤アタッチ拒否と、drop先を選択せず変更する共通履歴を検証する */
/** \brief Script参照の解除も既存document履歴とPlay中の編集禁止に従う */
void ScriptDetachTransactions() {
    Fixture f;
    const auto first = Id(f.session.GetLevel()->CreateEntity("First"));
    const auto second = Id(f.session.GetLevel()->CreateEntity("Second"));
    const std::string state = R"({"schemaVersion":1,"types":{"sample":{"version":1,"values":{}}}})";
    for(const auto id : {first, second}) {
        auto* script = f.session.GetLevel()->FindEntity(id).AddComponent<ScriptComponent>();
        assert(script); script->scriptType = "sample"; script->propertyState = state;
    }
    f.session.Select(first);
    f.session.Selection().Select(second, true);
    assert(f.edits.DetachScripts());
    for(const auto id : {first, second}) assert(!f.session.GetLevel()->FindEntity(id).HasComponent<ScriptComponent>());
    assert(f.properties.Undo());
    for(const auto id : {first, second}) {
        const auto* script = f.session.GetLevel()->FindEntity(id).GetComponent<ScriptComponent>();
        assert(script && script->scriptType == "sample" && script->propertyState == state);
    }
    assert(f.properties.Redo()); assert(f.properties.Undo());
    assert(f.session.GetLevel()->FindEntity(first).HasComponent<ScriptComponent>());
    // このCPU fixtureはManaged hostを起動しない。空Worldで共通Play編集guardを確認する。
    Fixture playing;
    assert(playing.session.StartPlay()); assert(!playing.edits.DetachScripts()); playing.session.StopPlay();
    std::cout << "PASS: multi-entity script detach, exposed-value undo/redo and play edit protection\n";
}
void SourceAttachmentTransactions() {
    const auto root = std::filesystem::absolute("Generated/EditorTests/SourceAttachment") /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto source = root / "Source";
    std::filesystem::create_directories(source / "Nested");
    const auto file = source / "Nested/Camera.CPP";
    std::ofstream(file) << "// registered Component source";
    std::ofstream(source / "Camera.CPP") << "// same name, different file";
    std::ofstream(root / "Outside.cpp") << "// outside Source";
    Fixture f;
    auto camera = *f.types.Find("Camera");
    camera.sourceFiles = {AssetCatalog::Utf8(file)};
    TypeRegistry types;
    assert(types.Register(camera));
    assert(SourceFileActions::IsSource(file));
    assert(SourceFileActions::Contains(source, file));
    assert(!SourceFileActions::Contains(source, root / "Outside.cpp"));
    assert(SourceFileActions::TypesFor(source, source / "Camera.CPP", types).empty());
    assert(SourceFileActions::TypesFor(source, file, types) == std::vector<std::string>{"Camera"});
    AssetCatalog catalog(source / "Nested");
    assert(catalog.List(source / "Nested").front().typeKey == "asset.cpp");
    const auto selected = Id(f.session.GetLevel()->CreateEntity("Selected"));
    const auto target = Id(f.session.GetLevel()->CreateEntity("Drop target"));
    f.session.Select(selected);
    const std::array targets{target};
    assert(f.edits.AddComponent(camera, targets));
    assert(f.session.GetSelection() == selected);
    assert(f.session.GetLevel()->FindEntity(target).HasComponent<CameraComponent>());
    assert(f.properties.Undo());
    assert(!f.session.GetLevel()->FindEntity(target).HasComponent<CameraComponent>());
    assert(f.properties.Redo());
    assert(f.session.GetLevel()->FindEntity(target).HasComponent<CameraComponent>());
    const std::array invalidTargets{selected, PersistentId{999, 999}};
    assert(!f.edits.AddComponent(camera, invalidTargets));
    assert(!f.session.GetLevel()->FindEntity(selected).HasComponent<CameraComponent>());
    // 実ImGui payload経由で型IDを解決し、別Rootのソースをdropしても受理しない。
    PropertyDrawerRegistry drawers; LocalizationService text; EditorCommandRegistry commands;
    EditorContext context{f.session, f.session.Selection(), f.properties, types, drawers, text, commands, f.edits, nullptr, &catalog};
    ImGui::CreateContext();
    auto& io = ImGui::GetIO(); io.DisplaySize = {640, 480}; io.DeltaTime = 1.0f / 60; io.IniFilename = nullptr;
    unsigned char* pixels; int width, height; io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height); io.Fonts->SetTexID(1);
    ImVec2 point{50, 50}; std::optional<std::string> delivered;
    std::string payloadPath = AssetCatalog::Utf8(file);
    const auto frame = [&](bool dragging, bool down) {
        io.AddMousePosEvent(point.x, point.y); io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame(); ImGui::SetNextWindowPos({0, 0}); ImGui::SetNextWindowSize({400, 300});
        ImGui::Begin("Source attachment test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        if(dragging && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceExtern)) {
            ImGui::SetDragDropPayload("NEXUS_SOURCE_PATH", payloadPath.c_str(), payloadPath.size() + 1);
            ImGui::TextUnformatted("Camera.CPP"); ImGui::EndDragDropSource();
        }
        ImGui::Selectable("Attach source");
        const auto minimum = ImGui::GetItemRectMin(), maximum = ImGui::GetItemRectMax();
        point = {(minimum.x + maximum.x) / 2, (minimum.y + maximum.y) / 2};
        if(auto type = UI::AcceptSourceAttachment(context)) delivered = std::move(type);
        ImGui::End(); ImGui::Render();
    };
    frame(false, false); frame(true, true); frame(true, true); frame(true, false);
    assert(delivered == std::optional<std::string>{"Camera"});
    delivered.reset(); payloadPath = AssetCatalog::Utf8(root / "Outside.cpp");
    frame(false, false); frame(true, true); frame(true, true); frame(true, false);
    assert(!delivered);
    ImGui::DestroyContext();
    // 曖昧な宣言対応はUIへ複数候補を返し、先頭の型を自動適用しない。
    camera.id = "SecondCamera";
    assert(types.Register(camera));
    assert(SourceFileActions::TypesFor(source, file, types).size() == 2);
    std::cout << "PASS: source metadata matching, same-name isolation, source scope, ImGui drop and attachment undo/redo/rollback\n";
}
void MaterialEditorLayoutAndDraftTests() {
    Fixture f;
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    PropertyDrawerRegistry drawers;
    EditorCommandRegistry commands;
    const auto id = CreateUuid();
    assert(id);
    const auto root = std::filesystem::absolute("Generated/EditorTests/MaterialEditor") / *id;
    std::filesystem::create_directories(root);
    AssetCatalog catalog(root);
    ContentBrowserServices browser;
    browser.AddRoot("Content", "Content", "content", catalog);
    const auto base = browser.CreateMaterial(root, "Base", "StandardPBR");
    assert(base);
    const auto reference = browser.Reference(*base);
    assert(reference);
    const auto instance = browser.CreateMaterial(root, "Instance", {}, reference->reference);
    assert(instance);
    const auto rasterHlsl = root / "GraphRaster.hlsl";
    const auto rayHlsl = root / "GraphRay.hlsl";
    assert(WriteFileAtomically(rasterHlsl, "return a;"));
    assert(WriteFileAtomically(rayHlsl, "return a;"));
    const std::string graph = R"({"version":1,"template":"StandardPBR","graph":{"nodes":[{"id":1,"type":"Scalar","value":0.25},{"id":2,"type":"CustomHlsl","a":1,"source":"GraphRaster.hlsl","raySource":"GraphRay.hlsl","aType":"float","outputType":"float","fallback":0.25}],"outputs":{"roughness":2}}})";
    std::ifstream initial(*base, std::ios::binary);
    const std::string original(std::istreambuf_iterator<char>(initial), {});
    initial.close();
    assert(SaveMaterialAsset(root, {}, *base, graph, &original));

    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits};
    context.browser = &browser;
    UI::MaterialEditorPanel panel;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1280, 960};
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(2);
    // 現行の分割ペインを実際の描画フレームで調べる。非表示になった子ウィンドウは対象外。
    const auto frame = [&](bool isInstance, float widthPixels) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({widthPixels, 800}, ImGuiCond_Always);
        assert(ImGui::Begin("Material Editor Test"));
        panel.Draw(context);
        const auto pane = [](std::string_view suffix) -> ImGuiWindow* {
            for (auto* window : GImGui->Windows) {
                const std::string_view name(window->Name);
                if (window->Active && name.starts_with("Material Editor Test/") && name.contains(suffix)) {
                    return window;
                }
            }
            return nullptr;
        };
        const auto* center = pane("/MaterialGraphPane_");
        assert(center && center->Size.x > 0);
        assert(bool(pane("/MaterialGraphCanvas_")) == !isInstance);
        if (widthPixels >= 1000) {
            const auto* preview = pane("/MaterialPreviewSettings_");
            const auto* details = pane("/MaterialDetailsPane_");
            assert(preview && preview->Pos.x + preview->Size.x <= center->Pos.x);
            assert(bool(details) == !isInstance);
            assert(!details || center->Pos.x + center->Size.x <= details->Pos.x);
        } else {
            assert(!pane("/MaterialDetailsPane_"));
        }
        assert(!browser.MaterialDirty(browser.materialEditorFile));
        ImGui::End();
        ImGui::Render();
    };
    browser.materialEditorFile = *base;
    frame(false, 1100);
    frame(false, 400);
    text.SetLanguage("ja");
    assert(text.Text("material.openHlsl") != "material.openHlsl");
    frame(false, 1100);
    text.SetLanguage("en");
    assert(text.Text("material.openRayHlsl") == "Open DXR HLSL");
    frame(false, 1100);
    assert(!browser.MaterialDirty(*base));
    assert(browser.materialPreviewDraft && browser.materialPreviewDraft->surface.roughness == .25f);
    browser.materialEditorFile = *instance;
    frame(true, 1100);
    frame(true, 400);
    frame(true, 1100);
    assert(browser.materialPreviewDraft && browser.materialPreviewDraft->surface.roughness == .25f);
    ImGui::DestroyContext();
    std::ifstream saved(*base);
    assert(std::string(std::istreambuf_iterator<char>(saved), {}) == graph);
}
void DisplayPreferencesPersistence() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::temp_directory_path() / ("NexusDisplayPreferences-" + *uuid);
    const auto config = root / "Config";
    const auto display = config / "Display.settings";
    std::filesystem::create_directories(config);

    EditorSettingsStore preferences;
    preferences.Load(root);
    assert(!preferences.editor.tripleBuffering && preferences.editor.displayVSync);
    assert(preferences.SetTripleBuffering(false) && preferences.SetDisplayVSync(true));
    assert(!std::filesystem::exists(display));
    std::ofstream(display) << "unknownSetting \"keep me\"\n";

    assert(preferences.SetTripleBuffering(true) && preferences.SetDisplayVSync(false));
    EditorSettingsStore restored;
    restored.Load(root);
    assert(restored.editor.tripleBuffering && !restored.editor.displayVSync);
    assert(LoadBackBufferCount(config) == 3 && !LoadDisplayVSync(config));
    assert(restored.SetTripleBuffering(false) && restored.SetDisplayVSync(true));
    preferences.Load(root);
    assert(!preferences.editor.tripleBuffering && preferences.editor.displayVSync);
    assert(LoadBackBufferCount(config) == 2 && LoadDisplayVSync(config));
    {
        std::ifstream input(display);
        const std::string saved(std::istreambuf_iterator<char>(input), {});
        assert(saved.find("backBufferCount \"2\"") != std::string::npos);
        assert(saved.find("enableVSync \"true\"") != std::string::npos);
        assert(saved.find("unknownSetting \"keep me\"") != std::string::npos);
    }

    // 末尾にゴミがある最後の行が正しい先行行より優先される。別キーの保存でも有効値に化けない。
    std::ofstream(display, std::ios::trunc) << "backBufferCount \"3\"\nbackBufferCount \"3\"abc\n"
        "enableVSync \"false\"\nenableVSync \"false\"abc\nunknownSetting \"keep me\"\n";
    preferences.Load(root);
    assert(!preferences.editor.tripleBuffering && preferences.editor.displayVSync);
    assert(preferences.SetTripleBuffering(true));
    assert(LoadBackBufferCount(config) == 3 && LoadDisplayVSync(config));
    assert(preferences.SetDisplayVSync(false));
    assert(LoadBackBufferCount(config) == 3 && !LoadDisplayVSync(config));

    // VSyncも単独で同じ不正値を正しい値で上書きできる。
    std::ofstream(display, std::ios::trunc) << "backBufferCount \"3\"\n"
        "enableVSync \"false\"\nenableVSync \"false\"abc\n";
    preferences.Load(root);
    assert(preferences.editor.tripleBuffering && preferences.editor.displayVSync);
    assert(preferences.SetDisplayVSync(false));
    assert(LoadBackBufferCount(config) == 3 && !LoadDisplayVSync(config));

    std::filesystem::remove(display);
    std::filesystem::remove(config);
    std::filesystem::remove(root);
}
void CacheAndWorkspaceIntegration() {
    BufferedLogBuffer buffer; uint64_t version = 0;
    assert(buffer.SnapshotIfChanged(version)); assert(!buffer.SnapshotIfChanged(version));
    LogRecord record{LogLevel::Info,"EditorTest","line1\nline2",std::chrono::system_clock::now(),std::source_location::current()};
    for(int i = 0; i < 2050; ++i) buffer.Append(record);
    auto snapshot = buffer.SnapshotIfChanged(version); assert(snapshot && snapshot->size() == 2048);
    assert(!buffer.SnapshotIfChanged(version)); buffer.Clear(); assert(buffer.SnapshotIfChanged(version)->empty());
    const auto temporary = std::filesystem::absolute("Generated/EditorTests") / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(temporary);
    AssetCatalog catalog(temporary);
    auto empty = catalog.Snapshot(temporary); assert(empty->empty());
    std::ofstream(temporary / "one.txt") << "test";
    assert(catalog.Snapshot(temporary) == empty); catalog.Refresh();
    auto changed = catalog.Snapshot(temporary); assert(changed->size() == 1 && empty->empty());
    std::filesystem::remove(temporary / "one.txt"); std::filesystem::remove(temporary);

    // 個人設定はテスト専用ディレクトリへ隔離する。実利用者の設定は変更しない。
    wchar_t* previous = nullptr; size_t length = 0; _wdupenv_s(&previous,&length,L"LOCALAPPDATA");
    const auto user = std::filesystem::absolute("Generated/EditorTests/User").wstring(); _wputenv_s(L"LOCALAPPDATA",user.c_str());
    // GI defaults, persistence and invalid values use a disposable project configuration.
    const auto settingsRoot = std::filesystem::absolute("Generated/EditorTests/GIPreferences");
    std::filesystem::create_directories(settingsRoot / "Config");
    std::ofstream(settingsRoot / "Config/Editor.settings", std::ios::trunc).close();
    EditorSettingsStore giSettings; giSettings.Load(settingsRoot);
    assert(giSettings.editor.giMode == "Off");
    for(const char* mode : {"Off", "DDGI", "RTGI", "Baked"}) {
        giSettings.editor.giMode = mode;
        giSettings.editor.gizmo = false;
        assert(giSettings.SaveEditor());
        EditorSettingsStore restored; restored.Load(settingsRoot);
        assert(restored.editor.giMode == mode && !restored.editor.gizmo);
    }
    std::ofstream(settingsRoot / "Config/Editor.settings", std::ios::trunc) << "giMode \"Invalid\"\n";
    giSettings.Load(settingsRoot);
    assert(giSettings.editor.giMode == "Off");
    assert(!giSettings.editor.experimentalShadowDrawConstantVaReuse && !giSettings.editor.experimentalMeshletBindingReuse);
    assert(!giSettings.editor.experimentalRetainedRenderPreparation);
    static_assert(EditorRetainedPreparationMode::Resolve(false, {}, {}) == EditorRetainedPreparationMode{});
    static_assert(EditorRetainedPreparationMode::Resolve(true, {}, {}) == EditorRetainedPreparationMode{true, true});
    static_assert(EditorRetainedPreparationMode::Resolve(true, false, {}) == EditorRetainedPreparationMode{false, true});
    static_assert(EditorRetainedPreparationMode::Resolve(false, {}, true) == EditorRetainedPreparationMode{false, true});
    static_assert([] {
        EditorRetainedPreparationMode mode;
        return mode.Update({true, true}) && !mode.Update({true, true}) && mode.Update({}) &&
            !mode.Update({}) && mode.Update({true, true});
    }());
    // Rendering experiments round-trip separately, remain project-local, and do not change GI.
    giSettings.editor.giMode = "Baked";
    for(const bool shadow : {false, true}) for(const bool mesh : {false, true}) {
        giSettings.editor.experimentalShadowDrawConstantVaReuse = shadow;
        giSettings.editor.experimentalMeshletBindingReuse = mesh;
        giSettings.editor.experimentalRetainedRenderPreparation = shadow != mesh;
        assert(giSettings.SaveEditor());
        EditorSettingsStore restored; restored.Load(settingsRoot);
        assert(restored.editor.experimentalShadowDrawConstantVaReuse == shadow);
        assert(restored.editor.experimentalMeshletBindingReuse == mesh);
        assert(restored.editor.experimentalRetainedRenderPreparation == (shadow != mesh));
        assert(restored.editor.giMode == "Baked");
    }
    const auto another = settingsRoot / "OtherProject";
    std::filesystem::create_directories(another / "Config");
    EditorSettingsStore newProject; newProject.Load(another);
    assert(!newProject.editor.experimentalShadowDrawConstantVaReuse && !newProject.editor.experimentalMeshletBindingReuse);
    assert(!newProject.editor.experimentalRetainedRenderPreparation);
    giSettings.editor.experimentalRetainedRenderPreparation = true;
    assert(giSettings.editor.ResetExperimentalCpuOptimizations());
    assert(!giSettings.editor.experimentalRetainedRenderPreparation);
    assert(!giSettings.editor.ResetExperimentalCpuOptimizations() && giSettings.editor.giMode == "Baked");
    assert(giSettings.SaveEditor());
    EditorSettingsStore reset; reset.Load(settingsRoot);
    assert(!reset.editor.experimentalShadowDrawConstantVaReuse && !reset.editor.experimentalMeshletBindingReuse);
    std::ofstream(settingsRoot / "Config/Editor.settings", std::ios::trunc)
        << "experimentalShadowDrawConstantVaReuse \"yes\"\nexperimentalMeshletBindingReuse \"1\"\n"
        << "experimentalRetainedRenderPreparation \"True\"\n";
    reset.Load(settingsRoot);
    assert(!reset.editor.experimentalShadowDrawConstantVaReuse && !reset.editor.experimentalMeshletBindingReuse);
    assert(!reset.editor.experimentalRetainedRenderPreparation);
    // 旧Propertiesだけを表示していた設定を、Sceneや他の個人設定を変えずDetailsへ移行する。
    EditorSettingsStore legacySettings; legacySettings.Load(std::filesystem::absolute("Project"));
    legacySettings.user.panels["Details"] = false; legacySettings.user.panels["Properties"] = true;
    assert(legacySettings.SaveUser());
    Fixture f;
    for(int i = 0; i < 10000; ++i) static_cast<void>(f.session.GetLevel()->CreateEntity("Entity " + std::to_string(i)));
    ImGui::CreateContext(); auto& io = ImGui::GetIO(); io.DisplaySize = {1600,1000}; io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    unsigned char* pixels; int width,height; io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
    io.Fonts->SetTexID(2); // Keep the font distinct from the fake viewport texture (1).
    {
        EditorWorkspace workspace(f.session); workspace.Initialize(std::filesystem::absolute("Project"));
        // Live++ Agentのない通常テスト環境では、利用不可のReloadを押せる状態にしない。
        assert(!workspace.Commands().CanExecute("project.reloadCpp"));
        // 外部processを起動せず、共通Command経由の競合拒否と完了後の再許可を検証する。
        bool developmentBusy = false, managedBusy = false;
        EditorCommandRegistry::Command development{[] {}};
        development.isChecked = [&] { return developmentBusy; };
        assert(workspace.Commands().Register("project.development", std::move(development)));
        EditorCommandRegistry::Command managedReload{[] {}};
        managedReload.isChecked = [&] { return managedBusy; };
        assert(workspace.Commands().Register("project.reloadCSharp", std::move(managedReload)));
        assert(workspace.Commands().CanExecute("play.start"));
        developmentBusy = true;
        assert(workspace.IsProjectOperationActive());
        assert(!workspace.Commands().Execute("play.start") && !f.session.IsPlaying());
        assert(!workspace.Commands().CanExecute("project.reloadCpp"));
        assert(!workspace.Commands().CanExecute("play.mode.editor"));
        developmentBusy = false; managedBusy = true;
        assert(!workspace.Commands().Execute("play.start"));
        assert(!workspace.Commands().CanExecute("project.reloadCpp"));
        managedBusy = false;
        assert(!workspace.IsProjectOperationActive() && workspace.Commands().CanExecute("play.start"));
        // Drawしなくても完了監視を進め、Shutdown後にはcallbackの所有参照を残さない。
        int polledFrames = 0;
        auto pollerOwner = std::make_shared<int>(0); std::weak_ptr<int> pollerLifetime = pollerOwner;
        workspace.AddFramePoller([pollerOwner, &polledFrames] { ++polledFrames; });
        pollerOwner.reset();
        workspace.PrepareFrame(); assert(polledFrames == 1 && !pollerLifetime.expired());
        class TestTextures final : public UI::ITextureProvider {
        public:
            std::optional<UI::ResolvedTexture> Resolve(UI::TextureHandle) const noexcept override { return UI::ResolvedTexture{1,640,480}; }
        } textures;
        assert(workspace.Viewport().AttachLocalPreview(textures,{1},[](uint32_t,uint32_t) { return true; }));
        RenderScene imageFrame;
        workspace.ViewportEditor().Prepare(imageFrame,1);
        const auto frame = [&] { workspace.PrepareFrame(); ImGui::NewFrame(); workspace.Draw(); ImGui::Render(); };
        assert(workspace.Commands().Execute("window.reset"));
        for(int i = 0; i < 4; ++i) frame();
        auto* detailsWindow = ImGui::FindWindowByName("###Details");
        assert(detailsWindow && detailsWindow->DockNode);
        assert(!ImGui::FindWindowByName("###Properties"));
        for(const auto& entry : workspace.Panels().Entries()) assert(entry.Id() != "Properties");
        assert(detailsWindow->Active);
        auto* outlinerWindow = ImGui::FindWindowByName("###Outliner"); assert(outlinerWindow && outlinerWindow->Active);
        ImGuiWindow* rowsWindow = nullptr;
        for(auto* child : outlinerWindow->DC.ChildWindows)
            if(ImGui::TableFindByID(child->GetID("Entities"))) rowsWindow = child;
        assert(rowsWindow);
        auto* entityTable = ImGui::TableFindByID(rowsWindow->GetID("Entities"));
        assert(entityTable && (entityTable->Flags & ImGuiTableFlags_RowBg));
        std::optional<ImVec2> rowPoint;
        // Panel側の配色調整にも対応し、固定色でなく実際の行幅を持つ背景Quadを確認する。
        const auto& rowVertices = rowsWindow->DrawList->VtxBuffer;
        for(int i = 0; i+3 < rowVertices.Size; ++i) {
            const auto& a = rowVertices[i]; const auto& b = rowVertices[i+1];
            const auto& c = rowVertices[i+2]; const auto& d = rowVertices[i+3];
            const float rowHeight = c.pos.y-a.pos.y;
            if(a.col == b.col && a.col == c.col && a.col == d.col && (a.col & IM_COL32_A_MASK) &&
               a.pos.y == b.pos.y && c.pos.y == d.pos.y && a.pos.x == d.pos.x && b.pos.x == c.pos.x &&
               b.pos.x-a.pos.x > rowsWindow->Size.x*.8f && rowHeight > 0 && rowHeight <= ImGui::GetFrameHeightWithSpacing()*2)
                rowPoint = ImVec2{a.pos.x + 60, (a.pos.y + c.pos.y) * .5f};
        }
        assert(rowPoint);
        // ツールバーの作成ボタンは除き、Hierarchyの行の右クリックから作成・Undoできる。
        assert(!workspace.Toolbar().Unregister("scene.entity"));
        LocalizationService menuText; assert(menuText.Load("Project/Resources/Editor/Localization"));
        menuText.SetLanguage(legacySettings.user.language);
        // DPIや表のヘッダー高さに依存しないよう、描画された行の中央へ入力する。
        io.AddMousePosEvent(rowPoint->x, rowPoint->y);
        frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, true); frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Right, false); frame(); frame();
        auto& popups = ImGui::GetCurrentContext()->OpenPopupStack;
        assert(!popups.empty() && popups.back().Window);
        ImGui::FocusWindow(popups.back().Window);
        ImGui::ActivateItemByID(popups.back().Window->GetID(menuText.Text("edit.create").c_str()));
        frame(); frame();
        assert(popups.Size == 2 && popups.back().Window);
        ImGui::FocusWindow(popups.back().Window);
        ImGui::ActivateItemByID(popups.back().Window->GetID("###scene.entity"));
        frame(); frame();
        assert(f.session.GetLevel()->GetScene()->GetEntityCount() == 10001);
        assert(workspace.Commands().Execute("edit.undo")); frame();
        assert(f.session.GetLevel()->GetScene()->GetEntityCount() == 10000);
        assert(!workspace.Toolbar().Unregister("viewport.translate"));
        assert(workspace.Toolbar().SetOffset("file.save", {24, 12})); frame();
        EditorSettingsStore savedToolbar; savedToolbar.Load(std::filesystem::absolute("Project"));
        assert((savedToolbar.user.toolbarOffsets.at("file.save") == ToolbarOffset{24, 12}));
        assert(workspace.Toolbar().SetOffset("file.save", {})); frame();
        OutlinerPanel* outliner = nullptr;
        for(auto& entry : workspace.Panels().Entries()) if(entry.Id() == "Outliner") outliner = dynamic_cast<OutlinerPanel*>(entry.panel.get());
        assert(outliner); const auto builds = outliner->HierarchyBuilds();
        const auto started = std::chrono::steady_clock::now();
        for(int i = 0; i < 100; ++i) frame();
        const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count()/100;
        assert(outliner->HierarchyBuilds() == builds);
        assert(ImGui::GetDrawData()->TotalVtxCount < 20000);
        std::cout << "10k entities: " << ms << " ms/CPU UI frame, " << ImGui::GetDrawData()->TotalVtxCount << " vertices, no hierarchy rebuild in 100 stable frames\n";
        assert(workspace.Commands().Execute("scene.entity")); frame(); assert(outliner->HierarchyBuilds() > builds);
        assert(workspace.Commands().Execute("edit.undo")); frame(); assert(f.session.GetLevel()->GetScene()->GetEntityCount() == 10000);
        assert(workspace.Commands().Execute("edit.redo")); frame();
        assert(workspace.Commands().Execute("file.new")); frame(); frame();
        auto* modal = ImGui::FindWindowByName("###Unsaved"); assert(modal && modal->Active);
        ImGui::ActivateItemByID(modal->GetID("###cancel")); frame(); frame();
        assert(f.session.GetLevel()->GetScene()->GetEntityCount() == 10001);
        assert(workspace.Commands().Execute("play.start")); frame(); assert(f.session.IsPlaying());
        const auto assertViewportOpaque = [&] {
            auto* viewport = ImGui::FindWindowByName("###Viewport"); assert(viewport && viewport->Active);
            bool imageFound = false;
            for(const auto& command : viewport->DrawList->CmdBuffer) if(command.GetTexID() == 1 && command.ElemCount > 0) {
                for(unsigned int i = command.IdxOffset; i < command.IdxOffset + command.ElemCount; ++i) {
                    const auto& vertex = viewport->DrawList->VtxBuffer[command.VtxOffset + viewport->DrawList->IdxBuffer[i]];
                    assert((vertex.col & IM_COL32_A_MASK) == IM_COL32_A_MASK);
                }
                imageFound = true;
            }
            assert(imageFound);
        };
        assertViewportOpaque();
        assert(!workspace.Commands().Execute("file.save"));
        assert(workspace.Commands().Execute("play.pause")); assert(f.session.IsPaused());
        frame(); assertViewportOpaque();
        assert(workspace.Commands().Execute("play.stop")); frame(); assert(!f.session.IsPlaying());
        auto materialEntity = f.session.GetLevel()->CreateEntity("Runtime material");
        const auto materialId = Id(materialEntity);
        materialEntity.AddComponent<PrimitiveRenderComponent>()->material.enabled = true;
        auto namedEntity = f.session.GetLevel()->CreateEntity("Named material");
        const auto namedId = Id(namedEntity);
        namedEntity.AddComponent<PrimitiveRenderComponent>()->materialSlotName = "Body";
        assert(workspace.Commands().Execute("play.start"));
        auto playEntity = f.session.GetPlayLevel()->FindEntity(materialId);
        auto* playMaterial = playEntity.GetComponent<PrimitiveRenderComponent>();
        DynamicMaterialValues transient;
        transient.roughness = .25f;
        assert(playMaterial->SetDynamicMaterial(playMaterial->CreateDynamicMaterial(), transient));
        auto* namedDuringPlay = f.session.GetPlayLevel()->FindEntity(namedId).GetComponent<PrimitiveRenderComponent>();
        assert(namedDuringPlay->SetDynamicMaterial(namedDuringPlay->CreateDynamicMaterial(), transient));
        DynamicMaterialValues otherSlot;
        otherSlot.metallic = .8f;
        assert(namedDuringPlay->SetDynamicMaterial(namedDuringPlay->CreateDynamicMaterial("Trim"), otherSlot));
        assert(workspace.Commands().Execute("play.stop"));
        frame();
        auto* keepDialog = ImGui::FindWindowByName("###ApplyRuntimeChanges");
        assert(keepDialog && keepDialog->Active && f.session.IsPlaying());
        ImGui::FocusWindow(keepDialog);
        ImGui::ActivateItemByID(keepDialog->GetID(menuText.Text("runtimeEdit.selectAll").c_str()));
        frame(); frame();
        ImGui::FocusWindow(keepDialog);
        ImGui::ActivateItemByID(keepDialog->GetID(menuText.Text("runtimeEdit.applyAll").c_str()));
        frame(); frame();
        assert(!f.session.IsPlaying());
        assert(f.session.GetLevel()->FindEntity(materialId).GetComponent<PrimitiveRenderComponent>()->material.roughness == .25f);
        const auto* kept = f.session.GetLevel()->FindEntity(namedId).GetComponent<PrimitiveRenderComponent>();
        assert(!kept->material.enabled && kept->materialSlotOverrides.size() == 2);
        const auto& [slot, overrideValues] = kept->materialSlotOverrides.front();
        assert(slot == "Body" && overrideValues.roughness == .25f && !overrideValues.baseColor);
        const auto roundTrip = ParseMaterialSlots(SerializeMaterialSlots(kept->materialSlotOverrides));
        assert(roundTrip && roundTrip->size() == 2 && roundTrip->front().first == slot);
        assert(roundTrip->front().second.roughness == .25f);
        assert(roundTrip->back().first == "Trim" && roundTrip->back().second.metallic == .8f);
        assert(workspace.Commands().Execute("edit.undo"));
        assert(f.session.GetLevel()->FindEntity(materialId).GetComponent<PrimitiveRenderComponent>()->material.roughness == 1.f);
        const auto basePadding = ImGui::GetStyle().FramePadding;
        UI::ApplyEditorStyle({true,18,2}); const auto scaled = ImGui::GetStyle().FramePadding;
        UI::ApplyEditorStyle({true,18,2}); assert(ImGui::GetStyle().FramePadding.x == scaled.x);
        assert(scaled.x >= basePadding.x);
        const auto theme = UI::CurrentEditorTheme(); assert(theme.surface.red == ImGui::GetStyle().Colors[ImGuiCol_FrameBg].x);
        UI::ApplyEditorStyle({false,18,1});
        assert(workspace.Commands().Execute("workspace.Lighting")); frame();
        assert(workspace.Commands().Execute("workspace.General")); frame();
        workspace.Shutdown();
        const int completedFrames = polledFrames;
        workspace.PrepareFrame(); assert(polledFrames == completedFrames && pollerLifetime.expired());
        EditorSettingsStore migrated; migrated.Load(std::filesystem::absolute("Project"));
        assert(!migrated.user.panels.contains("Properties") && migrated.user.panels.at("Details"));
    }
    ImGui::DestroyContext();
    _wputenv_s(L"LOCALAPPDATA",previous ? previous : L""); std::free(previous);
}
}
namespace {
/** 形状の編集順、表の実描画・クリック、共通履歴とPlay複製を検証する。 */
void CollisionSettingsEditingTests() {
    Fixture f;
    auto entity = f.session.GetLevel()->CreateEntity("Collision settings");
    assert(entity.AddComponent<ColliderComponent>());
    const auto id = Id(entity);
    f.session.Select(id);
    const PropertyHandle shape{id, "Collider", "shape"};
    const PropertyHandle mesh{id, "Collider", "meshAsset"};
    assert(f.properties.Preview(shape, 3));
    f.properties.Commit();
    assert(!f.session.GetLevel()->Update(1.f / 60));
    assert(f.properties.Preview(mesh, std::string("Models/floor.obj")));
    f.properties.Commit();
    assert(f.properties.Undo());
    assert(f.properties.Undo());
    assert(entity.AddComponent<RigidBodyComponent>());
    assert(!f.properties.Preview(shape, 3));
    assert(f.properties.Preview(shape, 4));
    f.properties.Commit();
    assert(f.properties.Undo());
    f.properties.Reset(f.session.GetLevel());
    const auto root = std::filesystem::absolute("Generated/CollisionEditorTests");
    const auto file = root / "Config/PhysicsLayers.settings";
    assert(CollisionLayerSettings{}.Save(file));
    CollisionLayerEditor editor;
    assert(editor.Initialize(f.session, file));
    auto settings = editor.Settings();
    settings.names[1] = "Player";
    settings.names[2] = "Enemy";
    assert(editor.Apply(settings));
    auto duplicate = settings;
    duplicate.names[2] = "Player";
    assert(!editor.Apply(duplicate));
    assert(editor.Settings() == settings);
    assert(editor.VisibleLayers().size() == 3);
    PropertyDrawerRegistry drawers;
    drawers.RegisterDefaults();
    LocalizationService text;
    assert(text.Load("Project/Resources/Editor/Localization"));
    EditorCommandRegistry commands;
    EditorContext context{f.session, f.session.Selection(), f.properties, f.types, drawers, text, commands, f.edits, nullptr, nullptr, &editor};
    CollisionLayersPanel panel(editor);
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1600, 1000};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    ImGuiTable* pairs = nullptr;
    const auto frame = [&](ImVec2 mouse, bool down) {
        io.AddMousePosEvent(mouse.x, mouse.y);
        io.AddMouseButtonEvent(0, down);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10, 10});
        ImGui::SetNextWindowSize({1400, 800});
        ImGui::Begin("Collision settings test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        panel.Draw(context);
        for(int index = 0; index < GImGui->Tables.GetBufSize(); ++index) {
            auto* table = GImGui->Tables.GetByIndex(index);
            if(table->LastFrameActive == ImGui::GetFrameCount() && table->ColumnsCount == 4) {
                pairs = table;
            }
        }
        ImGui::End();
        ImGui::Render();
    };
    frame({0, 0}, false);
    frame({0, 0}, false);
    assert(pairs && pairs->ColumnsCount == 4);
    const ImVec2 firstPair{pairs->Columns[1].WorkMinX + 5,
        pairs->WorkRect.Min.y + pairs->InstanceDataFirst.LastTopHeadersRowHeight + ImGui::GetStyle().CellPadding.y + 5};
    frame(firstPair, true);
    frame(firstPair, false);
    assert((editor.Settings().matrix[0] & 1u) == 0);
    assert(!f.properties.IsDirty());
    assert(editor.Undo());
    assert(editor.Settings() == settings);
    assert(editor.Redo());
    assert(CollisionLayerSettings::Load(file)->matrix == editor.Settings().matrix);
    // 削除・所属移行は保存済みLevelの旧IDにも作用し、Raycastも移行先で取得する。
    entity.GetComponent<ColliderComponent>()->collisionLayer = 1;
    const auto levelFile = root / "BeforeDelete.level";
    assert(f.session.GetLevel()->Save(levelFile));
    assert(editor.DeleteLayer(1, 2));
    assert(editor.Settings().Resolve(1) == 2);
    assert(editor.Usage(2) == 1);
    assert(editor.Undo());
    assert(editor.Settings().Resolve(1) == 1);
    assert(editor.Redo());
    assert(f.session.Open(levelFile));
    assert(editor.BindLevel());
    assert(f.session.GetLevel()->CollisionLayers() == editor.Settings().EffectiveMatrix());
    auto hit = f.session.GetLevel()->Raycast({0, 5, 0}, {0, -1, 0}, 10, uint32_t{1} << 2);
    assert(hit && hit->entity.IsValid());
    assert(f.session.StartPlay());
    assert(f.session.GetPlayLevel()->CollisionLayers() == editor.Settings().EffectiveMatrix());
    f.session.StopPlay();
    assert(f.session.Create());
    assert(f.session.GetLevel()->CollisionLayers() == editor.Settings().EffectiveMatrix());
    assert(editor.CanUndo());
    assert(!editor.DeleteLayer(0, 2));
    auto invalid = editor.Settings();
    invalid.redirects[2] = 1;
    assert(!invalid.IsValid());
    assert(!invalid.Save(file));
    assert(*CollisionLayerSettings::Load(file) == editor.Settings());
    auto external = editor.Settings();
    external.names[2] = "External Enemy";
    assert(external.Save(file));
    assert(!editor.Undo());
    assert(*CollisionLayerSettings::Load(file) == external);
    // Root設定後も、開いているv13の表を初回のProject設定へ引き継ぐ。
    std::ifstream beforeDelete(levelFile, std::ios::binary);
    std::string legacyText{std::istreambuf_iterator<char>(beforeDelete), std::istreambuf_iterator<char>()};
    legacyText.replace(0, std::string("NEXUS_LEVEL 19").size(), "NEXUS_LEVEL 13");
    // UV、投影と材質参照を除き、実際のv13レコードへ戻して移行を検証する。
    for(size_t position = legacyText.find("PRIMITIVE 1 "); position != std::string::npos;
        position = legacyText.find("PRIMITIVE 1 ", position + 1)) {
        const auto end = legacyText.find('\n', position);
        auto begin = end;
        for(int field = 0; field < 10; ++field) {
            begin = legacyText.rfind(' ', begin - 1);
        }
        legacyText.erase(begin, end - begin);
    }

    auto importedMatrix = settings.matrix;
    importedMatrix[0] &= ~uint32_t{1};
    std::string legacyMatrix = "COLLISION_MATRIX";
    for(uint32_t row : importedMatrix) {
        legacyMatrix += " " + std::to_string(row);
    }
    legacyMatrix += '\n';
    legacyText.insert(legacyText.find("ENTITY "), legacyMatrix);
    const auto legacyFile = root / "LegacyImport.level";
    {
        std::ofstream output(legacyFile, std::ios::binary);
        output << legacyText;
    }
    const auto importRoot = root / "ImportProject";
    const auto importFile = importRoot / "Config/PhysicsLayers.settings";
    std::error_code removal;
    std::filesystem::remove(importFile, removal);
    EditorSession imported;
    assert(imported.SetResourceRoot(importRoot));
    assert(imported.Open(legacyFile));
    CollisionLayerEditor importEditor;
    assert(importEditor.Initialize(imported, importFile));
    assert(importEditor.Settings().matrix == importedMatrix);
    assert(CollisionLayerSettings::Load(importFile)->matrix == importedMatrix);
    ImGui::DestroyContext();
    std::cout << "PASS: project collision settings, compact named matrix clicks, persistence, undo/redo, delete redirects, level switch, raycast and Play\n";
}
/** 実際のViewport描画経路で選択/全体/非表示、色、Play World追従と表示状態の復元を確認する。 */
void ColliderViewportTests() {
    Fixture f;
    auto* level = f.session.GetLevel();
    auto entity = level->CreateEntity("Visible collider");
    auto* collider = entity.AddComponent<ColliderComponent>();
    entity.GetComponent<TransformComponent>()->translation = {0, 0, 3};
    f.session.Select(Id(entity));
    f.session.MarkSaved();
    ViewportTools tools(f.session, f.properties);
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.DeltaTime = 1.f / 60;
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
    const auto settings = [&](int mode, bool disabled) {
        auto state = tools.CaptureForReinstancing();
        auto& fields = std::get<ReflectionValue::Object>(state.data);
        fields["colliderDisplay"] = CaptureReflection(mode);
        fields["disabledColliders"] = CaptureReflection(disabled);
        fields["guides"] = CaptureReflection(false);
        fields["gizmo"] = CaptureReflection(false);
        tools.RestoreAfterReinstancing(state);
    };
    RenderScene render;
    render.camera = RenderCamera{};
    std::vector<ImDrawVert> vertices;
    const auto frame = [&]() {
        tools.Prepare(render, 4.f / 3);
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        ImGui::Begin("Collider overlay test", nullptr, ImGuiWindowFlags_NoSavedSettings);
        ImGui::SetCursorScreenPos({100, 100});
        ImGui::Dummy({400, 300});
        auto* draw = ImGui::GetWindowDrawList();
        const int start = draw->VtxBuffer.Size;
        tools.DrawOverlay(100, 100, 400, 300);
        vertices.assign(draw->VtxBuffer.begin() + start, draw->VtxBuffer.end());
        for(const auto& vertex : vertices) {
            assert(std::isfinite(vertex.pos.x) && std::isfinite(vertex.pos.y));
        }
        ImGui::End();
        ImGui::Render();
    };
    // 新規Viewportは未選択でもColliderを描く。従来の選択のみモードは任意設定として残す。
    f.session.Selection().Clear();
    frame();
    assert(!vertices.empty());
    f.session.Select(Id(entity));
    settings(1, false);
    frame();
    assert(!vertices.empty());
    const auto selected = vertices;
    settings(0, false);
    frame();
    assert(vertices.empty());
    settings(1, false);
    f.session.Selection().Clear();
    frame();
    assert(vertices.empty());
    settings(2, false);
    frame();
    assert(!vertices.empty());
    collider->enabled = false;
    frame();
    assert(vertices.empty());
    settings(2, true);
    frame();
    assert(!vertices.empty());
    const auto gray = ImGui::GetColorU32(ImVec4{.55f, .55f, .55f, .8f});
    bool grayLine = false;
    for(const auto& vertex : vertices) {
        grayLine |= vertex.col == gray;
    }
    assert(grayLine);
    collider->enabled = true;
    collider->sensor = true;
    frame();
    const auto orange = ImGui::GetColorU32(ImVec4{1, .7f, .15f, 1});
    bool triggerLine = false;
    for(const auto& vertex : vertices) {
        triggerLine |= vertex.col == orange;
    }
    assert(triggerLine);
    auto snapshot = tools.CaptureForReinstancing();
    ViewportTools restored(f.session, f.properties);
    restored.RestoreAfterReinstancing(snapshot);
    auto persisted = restored.CaptureForReinstancing();
    int mode = 0;
    bool disabled = false;
    RestoreReflection(persisted.At("colliderDisplay"), mode);
    RestoreReflection(persisted.At("disabledColliders"), disabled);
    assert(mode == 2 && disabled);
    auto& oldFields = std::get<ReflectionValue::Object>(snapshot.data);
    oldFields.erase("colliderDisplay");
    oldFields.erase("disabledColliders");
    ViewportTools legacy(f.session, f.properties);
    legacy.RestoreAfterReinstancing(snapshot);
    persisted = legacy.CaptureForReinstancing();
    RestoreReflection(persisted.At("colliderDisplay"), mode);
    assert(mode == 2);
    collider->sensor = false;
    f.session.Select(Id(entity));
    settings(1, false);
    assert(f.session.StartPlay());
    auto playing = f.session.GetPlayLevel()->FindEntity(Id(entity));
    playing.GetComponent<TransformComponent>()->translation.x = 3;
    frame();
    assert(!vertices.empty());
    bool moved = vertices.size() != selected.size();
    for(size_t index = 0; index < std::min(vertices.size(), selected.size()); ++index) {
        moved |= vertices[index].pos.x != selected[index].pos.x;
    }
    assert(moved && entity.GetComponent<TransformComponent>()->translation.x == 0);
    f.session.StopPlay();
    assert(!f.session.IsDirty());
    ImGui::DestroyContext();
    std::cout << "PASS: collider viewport overlays, visibility/color settings, snapshot compatibility and Play pose isolation\n";
}
}

#include "DetailsCategoryTests.inl"
#include "DetailsPinTests.inl"
#include "EntityAssetRevealTests.inl"
#include "ContentAssetBatchTests.inl"
#include "ContentHealthCheckTests.inl"
#include "ModelThumbnailTests.inl"
#include "InputConfigurationPanelTests.inl"
#include "OutputLogTests.inl"
#include "ContentSourceCreationTests.inl"
#include "ComponentBrowserTests.inl"
#include "ComponentRemovalTests.inl"
#include "PrimitiveShapeTests.inl"
#include "StartupPathTests.inl"
#include "EntityConsoleTests.inl"
#include "ViewportSceneGuidesTests.inl"
#include "ViewportPreviewTests.inl"
#include "EditorToolbarTests.inl"
#include "PostProcessGraphTests.inl"
// Composite axis controls must forward activation and release even on frames
// without a value change; the property service uses these to bound one undo step.
void AxisWidgetInteraction() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO(); io.DisplaySize = {800,600}; io.DeltaTime = 1.0f/60;
    io.IniFilename = nullptr;
    unsigned char* pixels; int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height); io.Fonts->SetTexID(1);
    UI::ApplyEditorStyle();
    for(float fieldWidth : {360.0f, 180.0f, 95.0f}) {
        std::array<float,3> values{1,2,3};
        UI::ItemOptions options; options.id = UI::ItemId::FromString("axis-test"); options.size.x = fieldWidth;
        bool enabled = true;
        ImVec2 origin;
        const auto frame = [&](ImVec2 mouse, bool down) {
            io.AddMousePosEvent(mouse.x, mouse.y); io.AddMouseButtonEvent(0, down);
            ImGui::NewFrame(); ImGui::SetNextWindowPos({0,0}); ImGui::SetNextWindowSize({500,500});
            ImGui::Begin("Axis test", nullptr, ImGuiWindowFlags_NoSavedSettings);
            origin = ImGui::GetCursorScreenPos(); options.enabled = enabled;
            auto result = UI::PropertyVector(options, values, 0.1f);
            assert(ImGui::GetItemRectSize().x <= fieldWidth + 1.0f);
            // 以前は縦になった中間幅でも1行を保ち、極端に狭い幅だけ縦へ切り替える。
            const bool horizontal = fieldWidth >= ImGui::GetFontSize() * 3.f * 3.6f;
            if (horizontal) {
                assert(ImGui::GetItemRectSize().y <= ImGui::GetFrameHeight() + 1.f);
            } else {
                assert(ImGui::GetItemRectSize().y > ImGui::GetFrameHeight() * 2.f);
            }
            ImGui::End(); ImGui::Render(); return result;
        };
        frame({-100,-100}, false); frame({-100,-100}, false);
        const ImVec2 target{origin.x + 35, origin.y + ImGui::GetFrameHeight() * .5f};
        frame(target, false);
        assert(UI::HasStatus(frame(target, true).status, UI::ItemStatus::Activated));
        const ImVec2 moved{target.x + 30, target.y};
        const auto dragged = frame(moved, true);
        assert(dragged.Changed() && !dragged.EditFinished());
        assert(values[0] != 1 && values[1] == 2 && values[2] == 3);
        assert(frame(moved, false).EditFinished());
        enabled = false;
        const auto before = values;
        frame(target, false); frame(target, true);
        assert(!frame(moved, true).Changed() && values == before);
        frame(moved, false);
    }
    ImGui::DestroyContext();
}
void RunReinstancingTests();
void ExecutionModeRouting() {
    Fixture f;
    ImGui::CreateContext(); ImGui::GetIO().IniFilename = nullptr;
    {
        EditorWorkspace workspace(f.session); workspace.Initialize(std::filesystem::absolute("Project"));
        auto& commands = workspace.Commands();
        assert(commands.IsChecked("play.mode.editor"));
        assert(!commands.CanExecute("play.mode.window"));
        assert(commands.Execute("play.start") && f.session.IsPlaying());
        assert(!commands.CanExecute("play.mode.editor"));
        assert(commands.Execute("play.pause") && f.session.IsPaused());
        assert(commands.Execute("play.stop") && !f.session.IsPlaying());
        bool external = false; int starts = 0, stops = 0;
        EditorCommandRegistry::Command run{[&] { external = true; ++starts; },[&] { return !external; }};
        run.isChecked = [&] { return external; };
        assert(commands.Register("project.runStandalone",std::move(run)));
        assert(commands.Register("project.stopStandalone",{[&] { external = false; ++stops; },[&] { return external; }}));
        assert(commands.Execute("play.mode.window") && commands.IsChecked("play.mode.window"));
        commands.Dispatch(false,false,false,[](int key) { return key == ImGuiKey_F5; });
        assert(starts == 1 && external && !f.session.IsPlaying());
        assert(!commands.CanExecute("play.start") && !commands.CanExecute("play.pause"));
        assert(!commands.Execute("play.mode.editor"));
        commands.Dispatch(false,true,false,[](int key) { return key == ImGuiKey_F5; });
        assert(stops == 1 && !external);
        auto snapshot = workspace.CaptureForReinstancing();
        assert(commands.Execute("play.mode.editor"));
        workspace.RestoreAfterReinstancing(snapshot);
        assert(commands.IsChecked("play.mode.window"));
        assert(commands.Execute("play.mode.editor"));
        assert(commands.Execute("play.start") && f.session.IsPlaying() && starts == 1);
        assert(commands.Execute("play.stop"));
        // C#付きのEditor内Playは、事前ビルドの完了まで起動を待つ。
        bool pending = false;
        commands.Register("project.prepareCSharpPlay", {[&] { pending = true; }});
        commands.Register("project.cancelCSharpPlay", {[&] { pending = false; }, [&] { return pending; }});
        assert(commands.Execute("play.start") && pending && !f.session.IsPlaying());
        assert(commands.Execute("play.stop"));
        workspace.Shutdown();
    }
    ImGui::DestroyContext();
    std::cout << "PASS: one Run/Stop command pair routes by menu mode, blocks mode changes while active, preserves F5/Shift+F5 and restores selection.\n";
}
void RunGameRuntimeTests();
void RunViewportDebugApiTests();
void RunPhysicsSystemTests();
void RunReflectedComponentTests();
namespace NexusEngine::Tests { void RunAnimationStudioTests(); void RunNodeEditorTests(); void RunCurveDocumentTests(); }
#include "ContentBrowserTests.inl"
#include "WidgetGalleryTests.inl"
#include "EditorPluginLoaderTests.inl"
#include "EditorPluginServiceTests.inl"
#include "InspectorClipboardTests.inl"
#include "PropertyWidgetTests.inl"
#include "ViewportInteractionTests.inl"
#include "OutlinerAndDebugTests.inl"
namespace NexusEngine::Tests { void RunContentBrowserExtendedTests(); }
void RunPrefabWorldCommandTest();
void ViewportDebugOverlayTest() {
    Fixture f;
    ViewportTools tools{f.session, f.properties};
    LocalizationService text;
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 480};
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    ImGui::NewFrame();
    ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
    ImGuizmo::BeginFrame();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({640, 480});
    ImGui::Begin("Debug overlay");
    auto* draw = ImGui::GetWindowDrawList();
    const auto blank = draw->VtxBuffer.Size;
    tools.DrawDebugText(10, 30, 600, 400, text);
    assert(draw->VtxBuffer.Size == blank);
    auto state = tools.CaptureForReinstancing();
    auto& fields = std::get<ReflectionValue::Object>(state.data);
    fields.at("performanceStats") = ReflectionValue(true);
    tools.RestoreAfterReinstancing(state);
    for (int i = 0; i < 30; ++i) tools.RecordFrameTiming(1.f/60.f, .001f, .002f);
    tools.DrawDebugText(10, 30, 600, 400, text);
    assert(draw->VtxBuffer.Size > blank);
    const auto stats = draw->VtxBuffer.Size;
    bool cyanNearTop = false;
    for (int i = blank; i < stats; ++i) {
        const auto& vertex = draw->VtxBuffer[i];
        cyanNearTop |= vertex.col == IM_COL32(107,210,255,255) &&
            vertex.pos.x >= 10.f && vertex.pos.x < 110.f && vertex.pos.y >= 30.f && vertex.pos.y < 65.f;
    }
    assert(cyanNearTop);
    assert(f.session.GetLevel()->GetScene()->AddDebugText(1, 1, "Visible warning", {1,1,0,1}, 2));
    tools.DrawDebugText(10, 30, 600, 400, text);
    bool yellow = false;
    for (int i = stats; i < draw->VtxBuffer.Size; ++i)
        yellow |= draw->VtxBuffer[i].col == IM_COL32(255,255,0,255);
    assert(yellow);
    ImGui::End();
    ImGui::Render();
    ImGui::DestroyContext();
}

int main(int argc, char** argv) {
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
    if (argc == 2 && std::string_view(argv[1]) == "--editable-model-nodes") {
        EditableModelNodes();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--editor-plugin-loader") {
        EditorPluginLoaderIntegration();
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--editor-plugin-fixture") {
        EditorPluginFixtureIntegration(std::filesystem::absolute(argv[2]));
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--widget-gallery") {
        WidgetGalleryIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--animation-studio") {
        NexusEngine::Tests::RunAnimationStudioTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--node-editor") {
        NexusEngine::Tests::RunNodeEditorTests();
        PostProcessGraphTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--enhanced-input") {
        InputConfigurationPanelIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--material-custom-inputs-ui") {
        ContentBrowserIconTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--nested-level-open") {
        ContentBrowserNestedLevelOpenIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--content-browser-ui") {
        ContentBrowserViewIntegration();
        ContentBrowserResponsiveIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--content-browser-extended") {
        NexusEngine::Tests::RunContentBrowserExtendedTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--material-projection") {
        PrimitiveShapeTests();
        MaterialEditorLayoutAndDraftTests();
        NexusEngine::Tests::RunContentBrowserExtendedTests();
        std::cout << "PASS: Material projection and Content Browser.\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--prefab-drop") {
        ContentBrowserPrefabDropTest();
        return 0;
    }
    if(argc == 2 && std::string_view(argv[1]) == "--prefab") {
        ContentBrowserPrefabDropTest();
        PrefabEditorTransactions();
        PrefabThumbnailComposition();
        RunPrefabWorldCommandTest();
        return 0;
    }
    if(argc == 2 && std::string_view(argv[1]) == "--runtime-details") {
        RuntimePropertyEditing();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--viewport-debug") {
        RunViewportDebugApiTests();
        ViewportDebugOverlayTest();
        TerminalSuggestionTests();
        OutlinerAndDebugTests();
        std::cout << "PASS: viewport debug API and console toggles.\n";
        return 0;
    }
    if(argc == 2 && std::string_view(argv[1]) == "--physics") {
        RunPhysicsSystemTests();
        CollisionSettingsEditingTests();
        std::cout << "PASS: Physics system and collision settings.\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--outliner-debug") {
        OutlinerAndDebugTests();
        OutlinerRowScopeTests();
        std::cout << "PASS: Outliner folder persistence and debug console commands.\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--viewport-toolbar") {
        ViewportPreviewTests();
        ViewportPreviewOverlayTests();
        EditorToolbarTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--viewport-interactions") {
        Logger::Get().InitializeDefaultSinks();
        TemporaryViewportRestrictions();
        ViewportPickingAndValidation();
        ViewportInteractionTests();
        ViewportSceneGuidesTests();
        OutlinerRowScopeTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--model-thumbnail-material") {
        ModelThumbnailMaterialTests();
        PrefabThumbnailComposition();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--content-asset-batch") {
        ContentAssetBatchTests();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--content-health") {
        ContentHealthCheckIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--entity-asset-reveal") {
        Logger::Get().InitializeDefaultSinks();
        EntityAssetRevealIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--details-pin") {
        Logger::Get().InitializeDefaultSinks();
        DetailsPinIntegration();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--details-ui") {
        DetailsCategoryIntegration();
        ComponentBrowserIntegration();
        AxisWidgetInteraction();
        BoolWidgetInteraction();
        PropertyWidgetPreview();
        std::cout << "PASS: Details categories, Add/Remove, narrow layout and property interactions.\n";
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--details-widgets") {
        AxisWidgetInteraction();
        BoolWidgetInteraction();
        PropertyWidgetPreview();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--details-content-actions") {
        InspectorClipboardTests();
        ContentBrowserServiceTests();
        return 0;
    }
    EditableModelNodes();
    InspectorClipboardTests();
    try {
        std::cerr << "Running RunCurveDocumentTests\n" << std::flush;
        NexusEngine::Tests::RunCurveDocumentTests();
        WidgetGalleryIntegration();
        std::cerr << "Running RunNodeEditorTests\n" << std::flush;
        NexusEngine::Tests::RunNodeEditorTests();
        std::cerr << "Running RunAnimationStudioTests\n" << std::flush;
        NexusEngine::Tests::RunAnimationStudioTests();
    } catch(const std::exception& error) {
        std::cerr << "Animation Studio tests failed: " << error.what() << std::endl;
        return 1;
    }
    NexusEngine::Tests::RunContentBrowserExtendedTests();
    ContentBrowserServiceTests();
    ContentBrowserIconTests();
    ContentBrowserViewIntegration();
    ContentBrowserResponsiveIntegration();
    EntityAssetRevealIntegration();
    ContentAssetBatchTests();
    ContentHealthCheckIntegration();
    ModelThumbnailMaterialTests();
    PrefabThumbnailComposition();
    PostProcessGraphTests();
    RunReinstancingTests();
    RunGameRuntimeTests();
    RunReflectedComponentTests();
    ExecutionModeRouting();
    EditorToolbarTests();
    EditorTitleMenuTests();
    EditorToolbarSettingsTests();
    DisplayPreferencesPersistence();
    AxisWidgetInteraction();
    ComponentAndAssetEditing();
    RuntimePropertyEditing();
    SkyEntityEditing(); AnimationPlayerEditing();
    FixedAtmosphereEditing();
    FogComponentEditing();
    EntityConsoleTests();
    OutlinerAndDebugTests();
    TerminalSuggestionTests();
    PrimitiveShapeTests();
    StartupPathTests();
    DetailsCategoryIntegration();
    InputConfigurationPanelIntegration();
    OutputLogSearchAndCopy();
    ContentSourceCreationIntegration();
    ComponentBrowserIntegration();
    ComponentRemovalTransactions();
    AssetDropInteraction();
    GizmoWorldTransactions(); ImGuizmoInteraction();
    OffsetMeshGizmoInteraction();
    PropertyTransactions(); StructuralHistory();
    DeleteHierarchyHistory(); DocumentsAndPlay(); HistoryBoundsAndCommands(); LazyPanelLifecycle();
    TemporaryViewportRestrictions();
    ViewportPickingAndValidation();
    ColliderViewportTests();
    CollisionSettingsEditingTests();
    ViewportSceneGuidesTests();
    EnvironmentViewportIconsTests();
    ViewportPreviewTests(); ViewportPreviewOverlayTests();
    CameraFarPlaneWorldProjectionTests();
    ScriptDetachTransactions(); SourceAttachmentTransactions(); CacheAndWorkspaceIntegration();
    std::cout << "PASS: unified Details categories/header, component fallback/extensions, material source/undo/save, selection lifetime, offset-mesh pivot/rotation/scale, gizmo click capture over background, ImGuizmo mouse interaction, parent/multi-selection transforms, gizmo undo/cancel, component addition, asset round-trip/undo, model/texture variants, thumbnails, property transactions, rollback, structural undo, save protection, play isolation, history bounds, shortcuts, lazy panels, viewport picking, rotation/camera/light validation\n";
}
