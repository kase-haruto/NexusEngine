// CPU differential tests against the same canonicalization used by legacy PrepareAssets.
void EditorRetainedAssetRequestCpuTests() {
    using namespace NexusEngine;
    using Cache = EditorRetainedAssetRequests;
    PrimitiveRenderItem asset{};
    asset.sourceObject.value = (uint64_t{2} << 32) | 7;
    asset.meshAsset = "QA/first.glb";
    asset.baseColorTexture = "QA/color.png";
    asset.materialAsset = "QA/base.nxmat";
    asset.materialSlotName = "wall";
    asset.submeshMaterials = {{SubmeshKey{1, 2}, "QA/part.nxmat"}};
    asset.assetTextureMaps.references[0] = "QA/normal.png";
    asset.assetTextureSlot = 2;
    asset.assetTextureMapsSlot = 1;
    PrimitiveRenderItem duplicate = asset;
    ++duplicate.sourceObject.value;
    PrimitiveRenderItem builtin = asset;
    builtin.shape = PrimitiveShape::Cube;
    builtin.meshAsset = "QA/ignored-built-in-reference.glb";
    builtin.sourceObject.value += 2;
    PrimitiveRenderItem blank{};
    blank.sourceObject.value = (uint64_t{3} << 32) | 12;

    Cache cache;
    EditorAssetRequestUnion combined;
    std::vector<PrimitiveRenderItem> frame{asset, duplicate, builtin, blank};
    const auto legacy = [](std::span<const PrimitiveRenderItem> items) {
        Cache::List requests;
        for (const auto& item : items) requests.push_back(Cache::Request::FromItem(item));
        CanonicalizeEditorAssetRequests(requests);
        return requests;
    };
    const auto compare = [&] {
        const auto retained = cache.Observe(frame);
        Require(retained && *retained == legacy(frame), "Retained asset set differs from legacy exact canonical requests.");
        return retained;
    };
    const auto original = compare();
    Require(original->size() == 2 && cache.GetStatistics().authored == 3 && cache.GetStatistics().membershipChanged,
        "Initial duplicates or empty request were not canonicalized.");
    frame[0].worldMatrix.At(3, 0) = 8.0f;
    frame[0].material.roughness = .33f;
    frame[0].selected = true;
    frame[2].meshAsset = "QA/another-ignored.glb";
    const auto warm = compare();
    Require(warm == original && cache.GetStatistics().reused == 3, "Unchanged dependencies replaced immutable main snapshot.");

    auto preview = Cache::Request::FromItem(asset);
    auto previewDistinct = preview;
    previewDistinct.materialAsset = "QA/preview.nxmat";
    auto builtinPreview = Cache::Request::FromItem(builtin);
    builtinPreview.mesh = "QA/irrelevant-preview-alias.glb";
    const auto& unionA = combined.Observe(warm, {preview, previewDistinct, builtinPreview, previewDistinct});
    Cache::List expected{preview, previewDistinct, builtinPreview, previewDistinct};
    expected.insert(expected.end(), warm->begin(), warm->end());
    CanonicalizeEditorAssetRequests(expected);
    Require(unionA == expected && unionA.size() == 3, "Preview union changed ordering or membership.");
    const auto unionCopy = unionA;
    Require(combined.Observe(warm, {previewDistinct, builtinPreview, preview}) == unionCopy,
        "Equivalent reordered preview inputs changed canonical request union.");
    Require(combined.Observe(warm, {}) == *warm, "Closing a preview did not release its only dependency.");

    frame.erase(frame.begin()); // another exact owner still needs that Request.
    const auto oneRemoved = compare();
    Require(oneRemoved == original && cache.GetStatistics().removed == 1, "Removing one equivalent owner evicted shared request.");
    frame[0].sourceObject.value += uint64_t{1} << 32; // slot reuse: exact requests may still share canonical union.
    const auto reincarnated = compare();
    Require(reincarnated == original && cache.GetStatistics().authored == 1 && cache.GetStatistics().removed == 1,
        "A replacement generation skipped new ownership.");
    frame[0].assetTextureMapsSlot = 5;
    frame[0].materialSlotName = "glass";
    frame[0].submeshMaterials[0].second = "QA/other.nxmat";
    const auto revised = compare();
    Require(revised != original && revised->size() == original->size() && *revised != *original,
        "Same-count edited requests failed to replace the current snapshot.");
    Require(*original == legacy(std::array{asset, duplicate, builtin}), "Published request snapshot was mutated in place.");
    frame.erase(frame.begin());
    const auto lastRemoved = compare();
    Require(lastRemoved->size() == 1, "Last owner leaving did not evict request.");

    frame.push_back(asset);
    const auto beforeAnimation = compare();
    auto& animated = frame.back();
    animated.animation.emplace();
    animated.animation->asset = "QA/first.clip";
    animated.animation->blendAsset = "QA/blend.clip";
    const auto firstClip = compare();
    Require(firstClip != beforeAnimation && cache.GetStatistics().reused == 1 && cache.GetStatistics().authored == 1,
        "Adding an animation dependency invalidated the unrelated static owner.");
    animated.animation->time = 0.5f;
    Require(compare() == firstClip && cache.GetStatistics().reused == 2,
        "Changing sample time replaced the immutable dependency snapshot.");
    animated.animation->asset = "QA/second.clip";
    Require(compare() != firstClip, "Switching clip failed to update dependencies.");
    animated.animation->layers.resize(3);
    animated.animation->layers[0].asset = "QA/base.clip";
    animated.animation->layers[1].asset = "QA/upper.clip";
    animated.animation->layers[2].asset = "QA/base.clip";
    const auto layered = compare();
    std::swap(animated.animation->layers[0], animated.animation->layers[1]);
    animated.animation->layers.pop_back();
    Require(compare() == layered, "Layer reordering and duplicate removal changed dependencies.");
    animated.animation.reset();
    Require(*compare() == *beforeAnimation && cache.GetStatistics().authored == 1,
        "Removing animation left stale clip dependencies.");
    frame.pop_back();
    auto unknown = frame[0];
    unknown.sourceObject = {};
    frame.push_back(unknown);
    Require(!cache.Observe(frame) && cache.GetStatistics().bypassed, "Unkeyable request did not fall back.");
    frame.back() = frame[0];
    Require(!cache.Observe(frame) && cache.GetStatistics().bypassed, "Duplicate source id accepted retained path.");
    frame.pop_back();
    cache.Clear();
    Require(compare()->size() == 1 && cache.GetStatistics().authored == 1, "Clearing scope was not a cold rebuild.");
    std::cout << "PASS retained asset requests, duplicate ownership, generation, preview union and legacy fallback\n";
}
