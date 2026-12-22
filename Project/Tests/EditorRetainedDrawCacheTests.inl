// Exact key and public payload equivalence without creating a DX12 device.
void EditorRetainedDrawCacheCpuTests() {
    using namespace NexusEngine;
    EditorRetainedDrawCache cache;
    PrimitiveRenderItem raw{};
    raw.sourceObject.value = (uint64_t{4} << 32) | 17;
    raw.meshAsset = "QA/static.glb";
    raw.materialAsset = "QA/wall.nxmaterial";
    raw.materialSlotName = "wall";
    raw.nodeIndex = 2;
    raw.staticLighting = false; // Static draws are not necessarily opted into baked lighting.
    raw.baseColorTexture = "";
    raw.namedMaterialOverrides.emplace_back("wall", DynamicMaterialValues{});
    raw.namedMaterialOverrides.back().second.roughness = .2f;
    raw.namedMaterialOverrides.back().second.graphValues.emplace_back("graphParam", 0.f);
    raw.worldMatrix.At(3, 0) = 3.f;

    auto resolved = raw;
    resolved.nodeBegin = 7;
    resolved.nodeEnd = 11;
    resolved.nodeIndex = 9;
    resolved.meshBegin = 13;
    resolved.materialBegin = 19;
    resolved.assetTextureSlot = 1;
    resolved.assetTextureMapsSlot = 1;
    resolved.baseColorTexture = "QA/wall.png";
    resolved.assetTextureMaps.references[0] = "QA/normal.png";
    resolved.assetSurface.enabled = true;
    resolved.assetSurface.slot = 1;
    resolved.assetSurface.roughness = .6f;
    resolved.assetProjection = {2.f, 4.f, 1.f, 0.f};
    resolved.assetAlphaCutoff = .5f;
    resolved.assetUnlit = true;
    resolved.assetAlphaBlend = true;
    resolved.resolvedSubmeshes = std::make_shared<const ResolvedSubmeshMaterials>();
    resolved.slotMaterialOverrides[1].roughness = .2f;
    resolved.slotMaterialOverrides[1].graphValues = raw.namedMaterialOverrides[0].second.graphValues;
    MaterialGraphProgram graph;
    graph.pixelSource = "test graph";
    graph.parameterIds = {"graphParam"};
    graph.parameters = {{1.f, 1.f, 1.f, 1.f}};
    resolved.graphProgram = std::make_shared<const MaterialGraphProgram>(graph);

    constexpr uint64_t initialPublication = 7;
    cache.Begin(initialPublication);
    Require(!cache.TryApply(raw, false), "Cold draw unexpectedly reused.");
    cache.Remember(EditorRetainedDrawCache::Capture(raw), resolved, false);
    cache.End();
    cache.Begin(initialPublication);
    auto moved = raw;
    moved.worldMatrix.At(3, 0) = 12.f;
    moved.uvTransform[0] = .25f;
    moved.tint[2] = .33f;
    moved.selected = true;
    moved.material.roughness = .1f;
    moved.lightingId = 53;
    Require(cache.TryApply(moved, false), "A changed world transform must not require unchanged material resolution.");
    Require(moved.worldMatrix.At(3, 0) == 12.f && moved.uvTransform[0] == .25f &&
        moved.tint[2] == .33f && moved.selected && moved.material.roughness == .1f && moved.lightingId == 53,
        "Retained payload overwrote live transform/material/selection.");
    Require(moved.nodeBegin == 7 && moved.nodeEnd == 11 && moved.nodeIndex == 9 && moved.meshBegin == 13 &&
        moved.materialBegin == 19 && moved.assetTextureSlot == 1 && moved.assetTextureMapsSlot == 1 &&
        moved.baseColorTexture == resolved.baseColorTexture && moved.assetTextureMaps == resolved.assetTextureMaps &&
        moved.assetSurface.enabled && moved.assetSurface.slot == 1 && moved.assetSurface.roughness == .6f &&
        moved.assetProjection == resolved.assetProjection && moved.assetAlphaCutoff == .5f &&
        moved.assetUnlit && moved.assetAlphaBlend && moved.resolvedSubmeshes == resolved.resolvedSubmeshes &&
        moved.slotMaterialOverrides == resolved.slotMaterialOverrides && moved.graphProgram == resolved.graphProgram,
        "Retained payload missed an authoritative resolved field or graph program.");

    const auto rejectChange = [&](auto mutate) {
        auto next = raw;
        mutate(next);
        Require(!cache.TryApply(next, false), "Changed draw input must resolve again.");
    };
    rejectChange([](auto& next) { next.sourceObject.value += uint64_t{1} << 32; });
    rejectChange([](auto& next) { next.shape = PrimitiveShape::Cube; });
    rejectChange([](auto& next) { next.nodeIndex = 1; });
    rejectChange([](auto& next) { next.meshAsset = "QA/other.glb"; });
    rejectChange([](auto& next) { next.materialAsset = "QA/other.nxmaterial"; });
    rejectChange([](auto& next) { next.materialSlotName = "glass"; });
    rejectChange([](auto& next) { next.baseColorTexture = "QA/other.png"; });
    rejectChange([](auto& next) { next.textureProjection[0] = 4.f; });
    rejectChange([](auto& next) { next.assetTextureSlot = 1; });
    rejectChange([](auto& next) { next.assetTextureMapsSlot = 1; });
    rejectChange([](auto& next) { next.assetTextureMaps.references[0] = "QA/map.png"; });
    rejectChange([](auto& next) { next.submeshMaterials.emplace_back(SubmeshKey{0, 1}, "QA/other.nxmaterial"); });
    rejectChange([](auto& next) { next.namedMaterialOverrides[0].second.roughness = .7f; });
    rejectChange([](auto& next) { next.namedMaterialOverrides[0].second.graphValues[0].second = .7f; });
    rejectChange([](auto& next) { next.namedMaterialOverrides[0].second.graphValues[0].second = -0.f; });
    rejectChange([&](auto& next) { next.graphProgram = resolved.graphProgram; });
    auto runtime = raw;
    Require(!cache.TryApply(runtime, true), "Animated/material runtime provenance must bypass even with equal values.");
    rejectChange([](auto& next) { next.animation.emplace(); });
    rejectChange([](auto& next) { next.dynamicMaterial.emplace(); });
    cache.End();

    cache.Begin(initialPublication + 1);
    Require(!cache.TryApply(raw, false), "New renderer publication recycled absolute node/material ranges.");
    auto failed = resolved;
    failed.nodeEnd = 0;
    cache.Remember(EditorRetainedDrawCache::Capture(raw), failed, false);
    Require(!cache.TryApply(raw, false), "Failed range became a retained draw.");
    auto republished = resolved;
    graph.parameters[0][0] = .5f;
    republished.graphProgram = std::make_shared<const MaterialGraphProgram>(graph);
    cache.Remember(EditorRetainedDrawCache::Capture(raw), republished, false);
    auto nextPublication = raw;
    Require(cache.TryApply(nextPublication, false) && nextPublication.graphProgram == republished.graphProgram &&
        nextPublication.graphProgram != resolved.graphProgram, "Republished material parameters retained the old graph.");
    cache.End();
    cache.Begin(initialPublication + 1);
    cache.End(); // deleted/disabled record was not visited during this frame
    cache.Begin(initialPublication + 1);
    Require(!cache.TryApply(raw, false), "Deleted draw's cached record survived.");
    cache.Remember(EditorRetainedDrawCache::Capture(raw), resolved, false);
    cache.Clear();
    cache.Begin(initialPublication + 1);
    Require(!cache.TryApply(raw, false), "Scene transition left a prior local entity id live.");
    std::cout << "PASS retained editor draw results, exact invalidation, live fields and publication lifetime\n";
}
