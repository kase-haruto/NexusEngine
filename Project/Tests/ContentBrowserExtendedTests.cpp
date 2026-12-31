#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/ContentImportService.h"
#include "Editor/Services/ContentMutationService.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Editor/Services/MaterialGraphTextureDrop.h"
#include "Editor/Services/ContentBrowserState.h"
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Services/LocalizationService.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Graphics/Material/MaterialHlslSource.h"
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include "Graphics/Renderer/RenderScene.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include <cassert>
#include <fstream>
#include <thread>
#include <iostream>
#include <cstring>

namespace NexusEngine::Tests {
namespace {
void Put(const std::filesystem::path &file, std::string_view bytes) {
    std::filesystem::create_directories(file.parent_path());
    assert(WriteFileAtomically(file, std::string(bytes)));
}
template <class Predicate> bool Until(Predicate condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
} // namespace
void RunContentBrowserExtendedTests() {
    LocalizationService locale;
    assert(locale.Load(std::filesystem::absolute("Project/Resources/Editor/Localization")));
    locale.SetLanguage("ja");
    assert(locale.Text("menu.file") != "menu.file" && locale.Text("cb.import") != "cb.import");
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/ContentBrowserPhase2/Tests") / *uuid;
    const auto assets = root / "Assets", external = root / "External";
    std::filesystem::create_directories(assets);
    std::filesystem::create_directories(external);
    {
        // 同一サイズ・同一更新時刻でも外部同期された台帳の新しい参照先を使う。
        const auto registryRoot = root / "Registry";
        const auto registry = registryRoot / ".nexusassets.json";
        const std::string prefix = "{\"version\":1,\"assets\":{\"" + *uuid + "\":\"";
        Put(registryRoot / "a.txt", "a");
        Put(registryRoot / "b.txt", "b");
        Put(registry, prefix + "a.txt\"}}");
        const auto stamp = std::filesystem::last_write_time(registry);
        const auto first = ResolveAssetIdentity(registryRoot, "asset://" + *uuid);
        assert(first && first->filename() == "a.txt");
        Put(registry, prefix + "b.txt\"}}");
        std::filesystem::last_write_time(registry, stamp);
        const auto second = ResolveAssetIdentity(registryRoot, "asset://" + *uuid);
        assert(second && second->filename() == "b.txt");
    }
    {
        const auto engine = root / "EngineContent";
        const auto texture = engine / "Textures/Develop/Test.png";
        Put(texture, "test texture");
        const auto id = EnsureAssetIdentity(engine, texture);
        assert(id);
        AssetCatalog readOnly(engine, true);
        const auto existing = readOnly.StableReference(texture);
        assert(existing && *existing == *id);
        assert(!readOnly.Rename(texture, texture.parent_path() / "Other.png"));
        assert(ResolveRuntimeAssetReference(assets, engine, "engine://" + *id) == texture);
        assert(ResolveRuntimeAssetReference(assets, engine, *id) == texture);
        assert(ResolveRuntimeAssetReference(assets, engine, "Textures/Develop/Test.png") == texture);
        assert(!ResolveRuntimeAssetReference(assets, engine, "editor://Textures/Develop/Test.png"));
        assert(!ResolveRuntimeAssetReference(assets, engine, "engine://../External/Test.png"));
        Put(assets / "Textures/Develop/Test.png", "project texture");
        assert(ResolveRuntimeAssetReference(assets, engine, "project://Textures/Develop/Test.png") ==
               assets / "Textures/Develop/Test.png");

        // 保存と継承はContent Browserの実際のroot/ID発行経路を通す。
        AssetCatalog projectCatalog(assets);
        ContentBrowserServices service;
        service.AddRoot("Content", "Project Content", "content", projectCatalog);
        service.AddOwnedRoot("Engine", "Engine Content", "content", engine, true, false, true, false);
        const auto named = service.CreateMaterial(assets, "床材", "Blockout", {}, true);
        assert(named && *named == assets / L"床材.nxmat");
        assert(!service.CreateMaterial(assets, "床材", "StandardPBR", {}, true));
        assert(!std::filesystem::exists(assets / L"床材1.nxmat"));
        const auto base = service.CreateMaterial(assets, "Base", "Blockout");
        assert(base);
        const auto baseRef = service.Reference(*base);
        assert(baseRef && IsAssetIdentity(baseRef->reference));
        const auto instance = service.CreateMaterial(assets, "Variant", {}, baseRef->reference);
        assert(instance);
        const auto variantRef = service.Reference(*instance);
        assert(variantRef);
        const auto inherited = LoadMaterialAsset(assets, engine, variantRef->reference);
        assert(inherited && inherited->worldTileSize == 1 && inherited->surface.metallic == 0);
        const auto original = ContentMetadataProvider::Text(*instance);
        assert(original);
        const auto changes = "{\"version\":1,\"parent\":\"" + baseRef->reference +
            "\",\"parameters\":{\"roughness\":0.25,\"worldTileSize\":2}}";
        assert(SaveMaterialAsset(assets, engine, *instance, changes, &*original));
        const auto variant = LoadMaterialAsset(assets, engine, variantRef->reference);
        assert(variant && variant->surface.roughness == .25f && variant->worldTileSize == 2);
        const auto cycle = "{\"version\":1,\"parent\":\"" + variantRef->reference + "\"}";
        assert(!SaveMaterialAsset(assets, engine, *instance, cycle, &changes));
        assert(!SaveMaterialAsset(assets, engine, *instance, changes, &*original));
        assert(!SaveMaterialAsset(assets, engine, engine / "ReadOnly.nxmat", changes));
        assert(LoadMaterialAsset(assets, engine, variantRef->reference)->worldTileSize == 2);

        const auto png = std::filesystem::absolute("Project/EngineContent/Textures/Develop/Red/texture_01.png");
        std::filesystem::copy_file(png, assets / "Pbr.png");
        Put(assets / "Shared.nxpbrset", R"({"version":1,"parameters":{"occlusionTexture":"Pbr.png","metallicChannel":1}})");
        const std::string sceneDraft = R"({"version":1,"template":"Blockout","parameters":{"metallic":0.4,"projectionMode":"ObjectAligned","metallicChannel":3,"normalTexture":"Pbr.png","metallicRoughnessTexture":"Pbr.png","textureSet":"Shared.nxpbrset"}})";
        service.ApplyMaterialDraft(*base, sceneDraft);
        assert(service.appliedMaterialDrafts);
        const auto applied = LoadMaterialAsset(assets, engine, variantRef->reference, service.appliedMaterialDrafts.get());
        assert(applied && applied->surface.metallic == .4f && applied->surface.roughness == .25f && applied->objectAligned);
        assert(LoadMaterialAsset(assets, engine, variantRef->reference)->surface.metallic == 0.f);
        auto library = ModelAssetLibrary(std::make_shared<ModelAssetData>(), assets, {}, engine);
        library.SetMaterialDrafts(service.appliedMaterialDrafts);
        PrimitiveRenderItem renderItem{};
        renderItem.shape = PrimitiveShape::Cube;
        renderItem.materialAsset = variantRef->reference;
        const auto prepared = library.Resolve(ModelAssetLibrary::Request::FromItem(renderItem));
        assert(prepared && library.ApplyMaterial(renderItem) && library.FindRange(renderItem));
        const auto& slot = library.Snapshot().materials[prepared->materialBegin];
        assert(slot.textureChannels == 7 && renderItem.assetProjection[2] == 1.f);
        assert(!slot.normalImageData.empty() && !slot.metallicRoughnessImageData.empty() && !slot.occlusionImageData.empty());
        // 同一モデル・同一Slotでも、指定された範囲だけ独立した材質とTextureを持つ。
        auto partSource = std::make_shared<ModelAssetData>();
        partSource->materials.resize(1);
        partSource->meshes.resize(1);
        partSource->meshes[0].submeshes = {{0, 3, 0, 0}, {3, 3, 0, 0}};
        partSource->nodes.resize(1);
        partSource->nodes[0].meshIndices = {0};
        ModelAssetLibrary parts(partSource, assets, {}, engine);
        parts.SetMaterialDrafts(service.appliedMaterialDrafts);
        PrimitiveRenderItem partial{};
        partial.meshAsset = kStartupModelAssetReference;
        partial.submeshMaterials.emplace_back(SubmeshKey{0, 1}, variantRef->reference);
        // 消えた範囲の材質は存在しなくても有効な範囲へ影響しない。
        partial.submeshMaterials.emplace_back(SubmeshKey{0, 99}, "Missing.nxmat");
        const auto partRange = parts.Resolve(ModelAssetLibrary::Request::FromItem(partial));
        assert(partRange && parts.FindRange(partial) && partRange->resolvedSubmeshes);
        const auto& partSnapshot = parts.Snapshot();
        const auto& spans = partSnapshot.meshes[partRange->meshBegin].submeshes;
        assert(partSnapshot.meshes[0].submeshes[1].materialSlot == 0);
        assert(spans[0].materialSlot == partRange->materialBegin && spans[1].materialSlot != spans[0].materialSlot);
        const auto& appliedPart = partSnapshot.materials[spans[1].materialSlot];
        assert(appliedPart.metallicFactor == .4f && !appliedPart.normalImageData.empty());
        {
            ModelAssetLibrary whole(partSource, assets, {}, engine);
            whole.SetMaterialDrafts(service.appliedMaterialDrafts);
            auto full = partial;
            full.submeshMaterials = {{{0, 0}, variantRef->reference}, {{0, 1}, variantRef->reference}};
            const auto range = whole.Resolve(ModelAssetLibrary::Request::FromItem(full));
            assert(range && range->resolvedSubmeshes && range->resolvedSubmeshes->size() == 1);
            const auto& allSpans = whole.Snapshot().meshes[range->meshBegin].submeshes;
            assert(allSpans[0].materialSlot == allSpans[1].materialSlot &&
                allSpans[0].materialSlot != range->materialBegin);
        }
        const auto beforeDraft = parts.Revision();
        auto unrelated = std::make_shared<MaterialDrafts>(*service.appliedMaterialDrafts);
        (*unrelated)[assets / "Other.nxmat"] = sceneDraft;
        parts.SetMaterialDrafts(unrelated);
        assert(parts.Resolve(ModelAssetLibrary::Request::FromItem(partial)));
        assert(parts.Revision() == beforeDraft);
        parts.SetMaterialDrafts(nullptr);
        assert(parts.Revision() != beforeDraft);
        service.ApplyMaterialDraft(*base, std::nullopt);
        assert(!service.appliedMaterialDrafts);

        PrimitiveRenderComponent first, second;
        first.materialAsset = second.materialAsset = variantRef->reference;
        const auto token = first.CreateDynamicMaterial();
        DynamicMaterialValues values;
        values.emissive = std::array{1.f, 2.f, 3.f};
        assert(first.SetDynamicMaterial(token, values) && first.GetDynamicMaterial()->emissive == values.emissive);
        assert(!second.GetDynamicMaterial() && first.material.emissive[0] == 0.f);
        values.roughness = 2.f;
        assert(!first.SetDynamicMaterial(token, values));
        const auto replacement = first.CreateDynamicMaterial();
        assert(token != replacement && !first.GetDynamicMaterial(token));
        assert(first.ReleaseDynamicMaterial(replacement) && !first.GetDynamicMaterial());

        const auto graphFile = assets / "Graph.nxmat";
        const std::string graph = R"({"version":1,"template":"Unlit","parameters":{"alphaMode":"Mask","alphaCutoff":0.3},"graph":{"nodes":[{"id":1,"type":"Color","value":[1,0.5,0,1]},{"id":2,"type":"Scalar","value":0.5},{"id":3,"type":"Multiply","a":1,"b":2}],"outputs":{"baseColor":3,"roughness":2}}})";
        assert(SaveMaterialAsset(assets, engine, graphFile, graph));
        // 古いキャッシュを隣に残しても生成ソースを優先する。
        Put(assets / "Graph.nxmat.graph.ps.dxil", "DXBCstale");
        Put(assets / "Graph.nxmat.graph.ps.dxil.sha256", std::string(64, '0'));
        const auto graphAsset = LoadMaterialAsset(assets, engine, "Graph.nxmat");
        assert(graphAsset && graphAsset->graphProgram && graphAsset->graphProgram->cookedPixel.empty());
        assert(graphAsset && graphAsset->unlit && graphAsset->alphaCutoff == .3f && !graphAsset->alphaBlend);
        assert(graphAsset->surface.baseColor[1] == .25f && graphAsset->surface.roughness == .5f);
        Put(assets / "GraphThumbnail.nxmattemplate", "{\"version\":1,\"material\":" + graph + "}");
        const auto templatePreview = LoadMaterialAsset(assets, engine, "GraphThumbnail.nxmattemplate");
        assert(templatePreview && templatePreview->graphProgram && templatePreview->unlit);
        assert(templatePreview->surface.baseColor == graphAsset->surface.baseColor);
        Put(assets / "InvalidThumbnail.nxmattemplate", "{\"version\":1}");
        assert(!LoadMaterialAsset(assets, engine, "InvalidThumbnail.nxmattemplate"));
        const std::string parameterGraph = R"({"version":1,"template":"StandardPBR","parameters":{"roughness":0.3},"graph":{"nodes":[{"id":1,"type":"Parameter","property":"roughness"},{"id":2,"type":"Parameter","property":"roughness"},{"id":3,"type":"Add","a":1,"b":2}],"outputs":{"roughness":3,"metallic":1}}})";
        const auto evaluated = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", parameterGraph);
        assert(evaluated && evaluated->surface.roughness == .6f && evaluated->surface.metallic == .3f);
        const auto source = GenerateMaterialGraphHlsl(parameterGraph);
        assert(source && source->find("node_1 + node_2") != std::string::npos);
        const auto dxil = ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *source});
        assert(dxil && !dxil->empty());
        const std::string attributes = R"({"version":1,"template":"StandardPBR","graph":{"functions":{"Half":{"nodes":[{"id":1,"type":"Scalar","value":0.5}],"result":1}},"nodes":[{"id":1,"type":"Function","function":"Half"},{"id":2,"type":"Scalar","value":0},{"id":3,"type":"MakeAttributes","fields":{"roughness":1}},{"id":4,"type":"MakeAttributes","fields":{"roughness":2}},{"id":5,"type":"BlendAttributes","a":3,"b":4,"weight":1}],"outputs":{"attributes":5}}})";
        const auto layered = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", attributes);
        assert(layered && layered->surface.roughness == .25f);
        const auto generated = GenerateMaterialGraphHlsl(attributes);
        assert(generated && generated->find("lerp(") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *generated}).has_value());
        const std::string brokenAttributes = R"({"version":1,"template":"StandardPBR","graph":{"nodes":[{"id":1,"type":"Scalar","value":0.25},{"id":2,"type":"MakeAttributes","fields":{"roughness":1}},{"id":3,"type":"BreakAttributes","property":"roughness","a":2}],"outputs":{"roughness":3}}})";
        const auto extracted = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", brokenAttributes);
        assert(extracted && extracted->surface.roughness == .25f);
        const auto extractedSource = GenerateMaterialGraphHlsl(brokenAttributes);
        assert(extractedSource && ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl",
            .targetProfile = L"lib_6_6", .sourceText = *extractedSource}).has_value());
        const std::string surfaceAttributes = R"({"version":1,"template":"StandardPBR","graph":{"nodes":[{"id":1,"type":"Scalar","value":0.5},{"id":2,"type":"WorldNormal"},{"id":3,"type":"MakeAttributes","fields":{"normal":2,"ambientOcclusion":1,"opacity":1}},{"id":4,"type":"MakeAttributes","fields":{}},{"id":5,"type":"BlendAttributes","a":3,"b":4,"weight":1},{"id":6,"type":"BreakAttributes","property":"ambientOcclusion","a":5}],"outputs":{"attributes":5,"roughness":6}}})";
        const auto blended = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", surfaceAttributes);
        assert(blended && blended->graphProgram->outputMask == (4 | 16 | 32 | 64) &&
            blended->surface.roughness == .75f && blended->surface.baseColor[3] == 1.f);
        const auto blendedSource = GenerateMaterialGraphHlsl(surfaceAttributes);
        assert(blendedSource && blendedSource->find("rsqrt") != std::string::npos && ShaderCompiler{}.Compile(
            {.sourcePath = L"MaterialGraph.hlsl", .targetProfile = L"lib_6_6", .sourceText = *blendedSource}).has_value());
        const std::string exposed = R"({"version":1,"template":"StandardPBR","graph":{"parameters":{"finish":{"default":0.65}},"nodes":[{"id":1,"type":"PublicParameter","parameter":"finish"}],"outputs":{"roughness":1}}})";
        assert(SaveMaterialAsset(assets, engine, assets / "Exposed.nxmat", exposed));
        const std::string instanceValues = R"({"version":1,"parent":"Exposed.nxmat","parameters":{"graphValues":{"finish":0.3}}})";
        assert(SaveMaterialAsset(assets, engine, assets / "ExposedChild.nxmatinstance", instanceValues));
        const auto inheritedValue = LoadMaterialAsset(assets, engine, "ExposedChild.nxmatinstance");
        assert(inheritedValue && inheritedValue->surface.roughness == .3f);
        const std::string controlled = R"({"version":1,"template":"StandardPBR","parameters":{"graphValues":{"wear":0.7}},"graph":{"parameters":{"wear":{"type":"Float","default":0.6,"referenceName":"WearFactor","group":"Surface","order":2,"min":0,"max":0.5,"exposeToInstance":false,"exposeToParameters":false}},"nodes":[{"id":1,"type":"PublicParameter","parameter":"wear"}],"outputs":{"roughness":1}}})";
        assert(SaveMaterialAsset(assets, engine, assets / "Controlled.nxmat", controlled));
        const auto metadata = EvaluateMaterialDraft(assets, engine, "ControlledChild.nxmatinstance",
            R"({"version":1,"parent":"Controlled.nxmat","parameters":{"graphValues":{"wear":0.2}}})");
        assert(metadata && metadata->surface.roughness == .7f && metadata->publicValues.front().referenceName == "WearFactor" &&
            !metadata->publicValues.front().exposeToParameters && !metadata->publicValues.front().exposeToInstance);
        const auto duplicateName = R"({"version":1,"template":"StandardPBR","graph":{"parameters":{"first":{"default":0.1,"referenceName":"Common"},"second":{"default":0.2,"referenceName":"Common"}},"nodes":[],"outputs":{}}})";
        assert(!EvaluateMaterialDraft(assets, engine, "Graph.nxmat", duplicateName));
        const auto obsoleteOverride = EvaluateMaterialDraft(assets, engine, "ObsoleteChild.nxmatinstance",
            R"({"version":1,"parent":"Exposed.nxmat","parameters":{"graphValues":{"finish":[1,1,1,1]}}})");
        assert(obsoleteOverride && obsoleteOverride->surface.roughness == .65f);
        const auto exposedParent = LoadMaterialAsset(assets, engine, "Exposed.nxmat");
        assert(exposedParent && exposedParent->graphProgram->pixelSource == inheritedValue->graphProgram->pixelSource);
        assert(inheritedValue->graphProgram->parameters.front()[0] == .3f);
        const std::string staticVariant = R"({"version":1,"template":"StandardPBR","graph":{"parameters":{"alternate":{"default":false}},"nodes":[{"id":1,"type":"Scalar","value":0.25},{"id":2,"type":"Scalar","value":0.75},{"id":3,"type":"StaticSwitch","parameter":"alternate","a":1,"b":2}],"outputs":{"roughness":3}}})";
        assert(SaveMaterialAsset(assets, engine, assets / "Variant.nxmat", staticVariant));
        assert(SaveMaterialAsset(assets, engine, assets / "VariantChild.nxmatinstance",
            R"({"version":1,"parent":"Variant.nxmat","parameters":{"graphValues":{"alternate":true}}})"));
        const auto variantParent = LoadMaterialAsset(assets, engine, "Variant.nxmat");
        const auto variantChild = LoadMaterialAsset(assets, engine, "VariantChild.nxmatinstance");
        assert(variantParent && variantChild && variantParent->surface.roughness == .75f && variantChild->surface.roughness == .25f);
        assert(variantParent->graphProgram->pixelSource != variantChild->graphProgram->pixelSource);
        const std::string functionInput = R"({"version":1,"template":"StandardPBR","graph":{"functions":{"Product":{"nodes":[{"id":1,"type":"FunctionInput","index":0},{"id":2,"type":"FunctionInput","index":1},{"id":3,"type":"Multiply","a":1,"b":2}],"result":3}},"nodes":[{"id":1,"type":"Scalar","value":0.5},{"id":2,"type":"Scalar","value":0.4},{"id":3,"type":"Function","function":"Product","a":1,"b":2}],"outputs":{"roughness":3}}})";
        const auto functionValue = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", functionInput);
        assert(functionValue && functionValue->surface.roughness == .2f);
        const auto functionSource = GenerateMaterialGraphHlsl(functionInput);
        assert(functionSource && functionSource->find("node_3_1 = node_1") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *functionSource}).has_value());
        std::ofstream(assets / "Multi.nxmatfunc") <<
            R"({"version":1,"inputs":{"value":{"type":"Float","default":0.4}},"nodes":[{"id":1,"type":"FunctionInput","name":"value"},{"id":2,"type":"Multiply","a":1,"b":1}],"outputs":{"asIs":{"type":"Float","node":1},"squared":{"type":"Float","node":2}}})";
        const std::string referenced = R"({"version":1,"template":"StandardPBR","graph":{"nodes":[{"id":1,"type":"Function","function":"Multi.nxmatfunc","output":"asIs"},{"id":2,"type":"Scalar","value":0.5},{"id":3,"type":"Function","function":"Multi.nxmatfunc","arguments":{"value":2},"output":"squared"}],"outputs":{"metallic":1,"roughness":3}}})";
        const auto referencedValue = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", referenced);
        assert(referencedValue && referencedValue->surface.metallic == .4f && referencedValue->surface.roughness == .25f);
        assert(referencedValue->graphProgram->externalSources.size() == 1);
        const std::string custom = R"({"version":1,"template":"Unlit","graph":{"nodes":[{"id":1,"type":"Color","value":[0.1,0.2,0.3,1.0]},{"id":2,"type":"CustomHlsl","a":1,"source":"CustomMaterial.hlsl","aName":"color","aType":"float3","outputType":"float3","functionName":"ScaleColor","stage":"Pixel","fallback":[0.1,0.2,0.3,1.0]}],"outputs":{"emissive":2}}})";
        std::ofstream(assets / "CustomMaterial.hlsl") << "return color * 2.0;";
        // The source used by the open action is also the compiler's reference resolver.
        const auto shaderPath = std::filesystem::canonical(assets / "CustomMaterial.hlsl");
        const auto shader = ResolveMaterialHlslSource(assets, engine, "CustomMaterial.hlsl");
        assert(shader && *shader == shaderPath);
        const auto projectShader = ResolveMaterialHlslSource(assets, engine, "project://CustomMaterial.hlsl");
        assert(projectShader && *projectShader == shaderPath);
        const auto shaderIdentity = EnsureAssetIdentity(assets, shaderPath);
        assert(shaderIdentity);
        const auto identifiedShader = ResolveMaterialHlslSource(assets, engine, *shaderIdentity);
        assert(identifiedShader && *identifiedShader == shaderPath);
        Put(engine / "EngineCustom.hlsl", "return a;");
        const auto engineShader = std::filesystem::canonical(engine / "EngineCustom.hlsl");
        const auto engineRelative = ResolveMaterialHlslSource(assets, engine, "EngineCustom.hlsl", true);
        const auto enginePrefixed = ResolveMaterialHlslSource(assets, engine, "engine://EngineCustom.hlsl");
        assert(engineRelative && *engineRelative == engineShader);
        assert(enginePrefixed && *enginePrefixed == engineShader);
        assert(!ResolveMaterialHlslSource(assets, engine, "project://CustomMaterial.hlsl", true));
        assert(!ResolveMaterialHlslSource(assets, engine, "editor://CustomMaterial.hlsl"));
        assert(!ResolveMaterialHlslSource(assets, engine, ""));
        assert(!ResolveMaterialHlslSource(assets, engine, "Missing.hlsl"));
        assert(!ResolveMaterialHlslSource(assets, engine, "Multi.nxmatfunc"));
        assert(!ResolveMaterialHlslSource(assets, engine, AssetCatalog::Utf8(shaderPath)));
        assert(!ResolveMaterialHlslSource(assets, engine, "../Outside.hlsl"));
        std::filesystem::create_directory(assets / "Directory.hlsl");
        assert(!ResolveMaterialHlslSource(assets, engine, "Directory.hlsl"));
        Put(assets / "Empty.hlsl", "");
        assert(ResolveMaterialHlslSource(assets, engine, "Empty.hlsl")); // Open to repair, even before compile succeeds.
        auto emptyShader = custom;
        const auto sourcePosition = emptyShader.find("CustomMaterial.hlsl");
        assert(sourcePosition != std::string::npos);
        emptyShader.replace(sourcePosition, std::string("CustomMaterial.hlsl").size(), "Empty.hlsl");
        assert(!GenerateMaterialGraphHlsl(emptyShader, assets, engine));
        const auto customAsset = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", custom);
        assert(customAsset && customAsset->graphProgram->pixelSource.find("node_2_ScaleColor") != std::string::npos);
        const auto customSource = GenerateMaterialGraphHlsl(custom, assets, engine);
        assert(customSource && ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl",
            .targetProfile = L"lib_6_6", .sourceText = *customSource}));
        std::ofstream(assets / "CustomMaterial.hlsl", std::ios::trunc) << "return color * 3.0;";
        const auto changedSource = GenerateMaterialGraphHlsl(custom, assets, engine);
        assert(changedSource && *changedSource != *customSource);
        const std::string sampleGraph = R"({"version":1,"template":"StandardPBR","graph":{"nodes":[{"id":1,"type":"TextureObject","map":"MetallicRoughness"},{"id":2,"type":"TextureCoordinate"},{"id":3,"type":"TextureSample","a":1,"b":2},{"id":4,"type":"OneMinus","a":3},{"id":5,"type":"WorldNormal"},{"id":6,"type":"Split","a":4,"components":"x"}],"outputs":{"normal":5,"ambientOcclusion":6}}})";
        const auto sampleSource = GenerateMaterialGraphHlsl(sampleGraph);
        assert(sampleSource && ShaderCompiler{}.Compile({.sourcePath = L"MaterialGraph.hlsl",
            .targetProfile = L"lib_6_6", .sourceText = *sampleSource}));
        const std::string cycleGraph = R"({"version":1,"template":"Unlit","graph":{"nodes":[{"id":1,"type":"Multiply","a":2},{"id":2,"type":"Add","b":1}],"outputs":{"baseColor":1}}})";
        assert(!SaveMaterialAsset(assets, engine, graphFile, cycleGraph, &graph));
        const auto inactiveCycle = R"({"graph":{"nodes":[{"id":1,"type":"Scalar","value":1},{"id":2,"type":"StaticSwitch","condition":true,"a":1,"b":3},{"id":3,"type":"Add","a":2}],"outputs":{"roughness":2}}})";
        assert(!GenerateMaterialGraphHlsl(inactiveCycle));
        const auto wrongResource = R"({"graph":{"nodes":[{"id":1,"type":"Sampler"},{"id":2,"type":"TextureSample","a":1}],"outputs":{"baseColor":2}}})";
        assert(!GenerateMaterialGraphHlsl(wrongResource));
        const auto mismatchedVectors = R"({"graph":{"nodes":[{"id":1,"type":"TextureCoordinate"},{"id":2,"type":"WorldNormal"},{"id":3,"type":"Add","a":1,"b":2}],"outputs":{"baseColor":3}}})";
        assert(!GenerateMaterialGraphHlsl(mismatchedVectors));
        const auto inferredFunction = R"({"graph":{"functions":{"Pass":{"nodes":[{"id":1,"type":"FunctionInput","index":0}],"result":1}},"nodes":[{"id":1,"type":"TextureCoordinate"},{"id":2,"type":"Function","function":"Pass","a":1}],"outputs":{"uvOffset":2}}})";
        assert(GenerateMaterialGraphHlsl(inferredFunction));
        auto wrongFunctionOutput = std::string(inferredFunction);
        wrongFunctionOutput.replace(wrongFunctionOutput.find("uvOffset"), 8, "roughness");
        assert(!GenerateMaterialGraphHlsl(wrongFunctionOutput));
        const auto invalidFunctionBody = R"({"graph":{"functions":{"Mixed":{"nodes":[{"id":1,"type":"FunctionInput","index":0},{"id":2,"type":"WorldNormal"},{"id":3,"type":"Add","a":1,"b":2}],"result":3}},"nodes":[{"id":1,"type":"TextureCoordinate"},{"id":2,"type":"Function","function":"Mixed","a":1}],"outputs":{}}})";
        assert(!GenerateMaterialGraphHlsl(invalidFunctionBody));
        const auto typedConstants = R"({"graph":{"nodes":[{"id":1,"type":"Float2","value":[0.25,-0.5]},{"id":2,"type":"Float2","value":[0,0]},{"id":3,"type":"Boolean","value":true},{"id":4,"type":"Branch","a":1,"b":2,"weight":3}],"outputs":{"uvOffset":4}}})";
        assert(GenerateMaterialGraphHlsl(typedConstants));
        auto invalidBoolean = std::string(typedConstants);
        invalidBoolean.replace(invalidBoolean.find("\"uvOffset\":4"), 12, "\"roughness\":3");
        assert(!GenerateMaterialGraphHlsl(invalidBoolean));
        const auto resourceFunction = R"({"graph":{"functions":{"Sample":{"inputs":{"tex":{"type":"Texture2D"}},"outputs":{"color":{"type":"Float4","node":2}},"nodes":[{"id":1,"type":"FunctionInput","name":"tex"},{"id":2,"type":"TextureSample","a":1}]}},"nodes":[{"id":1,"type":"TextureObject","map":"Normal"},{"id":2,"type":"Function","function":"Sample","arguments":{"tex":1}}],"outputs":{"baseColor":2}}})";
        const auto resourceSource = GenerateMaterialGraphHlsl(resourceFunction);
        assert(resourceSource && resourceSource->find("graphTextures[1]") != std::string::npos);
        const auto routedResource = R"({"graph":{"functions":{"Route":{"inputs":{"tex":{"type":"Texture2D"}},"outputs":{"tex":{"type":"Texture2D","node":1}},"nodes":[{"id":1,"type":"FunctionInput","name":"tex"}]}},"nodes":[{"id":1,"type":"TextureObject","map":"Emissive"},{"id":2,"type":"Function","function":"Route","arguments":{"tex":1}},{"id":3,"type":"TextureSample","a":2}],"outputs":{"baseColor":3}}})";
        const auto routedSource = GenerateMaterialGraphHlsl(routedResource);
        assert(routedSource && routedSource->find("graphTextures[3]") != std::string::npos);
        const auto publicResources = R"({"graph":{"parameters":{"map":{"type":"Texture2D","default":""},"sampling":{"type":"Sampler","default":"LinearRepeat"}},"nodes":[{"id":1,"type":"TextureObject","parameter":"map"},{"id":2,"type":"Sampler","parameter":"sampling"},{"id":3,"type":"TextureSample","a":1,"weight":2}],"outputs":{"baseColor":3}}})";
        const auto resourcePixel = GenerateMaterialGraphPixelHlsl(publicResources);
        assert(resourcePixel && resourcePixel->find("Load(graphDataOffset + 0)") != std::string::npos &&
            resourcePixel->find("Load(graphDataOffset + 16)") != std::string::npos);
        {
            using Json = nlohmann::json;
            auto doc = Json::parse(R"({"graph":{"nodes":[{"id":1,"type":"TextureSample"},{"id":2,"type":"TextureSample"},{"id":3,"type":"Add","a":1,"b":2}],"outputs":{"baseColor":3}}})");
            auto& droppedGraph = doc["graph"];
            auto& a = droppedGraph["nodes"][0];
            auto& b = droppedGraph["nodes"][1];
            assert(UI::BindDroppedMaterialTexture(droppedGraph, a, "Textures/Brick.png"));
            assert(UI::BindDroppedMaterialTexture(droppedGraph, b, "Textures/Grass.png"));
            assert(UI::BindDroppedMaterialTexture(droppedGraph, a, "Textures/Stone.png"));
            assert(UI::DroppedMaterialTexture(droppedGraph, a) == "Textures/Stone.png");
            assert(UI::DroppedMaterialTexture(droppedGraph, b) == "Textures/Grass.png");
            assert(droppedGraph["parameters"].size() == 2);
            const auto pixel = GenerateMaterialGraphPixelHlsl(doc.dump());
            assert(pixel && pixel->find("Load(graphDataOffset + 0)") != std::string::npos &&
                pixel->find("Load(graphDataOffset + 16)") != std::string::npos);
            UI::ClearDroppedMaterialTexture(droppedGraph, a);
            assert(UI::DroppedMaterialTexture(droppedGraph, a).empty() && droppedGraph["parameters"].size() == 1);
            b["a"] = 1;
            assert(!UI::BindDroppedMaterialTexture(droppedGraph, b, "Textures/Other.png"));
        }
        {
            constexpr auto previewGraph = R"({"graph":{"nodes":[{"id":1,"type":"TextureCoordinate"},{"id":2,"type":"SimpleNoise","a":1},{"id":3,"type":"Color","value":[0.25,0.5,1,1]},{"id":4,"type":"WorldPosition"}],"outputs":{}}})";
            const auto uv = PreviewMaterialGraphNode(previewGraph, 1, 8);
            const auto noise = PreviewMaterialGraphNode(previewGraph, 2, 8);
            const auto color = PreviewMaterialGraphNode(previewGraph, 3, 8);
            const std::array<float, 4> expected{.25f, .5f, 1.f, 1.f};
            assert(uv && uv->size() == 64 && uv->front()[0] != uv->back()[0]);
            assert(noise && noise->front()[0] != noise->back()[0]);
            assert(color && color->front() == expected && color->back() == expected);
            assert(!PreviewMaterialGraphNode(previewGraph, 4, 8));
            assert(!PreviewMaterialGraphNode(previewGraph, 3, 33));
        }

        // 新しい順序付き入力は3個以上・全数値幅・未接続0に対応し、旧A/Bの式はそのまま。
        const auto legacyExpression = R"({"graph":{"nodes":[{"id":1,"type":"Scalar","value":0.25},{"id":2,"type":"Scalar","value":0.5},{"id":3,"type":"CustomHlsl","a":1,"b":2,"expression":"a + b","fallback":0.75}],"outputs":{"baseColor":3}}})";
        const auto legacySource = GenerateMaterialGraphHlsl(legacyExpression);
        assert(legacySource && legacySource->find("const float4 a = node_1; const float4 b = node_2;") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"LegacyCustom.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *legacySource}));
        using Json = nlohmann::json;
        const auto structured = Json::parse(R"({
            "version":1,"template":"StandardPBR",
            "graph":{"nodes":[
                {"id":1,"type":"Scalar","value":0.25},
                {"id":2,"type":"Float2","value":[0.1,0.2]},
                {"id":3,"type":"Float3","value":[0.3,0.4,0.5]},
                {"id":4,"type":"TextureSample","map":"BaseColor"},
                {"id":5,"type":"CustomHlsl","customInputs":[
                    {"id":27,"name":"gain","type":"float","node":1},
                    {"id":2,"name":"coords","type":"float2","node":2},
                    {"id":42,"name":"direction","type":"float3","node":3},
                    {"id":7,"name":"texel","type":"float4","node":4},
                    {"id":12,"name":"unsetValue","type":"float4"}
                ],"functionName":"Dynamic","outputType":"float4",
                "body":"return float4(gain + coords.x, direction.y, texel.z, unsetValue.w);",
                "rayBody":"return float4(gain, coords.x, direction.y, texel.z);",
                "fallback":[0.2,0.3,0.4,1.0]}
            ],"outputs":{"baseColor":5}}})");
        const auto signature = "float4 node_5_Dynamic(float gain, float2 coords, float3 direction, float4 texel, float4 unsetValue, float2 uv, float3 normal, float3 view, float time)";
        const auto compiled = GenerateMaterialGraphHlsl(structured.dump(), assets, engine);
        assert(compiled && compiled->find(signature) != std::string::npos &&
            compiled->find("node_5_Dynamic(node_1.x, node_2.xy, node_3.xyz, node_4, (0.0f).xxxx, uv, normal, view, time)") != std::string::npos);
        // 同一helperを実DXCでRaster/DXR双方のマクロ条件でコンパイルする。
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredCustom.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *compiled}));
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredCustomRay.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = "#define NEXUS_GRAPH_RAY\n" + *compiled}));
        const auto fallbackValue = EvaluateMaterialDraft(assets, engine, "Graph.nxmat", structured.dump());
        assert(fallbackValue && fallbackValue->surface.baseColor == (std::array<float, 4>{.2f, .3f, .4f, 1.f}));


        // 旧A/Bの明示的なfloat4→float3 swizzleを新しいnamed inputへ移しても意味を保つ。
        auto migration = Json::parse(R"({"graph":{"nodes":[{"id":1,"type":"Color","value":[0.1,0.2,0.3,1]},{"id":2,"type":"CustomHlsl","a":1,"aName":"tint","aType":"float3","body":"return tint;","outputType":"float3","fallback":[0.1,0.2,0.3,1]}],"outputs":{"emissive":2}}})");
        const auto beforeMigration = GenerateMaterialGraphHlsl(migration.dump());
        assert(beforeMigration && beforeMigration->find("node_2_Evaluate(node_1.xyz, ") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"LegacyCustomFloat3.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *beforeMigration}));
        auto& migrationNode = migration["graph"]["nodes"][1];
        migrationNode["customInputs"] = Json::array({{{"id", 1}, {"name", "tint"}, {"type", "float3"}, {"node", 1}}});
        migrationNode.erase("a");
        migrationNode.erase("aName");
        migrationNode.erase("aType");
        const auto afterMigration = GenerateMaterialGraphHlsl(migration.dump());
        assert(afterMigration && afterMigration->find("node_2_Evaluate(node_1.xyz, uv, normal, view, time)") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredMigratedFloat3.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *afterMigration}));

        // TextureSample RGBAからRGBへ安全に狭め、Scalarは従来のfloat4保持表現によりbroadcastできる。
        auto converted = structured;
        auto& convertedInputs = converted["graph"]["nodes"][4]["customInputs"];
        convertedInputs[2]["node"] = 1;
        convertedInputs[3]["type"] = "float3";
        const auto convertedSource = GenerateMaterialGraphHlsl(converted.dump());
        assert(convertedSource && convertedSource->find("node_5_Dynamic(node_1.x, node_2.xy, node_1.xyz, node_4.xyz") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredCustomConversion.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *convertedSource}));

        auto reordered = structured;
        auto& reorderedInputs = reordered["graph"]["nodes"][4]["customInputs"];
        std::swap(reorderedInputs[0], reorderedInputs[2]);
        reorderedInputs[2]["name"] = "newGain";
        reordered["graph"]["nodes"][4]["body"] = "return float4(newGain + coords.x, direction.y, texel.z, unsetValue.w);";
        reordered["graph"]["nodes"][4]["rayBody"] = "return float4(newGain, coords.x, direction.y, texel.z);";
        const auto reorderedSource = GenerateMaterialGraphHlsl(reordered.dump());
        assert(reorderedSource && reorderedSource->find("float3 direction, float2 coords, float newGain") != std::string::npos &&
            reorderedSource->find("node_5_Dynamic(node_3.xyz, node_2.xy, node_1.x, node_4") != std::string::npos);
        assert(reorderedInputs[2]["id"] == 27 && reorderedInputs[2]["node"] == 1);

        // inline式も新形式の型付きhelper。空arrayの引数リストには余分な区切りを出さない。
        auto inlineExpression = structured;
        auto& inlineNode = inlineExpression["graph"]["nodes"][4];
        inlineNode.erase("body");
        inlineNode["expression"] = "float4(gain, coords.x, direction.y, texel.z)";
        const auto inlineSource = GenerateMaterialGraphHlsl(inlineExpression.dump());
        assert(inlineSource && inlineSource->find(signature) != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredExpression.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *inlineSource}));
        const auto noInputs = R"({"graph":{"nodes":[{"id":1,"type":"CustomHlsl","customInputs":[],"body":"return time;","outputType":"float","fallback":0}],"outputs":{"roughness":1}}})";
        const auto noInputSource = GenerateMaterialGraphHlsl(noInputs);
        assert(noInputSource && noInputSource->find("float node_1_Evaluate(float2 uv, float3 normal, float3 view, float time)") != std::string::npos);
        assert(ShaderCompiler{}.Compile({.sourcePath = L"StructuredEmpty.hlsl", .targetProfile = L"lib_6_6",
            .sourceText = *noInputSource}));

        // 外部Raster/Ray本体・保存済みID順の往復、依存sourceの追跡も既存経路を利用。
        auto externalStructuredGraph = structured;
        auto& externalNode = externalStructuredGraph["graph"]["nodes"][4];
        Put(assets / "DynamicRaster.hlsl", externalNode.at("body").get<std::string>());
        Put(assets / "DynamicRay.hlsl", externalNode.at("rayBody").get<std::string>());
        externalNode.erase("body");
        externalNode.erase("rayBody");
        externalNode["source"] = "DynamicRaster.hlsl";
        externalNode["raySource"] = "DynamicRay.hlsl";
        const auto externalFile = assets / "DynamicCustom.nxmat";
        assert(SaveMaterialAsset(assets, engine, externalFile, externalStructuredGraph.dump()));
        const auto saved = ContentMetadataProvider::Text(externalFile);
        assert(saved && Json::parse(*saved)["graph"]["nodes"][4]["customInputs"] == externalNode["customInputs"]);
        const auto loaded = LoadMaterialAsset(assets, engine, "DynamicCustom.nxmat");
        assert(loaded && loaded->graphProgram && loaded->graphProgram->externalSources.size() == 2);
        const auto externalSource = GenerateMaterialGraphHlsl(externalStructuredGraph.dump(), assets, engine);
        assert(externalSource && *externalSource == *compiled);

        // 出力未接続も含め、構造・重複・予約名・値型・missing・cycleをCPU/Shaderの前段で拒否。
        const auto reject = [&](const auto& mutate) {
            auto invalid = structured;
            mutate(invalid["graph"], invalid["graph"]["nodes"][4]);
            invalid["graph"]["outputs"] = Json::object();
            assert(!GenerateMaterialGraphHlsl(invalid.dump()));
            assert(!EvaluateMaterialDraft(assets, engine, "Graph.nxmat", invalid.dump()));
        };
        reject([](Json&, Json& node) { node["customInputs"][1]["id"] = 27; });
        reject([](Json&, Json& node) { node["customInputs"][1]["name"] = "gain"; });
        reject([](Json&, Json& node) { node["customInputs"][1]["name"] = "uv"; });
        reject([](Json&, Json& node) { node["customInputs"][1]["name"] = "float4"; });
        reject([](Json&, Json& node) { node["customInputs"][1]["name"] = "bad-name"; });
        reject([](Json&, Json& node) { node["customInputs"][1]["type"] = "Texture2D"; });
        reject([](Json&, Json& node) { node["customInputs"][1]["node"] = 999; });
        reject([](Json&, Json& node) { node["customInputs"][1]["node"] = 5; });
        reject([](Json&, Json& node) { node["customInputs"][1]["node"] = 0; });
        reject([](Json&, Json& node) { node["customInputs"][2]["node"] = 2; });
        reject([](Json& graph, Json&) { graph["nodes"][3]["type"] = "TextureObject"; });
        reject([](Json& graph, Json&) { graph["nodes"][3]["type"] = "Sampler"; });
        reject([](Json& graph, Json&) {
            graph["nodes"][0]["type"] = "Boolean";
            graph["nodes"][0]["value"] = true;
        });
        reject([](Json&, Json& node) { node["a"] = 1; });
        reject([](Json&, Json& node) { node["outputType"] = "int"; });
        auto large = structured;
        auto& more = large["graph"]["nodes"][4]["customInputs"];
        for (int inputIndex = 100; more.size() < 32; ++inputIndex) {
            more.push_back({{"id", inputIndex}, {"name", "Input" + std::to_string(inputIndex)}, {"type", "float"}});
        }
        assert(GenerateMaterialGraphHlsl(large.dump()));
        more.push_back({{"id", 200}, {"name", "OverflowInput"}, {"type", "float"}});
        assert(!GenerateMaterialGraphHlsl(large.dump()));

        const auto stageSpecific = R"({"graph":{"nodes":[{"id":1,"type":"CustomHlsl","body":"return ddx(uv.x);","rayBody":"return uv.x;","outputType":"float","fallback":0}],"outputs":{"roughness":1}}})";
        const auto stageSource = GenerateMaterialGraphPixelHlsl(stageSpecific);
        assert(stageSource && stageSource->find("#ifdef NEXUS_GRAPH_RAY\nreturn uv.x;") != std::string::npos);
    }
    {
        DirectoryChangeWatcher watcher;
        assert(watcher.Start(assets));
        const auto begin = std::chrono::steady_clock::now();
        for (size_t index = 0; index < 10000; ++index) {
            const auto event = watcher.Poll();
            assert(event && event->paths.empty() && !event->overflow);
        }
        const auto idle = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        assert(watcher.CompletionCount() == 0);
        Put(assets / "OS" / "New.wav", "first");
        assert(Until([&] {
            const auto event = watcher.Poll();
            return event && !event->paths.empty();
        }));
        watcher.Stop();
        std::cout << "Content watcher idle 10000 polls: " << idle << " ms; zero directory scans\n";
    }
    {
        AssetCatalog catalog(assets);
        auto snapshot = catalog.Snapshot(assets);
        catalog.SetAutomaticRefresh(true);
        assert(catalog.AutomaticRefresh());
        snapshot = catalog.Snapshot(assets);
        const auto scans = catalog.ScanCount();
        for (size_t index = 0; index < 1000; ++index) {
            assert(catalog.Snapshot(assets) == snapshot);
        }
        assert(catalog.ScanCount() == scans);
        Put(assets / "Watched.wav", "one");
        assert(Until([&] {
            return catalog.Snapshot(assets) != snapshot;
        }));
        assert(catalog.ScanCount() == scans + 1);
        snapshot = catalog.Snapshot(assets);
        Put(assets / "Build" / "Output.cpp", "ignored");
        std::this_thread::sleep_for(std::chrono::milliseconds(350));
        assert(catalog.Snapshot(assets) == snapshot);
        catalog.SetAutomaticRefresh(false);
    }
    {
        AssetCatalog catalog(assets);
        ContentBrowserServices services;
        services.AddRoot("Content", "Content", "content", catalog);
        const auto snapshot = catalog.Snapshot(assets);
        services.Poll();
        const auto initial = catalog.Snapshot(assets);
        ++*services.fileRevision;
        services.Poll();
        assert(catalog.Snapshot(assets) != initial && !catalog.AutomaticRefresh());
        static_cast<void>(snapshot);
    }
    {
        EditorSettingsStore settings;
        wchar_t *previous = nullptr;
        size_t length = 0;
        _wdupenv_s(&previous, &length, L"LOCALAPPDATA");
        _wputenv_s(L"LOCALAPPDATA", (root / "User").c_str());
        settings.Load(root);
        _wputenv_s(L"LOCALAPPDATA", previous ? previous : L"");
        std::free(previous);
        ContentLibrary first, second;
        first.Initialize(&settings, "Project", root / "Config");
        second.Initialize(&settings, "Project", root / "Config");
        const auto shared = first.Create("Team", true);
        assert(shared);
        const auto sharedHash = Sha256File(root / "Config/ContentCollections.json");
        assert(sharedHash);
        assert(!second.Create("Stale", true));
        const auto local = second.Create("Local", false);
        assert(local);
        assert(*Sha256File(root / "Config/ContentCollections.json") == *sharedHash);
        assert(second.Reload() && second.Find(*shared) && second.Find(*local));
        const ContentReference ref{"Content", "Folder/Asset.wav"};
        assert(second.Add(*shared, std::span(&ref, 1)));
        assert(second.Opened(ref));
        assert(second.SaveSearch({"Textures", "size:>4MB type:Texture", true, {{"Content", "."}}, {"asset.texture"}}));
        ContentLibrary restored;
        restored.Initialize(&settings, "Project", root / "Config");
        assert(restored.Recent().size() == 1 && restored.Searches().size() == 1 &&
               restored.Searches()[0].scopes.size() == 1);
    }
    {
        Put(assets / "Meshes/Scene.gltf",
            R"({"buffers":[{"uri":"mesh.bin"}],"accessors":[{"count":4},{"count":9}],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}]})");
        Put(assets / "Meshes/mesh.bin", "binary geometry");
        Put(assets / "Uses.json", R"({"model":"Meshes/Scene.gltf"})");
        const auto metadata = ContentMetadataProvider::Read(assets / "Meshes/Scene.gltf", assets);
        assert(metadata && metadata->triangles == 3 && metadata->dependencies.size() == 1 &&
               !metadata->dependencies[0].missing);
        const auto oldId = EnsureAssetIdentity(assets, assets / "Meshes/Scene.gltf");
        assert(oldId);
        ContentMutationService move;
        assert(move.Start(assets, {{assets / "Meshes", assets / "Moved"}}));
        assert(Until([&] {
            move.Poll();
            return !move.Busy();
        }));
        assert(move.Plan());
        AssetDocumentRegistry documents;
        EditorHistory history;
        auto revision = std::make_shared<size_t>(0);
        assert(move.Publish(documents, history, revision));
        assert(ContentMetadataProvider::Text(assets / "Uses.json")->find("Moved/Scene.gltf") != std::string::npos);
        const auto resolved = ResolveAssetReference(assets, *oldId);
        assert(resolved && *resolved == assets / "Moved/Scene.gltf");
        assert(history.Undo() && std::filesystem::exists(assets / "Meshes/Scene.gltf"));
        assert(history.Redo() && std::filesystem::exists(assets / "Moved/Scene.gltf"));
        assert(!ContentMutationService::Prepare(assets,
                                                std::vector<std::pair<std::filesystem::path, std::filesystem::path>>{
                                                    {assets / "Moved", assets / "Moved/Child"}}));
    }
    {
        Put(external / "Sound.wav", "version one");
        Put(external / "Identity.NXMETA", "internal");
        assert(!ContentImportService::Prepare(std::vector<std::filesystem::path>{external / "Identity.NXMETA"}, assets,
                                              assets, ContentImportOptions{}));
        AssetCatalog catalog(assets);
        AssetDocumentRegistry documents;
        EditorHistory history;
        auto revision = std::make_shared<size_t>(0);
        ContentImportService service;
        ContentImportOptions options;
        options.dependencies = false;
        assert(service.Start({external / "Sound.wav"}, assets, assets, options));
        assert(Until([&] {
            service.Poll();
            return !service.Busy();
        }));
        assert(service.Plan() && service.Publish(catalog, documents, history, revision));
        const auto identity = EnsureAssetIdentity(assets, assets / "Sound.wav");
        assert(identity);
        assert(history.Undo() && !std::filesystem::exists(assets / "Sound.wav"));
        assert(history.Redo() && *EnsureAssetIdentity(assets, assets / "Sound.wav") == *identity);
        Put(external / "Sound.wav", "version two");
        options.replace = true;
        assert(service.Start({external / "Sound.wav"}, assets, assets, options));
        assert(Until([&] {
            service.Poll();
            return !service.Busy();
        }));
        bool dirty = true;
        assert(documents.Register({"sound", "Sound",
                                   [&] {
                                       return assets / "Sound.wav";
                                   },
                                   [&] {
                                       return dirty;
                                   },
                                   [&]() -> Result<void> {
                                       dirty = false;
                                       return {};
                                   }}));
        assert(!service.Publish(catalog, documents, history, revision));
        assert(documents.SaveAll() && !dirty);
        assert(service.Publish(catalog, documents, history, revision));
        assert(*EnsureAssetIdentity(assets, assets / "Sound.wav") == *identity);
        assert(history.Undo() && *ContentMetadataProvider::Text(assets / "Sound.wav") == "version one");
        Put(assets / "Sound.wav", "external edit");
        assert(!history.Redo() && *ContentMetadataProvider::Text(assets / "Sound.wav") == "external edit");
    }
    {
        const std::vector<std::filesystem::path> files{assets / "Sound.wav", assets / "Moved/Scene.gltf"};
        const auto encoded = ContentDragPayload::Encode(files);
        assert(encoded);
        const auto decoded = ContentDragPayload::Decode(encoded->data(), encoded->size());
        assert(decoded && *decoded == files);
        assert(!ContentDragPayload::Decode("{}", 2));
        assert(!ContentDragPayload::Decode(encoded->data(), encoded->size() - 1));
        const ContentItemRegistry types;
        AssetEntry entry{assets / "large.png", "large.png",
                         "asset.texture",      false,
                         8 * 1024 * 1024,      std::filesystem::file_time_type::clock::now()};
        assert(ContentSearchParser::Matches(ContentSearchParser::Parse("size:>4MB modified:today"), entry, types));
        assert(ContentSearchParser::Parse("modified:2026-11-19").error.empty());
        assert(!ContentSearchParser::Parse("modified:2026-02-31").error.empty());
    }
    {
        Put(assets / "Flat.gltf", R"({"buffers":[{"uri":"Buffers/flat.bin"}],"meshes":[]})");
        Put(assets / "Buffers/flat.bin", "geometry");
        ContentMutationService move;
        assert(move.Start(assets, {{assets / "Flat.gltf", assets / "Nested/Flat.gltf"}}));
        assert(Until([&] {
            move.Poll();
            return !move.Busy();
        }));
        assert(move.Plan());
        AssetDocumentRegistry documents;
        EditorHistory history;
        assert(move.Publish(documents, history, std::make_shared<size_t>(0)));
        const auto metadata = ContentMetadataProvider::Read(assets / "Nested/Flat.gltf", assets);
        assert(metadata && metadata->dependencies.size() == 1 && !metadata->dependencies[0].missing);
        assert(metadata->dependencies[0].reference == "../Buffers/flat.bin");
        assert(history.Undo());
    }
    {
        std::string json =
            R"({"asset":{"version":"2.0"},"buffers":[{"uri":"Buffers/flat.bin","byteLength":8}],"meshes":[]})";
        while (json.size() % 4) {
            json += ' ';
        }
        const uint32_t header[]{0x46546C67, 2, static_cast<uint32_t>(20 + json.size()),
                                static_cast<uint32_t>(json.size()), 0x4E4F534A};
        std::string glb(sizeof(header), '\0');
        std::memcpy(glb.data(), header, sizeof(header));
        glb += json;
        Put(assets / "Upper.GLB", glb);
        ContentMutationService move;
        assert(move.Start(assets, {{assets / "Upper.GLB", assets / "Nested/Upper.GLB"}}));
        assert(Until([&] {
            move.Poll();
            return !move.Busy();
        }));
        AssetDocumentRegistry documents;
        EditorHistory history;
        assert(move.Plan() && move.Publish(documents, history, std::make_shared<size_t>(0)));
        const auto metadata = ContentMetadataProvider::Read(assets / "Nested/Upper.GLB", assets);
        assert(metadata && metadata->dependencies.size() == 1 && !metadata->dependencies[0].missing);
        assert(metadata->dependencies[0].reference == "../Buffers/flat.bin");
        assert(history.Undo() && *ContentMetadataProvider::Text(assets / "Upper.GLB") == glb);
    }
    {
        const auto source = root / "Source";
        Put(source / "Native/Foo.h", "// class Wrong {}\nnamespace Gameplay { class Foo {}; }\n");
        Put(source / "Native/Foo.cpp", "#include \"Foo.h\"\n");
        const auto metadata = ContentMetadataProvider::Read(source / "Native/Foo.h", source);
        assert(metadata && metadata->className == "Foo" && metadata->nameSpace == "Gameplay");
        TypeRegistry types;
        TypeDescriptor type;
        type.id = "ManagedScript:Mod.behaviours.Foo";
        type.labelKey = "Foo";
        type.contains = [](Entity) {
            return false;
        };
        type.add = [](Entity) {
            return true;
        };
        type.sourceFiles = {"Native/Foo.cpp"};
        assert(types.Register(std::move(type)));
        ContentMutationService move;
        assert(move.Start(source, {{source / "Native/Foo.cpp", source / "Native/Sub/Foo.cpp"},
                                   {source / "Native/Foo.h", source / "Native/Sub/Foo.h"}}));
        assert(Until([&] {
            move.Poll();
            return !move.Busy();
        }));
        AssetDocumentRegistry documents;
        EditorHistory history;
        assert(move.Plan() && move.Publish(documents, history, std::make_shared<size_t>(0)));
        assert(SourceFileActions::TypesFor(source, source / "Native/Sub/Foo.cpp", types).size() == 1);
        Put(assets / "SourceUse.level", R"({"type":"Mod.behaviours.Foo"})");
        AssetCatalog catalog(assets), sources(source);
        ContentBrowserServices services;
        services.AddRoot("Content", "Content", "content", catalog);
        services.AddRoot("Source", "Source", "source", sources, false, true);
        services.UpdateSourceTypes(types, source);
        services.dependencies.Request(services.GraphRoots());
        assert(Until([&] {
            services.dependencies.Poll();
            return !services.dependencies.Busy();
        }));
        assert(services.dependencies.Snapshot()->references.contains(source / "Native/Sub/Foo.cpp"));
    }
    std::cout << "PASS: Content library conflict handling, OS notifications, metadata, import/reimport, dependency "
                 "moves, undo and payload validation\n";
}
} // namespace NexusEngine::Tests
