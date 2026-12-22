// GPU がなくても、常駐入力の比較とフレームスロットの寿命を検証する。
void OpticalPreparationCacheCpuTests() {
    using namespace NexusEngine;
    OpticalPreparationCache cache;
    cache.Configure(2);
    std::array<OpticalSurfaceMaterial, 2> materials{};
    materials[0].texture = {17, 2, ShaderResourceClass::Resource};
    materials[0].pbr = {0.8f, 0.35f, 1.0f, 0.0f};
    std::array<SubmeshRange, 2> mesh{{{3, 36, 0, 0}, {39, 6, -2, 1}}};
    OpticalDrawItem draw;
    draw.geometry.instanceId = 42;
    draw.material.enabled = true;
    draw.material.roughness = .35f;
    draw.geometry.materialSlot = 0;
    draw.geometry.alphaCutoff = .5f;
    std::map<uint32_t, DynamicMaterialValues> values;
    values[0].metallic = .8f;
    draw.slotMaterialOverrides = &values;
    OpticalDrawItem other = draw;
    other.geometry.instanceId = 77;

    auto build = [&] {
        cache.BeginSnapshot(2, materials);
        Require(cache.AppendDraw({draw, 100, mesh}), "Static optical input was not admitted.");
        Require(cache.AppendDraw({other, 100, mesh}), "Second static optical input was not admitted.");
        cache.Seal(true, 160, 256);
    };
    build();

    // Compare regenerated per-frame values, not hash or span addresses.
    auto copiedMaterials = materials;
    auto copiedMesh = mesh;
    auto copiedDraw = draw;
    auto copiedValues = values;
    copiedDraw.slotMaterialOverrides = &copiedValues;
    Require(cache.MatchesMaterials(2, copiedMaterials) &&
        cache.MatchesDraw(0, {copiedDraw, 100, copiedMesh}) &&
        cache.MatchesDraw(1, {other, 100, copiedMesh}), "Exact copied static scene did not match.");
    copiedDraw.geometry.cameraVisible = false;
    Require(cache.MatchesDraw(0, {copiedDraw, 100, copiedMesh}),
        "Camera-only visibility invalidated an otherwise identical optical scene.");
    Require(cache.HasAlpha() && cache.InstanceBytes() == 160 && cache.HitTableBytes() == 256,
        "Cached table layout or alpha behavior changed.");
    Require(!cache.MatchesMaterials(1, materials) && !cache.MatchesDraw(0, {other, 100, mesh}),
        "Removal or same-count draw reordering falsely matched.");
    Require(!cache.MatchesDraw(0, {draw, 101, mesh}), "New geometry generation falsely matched.");
    ++copiedMaterials[0].texture.generation;
    Require(!cache.MatchesMaterials(2, copiedMaterials), "Same descriptor index with different generation matched.");
    copiedMaterials = materials;
    copiedMaterials[0].pbr[3] = 3;
    Require(!cache.MatchesMaterials(2, copiedMaterials), "Material channel mapping change falsely matched.");
    std::swap(copiedMesh[0].materialSlot, copiedMesh[1].materialSlot);
    Require(!cache.MatchesDraw(0, {draw, 100, copiedMesh}), "Shared mesh remapped material slots falsely matched.");
    copiedMesh = mesh;
    copiedMesh[0].firstIndex += 3;
    Require(!cache.MatchesDraw(0, {draw, 100, copiedMesh}), "Submesh range change falsely matched.");
    copiedDraw.geometry.world.elements[12] += 1;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Changed transform falsely matched.");
    // 剛体の移動は TLAS の差分更新へ、形状・材質・変形の変更は全件再構築へ送る。
    Require(cache.MatchesSurface(0, {copiedDraw, 100, mesh}), "Rigid translation rejected surface reuse.");
    Require(!cache.MatchesSurface(0, {copiedDraw, 101, mesh}), "Changed geometry reused hit table.");
    copiedDraw.geometry.world.At(0, 3) += 1;
    Require(!cache.MatchesSurface(0, {copiedDraw, 100, mesh}), "Non-DXR transform column ignored.");
    copiedDraw.geometry.world = draw.geometry.world;
    copiedDraw.assetProjection[0] = 2;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Changed texture projection falsely matched.");
    copiedDraw.assetProjection = draw.assetProjection;
    copiedDraw.geometry.alphaCutoff = .6f;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Changed alpha cutoff falsely matched.");
    copiedDraw.geometry.alphaCutoff = draw.geometry.alphaCutoff;
    copiedValues[0].metallic = .0f;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Changed saved material override falsely matched.");
    copiedValues = values;
    copiedDraw.dynamicMaterial.emplace().roughness = .2f;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Dynamic material was admitted.");
    copiedDraw.dynamicMaterial.reset();
    copiedDraw.geometry.deformation.targetCount = 1;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Morph target was admitted.");
    copiedDraw.geometry.deformation = {};
    copiedDraw.geometry.deformation.jointCount = 1;
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Incomplete skin input was admitted.");
    copiedDraw.geometry.deformation = {};
    copiedValues[0].graphValues.emplace_back("Opacity", 0.5f);
    Require(!cache.MatchesDraw(0, {copiedDraw, 100, mesh}), "Graph parameter was admitted.");
    copiedValues = values;

    // Failed recording cannot validate its slot; valid slots do not affect their neighbors.
    cache.RecordReady(0);
    Require(!cache.SlotReady(0), "Recording marked ready before submission.");
    cache.CompleteRecording(0, false);
    Require(!cache.SlotReady(0), "Aborted recording admitted.");
    cache.RecordReady(0);
    cache.CompleteRecording(0, true);
    Require(cache.SlotReady(0) && !cache.SlotReady(1), "Frame slots share readiness.");
    cache.RecordReady(1);
    cache.CompleteRecording(1, true);
    cache.InvalidateSlot(0);
    Require(!cache.SlotReady(0) && cache.SlotReady(1), "Slot invalidation disturbed neighbor.");
    cache.RecordReady(0);
    cache.Invalidate();
    cache.CompleteRecording(0, true);
    Require(!cache.SlotReady(0) && !cache.SlotReady(1) && !cache.MatchesMaterials(2, materials),
        "Scene reset retained readiness or an old pending submission.");
    build();
    Require(cache.MatchesMaterials(2, materials) && !cache.SlotReady(0), "Recapture after asset/scene reset failed.");
    // スキンのポーズ更新は材質・ヒットテーブルのキーを変えない。
    MeshAssetData skinSource;
    std::array<Matrix4x4, 1> pose{};
    auto skin = other;
    skin.geometry.deformationSource = &skinSource;
    skin.geometry.deformation.jointCount = 1;
    skin.geometry.jointPalette = pose;
    Require(!cache.MatchesSurface(1, {skin, 100, mesh}), "Rigid-to-skin transition reused the old hit table.");
    cache.BeginSnapshot(2, materials);
    Require(cache.AppendDraw({draw, 100, mesh}) && cache.AppendDraw({skin, 100, mesh}),
        "Mixed rigid and skinned input was not captured.");
    cache.Seal(true, 160, 256);
    pose[0].At(3, 1) += 1;
    Require(cache.MatchesSurface(0, {draw, 100, mesh}) && cache.MatchesSurface(1, {skin, 100, mesh}),
        "Changing a captured skin pose invalidated the surface keys.");
    Require(!cache.MatchesSurface(1, {other, 100, mesh}), "Skin-to-rigid transition reused the old hit table.");
    skin.geometry.deformation.targetCount = 1;
    Require(!cache.MatchesSurface(1, {skin, 100, mesh}), "Skin-to-morph transition reused the old hit table.");

    MaterialGraphProgram program;
    auto graphDraw = other;
    graphDraw.graph.program = &program;
    graphDraw.slotMaterialOverrides = &copiedValues;
    copiedValues[0].graphValues.emplace_back("Opacity", 0.5f);
    graphDraw.dynamicMaterial.emplace().graphValues.emplace_back("InputTexture", std::string{"A"});
    cache.BeginSnapshot(2, materials);
    Require(cache.AppendDraw({draw, 100, mesh}) && cache.AppendDraw({graphDraw, 100, mesh}),
        "Mixed static and graph input was not captured.");
    cache.Seal(true, 160, 256);
    Require(cache.FirstSubmesh(0) == 0 && cache.FirstSubmesh(1) == mesh.size(),
        "Graph geometry offset was not based on the preceding static draw.");
    graphDraw.graph.parameters = {17, 32, 0, 1};
    graphDraw.graph.camera[0] = 10;
    graphDraw.graph.emissive[3] = 2;
    copiedValues[0].graphValues[0].second = 0.75f;
    Require(cache.MatchesSurface(0, {draw, 100, mesh}) && cache.MatchesSurface(1, {graphDraw, 100, mesh}),
        "Per-frame graph inputs invalidated reusable geometry.");
    graphDraw.dynamicMaterial->roughness = 0.25f;
    Require(!cache.MatchesSurface(1, {graphDraw, 100, mesh}), "A dynamic PBR override reused stale material metadata.");
    auto graphRemoved = graphDraw;
    graphRemoved.graph.program = nullptr;
    graphRemoved.dynamicMaterial.reset();
    graphRemoved.slotMaterialOverrides = &values;
    Require(!cache.MatchesSurface(1, {graphRemoved, 100, mesh}), "Graph removal reused stale graph metadata.");
    cache.RecordStatistics(true, false, 0.10);
    cache.RecordStatistics(false, true, 1.50);
    cache.RecordStatistics(false, false, 1.65);
    const auto& stats = cache.GetStatistics();
    Require(stats.checked == 3 && stats.reused == 1 && stats.rebuilt == 1 && stats.bypassed == 1 &&
        stats.lastCpuMilliseconds == 1.65, "CPU cache telemetry is incorrect.");
    std::cout << "PASS optical preparation keys, mixed skin inputs, submission slots and counters\n";
}
