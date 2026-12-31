#include "Graphics/Model/ModelThumbnail.h"
#include "Editor/Services/SelectedModelPreviewFreshness.h"
#include "Graphics/Material/MaterialPreviewGraphState.h"
#include "Editor/Services/AssetCatalog.h"
#include "Platform/FileSystem/AtomicFile.h"
#include <fstream>
#include <thread>
#include "Graphics/Model/PrimitiveMeshBuilder.h"

// In-memory PNGs exercise WIC, UV sampling, missing texture fallback and depth
// rejection without modifying the user's real assets or requiring a GPU.
void ModelThumbnailMaterialTests() {
    // Startup auto-watch revision is not evidence that an unloaded source is stale.
    SelectedModelPreviewFreshness freshness;
    assert(freshness.ExternalChange(1));
    assert(!freshness.RequiresRefresh("bench", false));
    assert(freshness.RequiresRefresh("bench", true));
    freshness.MarkQueuedFresh("bench");
    assert(!freshness.RequiresRefresh("bench", true));
    assert(freshness.RequiresRefresh("other", true));
    for (size_t i = 0; i < 64; ++i) {
        freshness.MarkQueuedFresh("asset" + std::to_string(i));
    }
    assert(freshness.RequiresRefresh("bench", true));
    assert(!freshness.RequiresRefresh("asset63", true));
    assert(freshness.ExternalChange(2));
    assert(freshness.RequiresRefresh("asset63", true));
    freshness.ManualRefresh(3);
    assert(!freshness.RequiresRefresh("asset63", true));
    assert(!freshness.ExternalChange(3)); // Delayed notification for the same explicit Refresh.
    assert(!freshness.ExternalChange(3)); // Type metadata/list changes with unchanged source.
    assert(!freshness.RequiresRefresh("asset63", true));
    assert(freshness.ExternalChange(4));
    assert(!freshness.ExternalChange(4));
    assert(freshness.RequiresRefresh("asset63", true));
    freshness.ManualRefresh({});
    assert(freshness.ExternalChange({})); // Missing revision is not proof of a duplicate.
    assert(freshness.RequiresRefresh("asset63", true));
    freshness.Reset();
    assert(!freshness.RequiresRefresh("asset63", true));

    // Warmup alone can never bless an image. Both exact draw and resource
    // success must belong to the current token, including the readback frame.
    MaterialPreviewGraphState graph;
    using GraphResult = MaterialPreviewGraphResult;
    graph.Begin(71);
    graph.BeginFrame();
    graph.EndFrame();
    assert(graph.Warmup(71) == GraphResult::Pending && !graph.ArmCapture(71));
    graph.BeginFrame();
    graph.NoteExactDraw();
    graph.EndFrame();
    assert(graph.Warmup(71) == GraphResult::Ready);
    assert(!graph.ArmCapture(72));
    assert(graph.ArmCapture(71));
    graph.BeginFrame();
    graph.NoteExactDraw();
    graph.NoteFailure();
    graph.EndFrame();
    assert(graph.Captured(71) == GraphResult::Failed);
    graph.BeginFrame();
    graph.NoteExactDraw();
    graph.EndFrame();
    assert(graph.Captured(71) == GraphResult::Failed); // Later render cannot bless old readback.
    assert(graph.ArmCapture(71));
    graph.BeginFrame();
    graph.NoteExactDraw();
    graph.EndFrame();
    assert(graph.Captured(71) == GraphResult::Ready);
    graph.Begin(72);
    assert(graph.Captured(71) == GraphResult::Failed && graph.Warmup(72) == GraphResult::Pending);
    graph.BeginFrame();
    graph.NoteExactDraw();
    graph.EndFrame();
    assert(graph.ArmCapture(72));
    graph.BeginFrame();
    graph.EndFrame(); // No geometry on capture frame.
    assert(graph.Captured(72) == GraphResult::Failed);
    graph.Reset();
    assert(!graph.Active());

    // Only the exact engine-created atomic staging names are internal.
    assert(AssetCatalog::IsInternalAtomicTemporary("folder/.nexus-12345678-abcd-1234-abcd-1234567890ab.tmp"));
    assert(!AssetCatalog::IsInternalAtomicTemporary("folder/.nexus-not-a-uuid.tmp"));
    assert(!AssetCatalog::IsInternalAtomicTemporary("folder/.nexus-12345678-abcd-1234-abcd-1234567890ag.tmp"));
    assert(!AssetCatalog::IsInternalAtomicTemporary("folder/.nexus-12345678-abcd-1234-abcd-1234567890ab.nxmat"));
    assert(!AssetCatalog::IsInternalAtomicTemporary("folder/ordinary.tmp"));

    const auto watchRoot = std::filesystem::absolute("Generated/ThumbnailSourceWatchTests") /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto watchMaterials = watchRoot / "MaterialSamples";
    std::filesystem::create_directories(watchMaterials);
    const auto materialFile = watchMaterials / "Probe.nxmat";
    std::ofstream(materialFile) << R"({"version":1,"template":"StandardPBR","parameters":{}})";
    AssetCatalog watched(watchRoot);
    auto sourceRevision = watched.SourceRevision();
    static_cast<void>(watched.Snapshot(watchRoot));
    assert(watched.SourceRevision() == sourceRevision);
    const auto listRevision = watched.Revision();
    const auto registered = watched.Types().Register({"Probe", "asset.probe", "custom_icon", {".probe"}});
    assert(registered);
    static_cast<void>(watched.Snapshot(watchRoot));
    assert(watched.Revision() > listRevision && watched.SourceRevision() == sourceRevision);

    watched.Refresh();
    assert(watched.SourceRevision() > sourceRevision);
    watched.SetAutomaticRefresh(true);
    // Existing Windows directory watcher on a local, isolated test directory.
    assert(watched.AutomaticRefresh());
    const auto selectedSource = watched.SourceRevision();
    const auto id = watched.StableReference(materialFile); // writes sidecar + registry via AtomicFile
    assert(id);
    const auto waitForWatch = [&](std::chrono::milliseconds duration, bool expectSourceChange) {
        const auto original = watched.SourceRevision();
        const auto deadline = std::chrono::steady_clock::now() + duration;
        do {
            watched.PollChanges();
            if (expectSourceChange && watched.SourceRevision() != original) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        } while (std::chrono::steady_clock::now() < deadline);
        return watched.SourceRevision() != original;
    };
    const auto identityChangedSource = waitForWatch(std::chrono::milliseconds(600), false);
    assert(!identityChangedSource && watched.SourceRevision() == selectedSource);

    const auto identityAgain = watched.StableReference(materialFile); // writes registry even when ID exists
    assert(identityAgain && *identityAgain == *id);
    const auto registryChangedSource = waitForWatch(std::chrono::milliseconds(600), false);
    assert(!registryChangedSource);

    const auto editMaterial = WriteFileAtomically(materialFile,
        R"({"version":1,"template":"StandardPBR","parameters":{"roughness":0.25}})");
    assert(editMaterial);
    const auto materialChanged = waitForWatch(std::chrono::milliseconds(2000), true);
    assert(materialChanged); // the final real .nxmat target must not be suppressed
    assert(watched.SourceRevisionCause().find("Probe.nxmat") != std::string::npos);
    const auto textureFile = watchMaterials / "Probe.png";
    const auto editTexture = WriteFileAtomically(textureFile, "watch-not-a-decoder-fixture");
    assert(editTexture);
    const auto textureChanged = waitForWatch(std::chrono::milliseconds(2000), true);
    assert(textureChanged);
    assert(watched.SourceRevisionCause().find("Probe.png") != std::string::npos);

    // Directory name events must not be ignored: creating, moving and deleting
    // directories can change the source asset paths even with no file event.
    const auto addedFolder = watchRoot / "AddedFolder";
    const auto added = std::filesystem::create_directory(addedFolder);
    assert(added);
    assert(waitForWatch(std::chrono::milliseconds(2000), true));
    assert(watched.SourceRevisionCause().find("AddedFolder") != std::string::npos);
    const auto renamedFolder = watchRoot / "RenamedFolder";
    std::filesystem::rename(addedFolder, renamedFolder);
    assert(waitForWatch(std::chrono::milliseconds(2000), true));
    assert(watched.SourceRevisionCause().find("Folder") != std::string::npos);
    const auto removedFolder = std::filesystem::remove(renamedFolder);
    assert(removedFolder);
    assert(waitForWatch(std::chrono::milliseconds(2000), true));
    assert(watched.SourceRevisionCause().find("RenamedFolder") != std::string::npos);
    watched.SetAutomaticRefresh(false);
    // Only the files this isolated fixture created are removed.
    std::filesystem::remove(materialFile);
    std::filesystem::remove(materialFile.wstring() + L".nxmeta");
    std::filesystem::remove(textureFile);
    std::filesystem::remove(watchRoot / ".nexusassets.json");
    std::filesystem::remove(watchMaterials);
    std::filesystem::remove(watchRoot);

    const std::vector<uint8_t> twoColors{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d,
        0x24, 0x00, 0x00, 0x00, 0x1d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x12, 0x00, 0xed, 0xff,
        0x00, 0xff, 0x00, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00, 0xff,
        0x00, 0xff, 0x45, 0xcc, 0x07, 0xf9, 0x8c, 0x9e, 0x4a, 0xad, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
        0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
    };
    const std::vector<uint8_t> mask{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d,
        0x24, 0x00, 0x00, 0x00, 0x1d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x12, 0x00, 0xed, 0xff,
        0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0x00,
        0x00, 0xff, 0x34, 0xdd, 0x05, 0xfb, 0xe7, 0x44, 0xde, 0x18, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
        0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
    };
    const std::vector<uint8_t> transparent{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
        0x89, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x05, 0x00, 0xfa, 0xff,
        0x00, 0xff, 0x00, 0x00, 0x00, 0x04, 0x01, 0x01, 0x00, 0xa4, 0x44, 0xad, 0x82, 0x00, 0x00, 0x00,
        0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
    };
    const std::vector<uint8_t> normalMap{
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
        0x89, 0x00, 0x00, 0x00, 0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x05, 0x00, 0xfa, 0xff,
        0x00, 0xf0, 0x80, 0xbe, 0xff, 0x07, 0xc0, 0x03, 0x2e, 0x73, 0xee, 0xdc, 0x81, 0x00, 0x00, 0x00,
        0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
    };
    const auto plane = PrimitiveMeshBuilder::Build(PrimitiveShape::Plane);
    assert(plane && plane->materials.size() == 1);
    auto model = *plane;
    auto& mat = model.materials.front();
    mat.baseColorFactor = {1, 1, 1, 1};
    mat.sampler.filter = TextureFilter::Nearest;
    mat.sampler.addressU = TextureAddressMode::Clamp;
    mat.sampler.addressV = TextureAddressMode::Clamp;
    mat.baseColorImageData = twoColors;
    const auto decoded = WicImageDecoder{}.DecodePreview(twoColors);
    assert(decoded && decoded->width == 2 && decoded->height == 2);
    const auto tile = CreateModelThumbnail(model);
    assert(tile && tile->width == 160 && tile->height == 160);
    size_t red = 0, green = 0;
    for (size_t i = 0; i < tile->rgbaPixels.size(); i += 4) {
        const auto* p = tile->rgbaPixels.data() + i;
        if (p[0] > 70 && p[0] > 2*p[1] && p[0] > 2*p[2]) {
            ++red;
        }
        if (p[1] > 70 && p[1] > 2*p[0] && p[1] > 2*p[2]) {
            ++green;
        }
    }
    assert(red > 500 && green > 500);

    const auto empty = CreateImageThumbnail(DecodedImage{});
    mat.baseColorImageData = mask;
    mat.alphaCutoff = .5f;
    const auto cut = CreateModelThumbnail(model);
    mat.alphaCutoff = -1.f;
    const auto opaque = CreateModelThumbnail(model);
    assert(cut && opaque);
    size_t removed = 0, kept = 0;
    for (size_t i = 0; i < tile->rgbaPixels.size(); i += 4) {
        const auto differs = [&](const DecodedImage& image) {
            return !std::equal(image.rgbaPixels.begin() + i, image.rgbaPixels.begin() + i + 4,
                empty.rgbaPixels.begin() + i);
        };
        if (differs(*opaque)) {
            if (differs(*cut)) {
                ++kept;
            } else {
                ++removed;
            }
        }
    }
    assert(removed > 500 && kept > 500);

    // A fully masked surface must not write depth. An identical unmasked surface
    // submitted afterwards remains visible, instead of being hidden by the cutout.
    mat.baseColorImageData = transparent;
    mat.alphaCutoff = .5f;
    const auto allCut = CreateModelThumbnail(model);
    assert(allCut && allCut->rgbaPixels == empty.rgbaPixels);
    auto behind = *plane;
    behind.materials.front().baseColorFactor = {0, 1, 0, 1};
    const ModelThumbnailPart composed[]{
        {&model, -1, Matrix4x4::Identity(), {1, 1, 1, 1}},
        {&behind, -1, Matrix4x4::Identity(), {1, 1, 1, 1}}
    };
    const auto combined = CreateModelThumbnail(composed);
    const auto onlyBehind = CreateModelThumbnail(behind);
    assert(combined && onlyBehind && combined->rgbaPixels == onlyBehind->rgbaPixels);

    // Identical geometry and albedo, changed PBR metadata / texture. CPU tiles
    // should be distinct but are not required to match the runtime frame pixelwise.
    mat.baseColorImageData.clear();
    mat.alphaCutoff = -1.f;
    mat.metallicFactor = 0.f;
    mat.roughnessFactor = 1.f;
    const auto rough = CreateModelThumbnail(model);
    mat.metallicFactor = .75f;
    mat.roughnessFactor = .15f;
    const auto metal = CreateModelThumbnail(model);
    assert(rough && metal && rough->rgbaPixels != metal->rgbaPixels);
    mat.normalImageData = normalMap;
    const auto normal = CreateModelThumbnail(model);
    assert(normal && normal->rgbaPixels != metal->rgbaPixels);
    mat.baseColorImageData = {0x01, 0x02, 0x03};
    const auto corrupt = CreateModelThumbnail(model);
    assert(corrupt && corrupt->rgbaPixels == normal->rgbaPixels);
    assert(!WicImageDecoder{}.DecodePreview(mat.baseColorImageData));
}
