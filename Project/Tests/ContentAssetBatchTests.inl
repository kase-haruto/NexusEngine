#include "Editor/Services/AssetBatchEditService.h"
#include "Editor/Gui/ContentBrowser/AssetBatchEditDialog.h"
#include "Editor/Services/ContentMutationService.h"
#include "ThirdParty/nlohmann/json.hpp"
#include <thread>

// 独立fixture: previewは書き込まない。実既存Mutation/設定/sidecar/Undoの経路を検証。
void ContentAssetBatchTests() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/ContentAssetBatchTests") / *uuid;
    const auto assetRoot = root / "Assets";
    std::filesystem::create_directories(assetRoot);
    const auto a = assetRoot / "A.png", b = assetRoot / "B.png", unsupported = assetRoot / "NoIdentity.txt";
    std::ofstream(a) << "A";
    std::ofstream(b) << "B";
    std::ofstream(unsupported) << "No identity";
    AssetCatalog catalog(assetRoot);
    auto services = std::make_shared<ContentBrowserServices>();
    services->AddRoot("Content", "browser.assets", "folder", catalog);
    const auto aId = EnsureAssetIdentity(assetRoot, a), bId = EnsureAssetIdentity(assetRoot, b);
    assert(aId && bId);
    const auto metaA = std::filesystem::path(a.wstring() + L".nxmeta");
    const auto metaB = std::filesystem::path(b.wstring() + L".nxmeta");
    const auto sameText = [](const std::filesystem::path& path, const Result<std::string>& expected) {
        const auto actual = ContentMetadataProvider::Text(path);
        return actual && expected && *actual == *expected;
    };
    auto rawMetaA = ContentMetadataProvider::Text(metaA), rawMetaB = ContentMetadataProvider::Text(metaB);
    assert(rawMetaA && rawMetaB);
    // 未知のsidecar keyも消さず、タグを追記する。
    auto json = nlohmann::json::parse(*rawMetaA);
    json["preservedField"] = "keep";
    assert(WriteFileAtomically(metaA, json.dump()));
    rawMetaA = ContentMetadataProvider::Text(metaA);
    assert(rawMetaA);
    const auto registry = assetRoot / ".nexusassets.json";
    const auto registryBefore = ContentMetadataProvider::Text(registry);
    assert(registryBefore);
    const std::vector selection{a, b, unsupported};

    AssetBatchOptions options;
    options.mode = AssetBatchMode::AddTag;
    options.tag = "廃墟";
    EditorHistory history;
    const auto plan = AssetBatchEditService::Prepare(*services, selection, options);
    assert(plan && plan->ChangedCount() == 2 && plan->rows.size() == 3 &&
        plan->rows.back().statusKey == "cb.batch.noIdentity");
    assert(sameText(metaA, rawMetaA) && sameText(metaB, rawMetaB));
    assert(!std::filesystem::exists(std::filesystem::path(unsupported.wstring() + L".nxmeta")));
    assert(AssetBatchEditService::Publish(services, *plan, history));
    auto tagsA = ContentMetadataProvider::Read(a, assetRoot, false);
    auto tagsB = ContentMetadataProvider::Read(b, assetRoot, false);
    assert(tagsA && tagsB && tagsA->fields.at("Tags") == "廃墟" && tagsB->fields.at("Tags") == "廃墟");
    const auto tagged = ContentMetadataProvider::Text(metaA);
    assert(tagged && nlohmann::json::parse(*tagged).at("preservedField") == "keep");
    assert(ReadAssetIdentity(assetRoot, a) == *aId && ReadAssetIdentity(assetRoot, b) == *bId);
    assert(sameText(registry, registryBefore));
    assert(history.Undo() && sameText(metaA, rawMetaA) &&
        sameText(metaB, rawMetaB) && !history.CanUndo());
    assert(history.Redo() && sameText(metaA, tagged));
    // 競合は片方だけ上書きせず、履歴位置も維持する。
    const auto beforeExternal = ContentMetadataProvider::Text(metaB);
    assert(beforeExternal);
    assert(WriteFileAtomically(metaB, *beforeExternal + "\n"));
    assert(!history.Undo() && sameText(metaA, tagged));
    assert(WriteFileAtomically(metaB, *beforeExternal));
    assert(history.Undo());

    // Renameは衝突を全件検査し、実既存Mutationへ渡してUUID/Undoを維持する。
    options = {};
    options.prefix = "New_";
    const std::vector renameSelection{a, b};
    const auto newA = assetRoot / "New_A.png", newB = assetRoot / "New_B.png";
    std::ofstream(newA) << "collision";
    const auto conflict = AssetBatchEditService::Prepare(*services, renameSelection, options);
    assert(conflict && conflict->HasConflicts() && !AssetBatchEditService::RenameMoves(*services, *conflict));
    assert(std::filesystem::remove(newA));
    const auto rename = AssetBatchEditService::Prepare(*services, renameSelection, options);
    assert(rename && rename->ChangedCount() == 2 && !rename->HasConflicts());
    const auto moves = AssetBatchEditService::RenameMoves(*services, *rename);
    assert(moves && moves->size() == 2);
    ContentMutationService mutation;
    assert(mutation.Start(assetRoot, *moves));
    for (int i = 0; i < 500 && mutation.Busy(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        mutation.Poll();
    }
    assert(mutation.Plan() && mutation.Publish(services->documents, history, services->fileRevision));
    assert(ReadAssetIdentity(assetRoot, newA) == *aId && ReadAssetIdentity(assetRoot, newB) == *bId);
    const auto resolvedA = ResolveAssetIdentity(assetRoot, *aId), resolvedB = ResolveAssetIdentity(assetRoot, *bId);
    assert(resolvedA && resolvedB && SameFilePath(*resolvedA, newA) && SameFilePath(*resolvedB, newB));
    assert(history.Undo() && ReadAssetIdentity(assetRoot, a) == *aId && ReadAssetIdentity(assetRoot, b) == *bId);
    assert(history.Redo() && ReadAssetIdentity(assetRoot, newA) == *aId);
    assert(history.Undo());

    // 実次回Reimportのorigin設定だけを変更。Importファイル本体は書き換えない。
    wchar_t* previous = nullptr;
    size_t envLength = 0;
    _wdupenv_s(&previous, &envLength, L"LOCALAPPDATA");
    _wputenv_s(L"LOCALAPPDATA", (root / "User").c_str());
    EditorSettingsStore settings;
    settings.Load(root);
    services->settings = &settings;
    const ContentReference referenceA{"Content", *aId}, referenceB{"Content", *bId};
    const std::vector<std::pair<ContentReference, ContentImportOrigin>> origins{
        {referenceA, {root / "ExternalA.png", "hashA", true}},
        {referenceB, {root / "ExternalB.png", "hashB", true}}};
    assert(services->RememberOrigins(origins));
    options.mode = AssetBatchMode::ReimportDependencies;
    options.dependencies = false;
    const auto imports = AssetBatchEditService::Prepare(*services, selection, options);
    assert(imports && imports->ChangedCount() == 2 && imports->rows.back().statusKey == "cb.batch.noOrigin");
    const auto beforeA = ContentMetadataProvider::Text(a), beforeB = ContentMetadataProvider::Text(b);
    assert(services->Origin(referenceA)->dependencies && services->Origin(referenceB)->dependencies);
    assert(AssetBatchEditService::Publish(services, *imports, history));
    assert(!services->Origin(referenceA)->dependencies && !services->Origin(referenceB)->dependencies);
    EditorSettingsStore reload;
    reload.Load(root);
    auto independent = std::make_shared<ContentBrowserServices>();
    independent->settings = &reload;
    assert(!independent->Origin(referenceA)->dependencies && independent->Origin(referenceA)->hash == "hashA");
    assert(history.Undo() && services->Origin(referenceA)->dependencies && services->Origin(referenceB)->dependencies);
    assert(history.Redo() && !services->Origin(referenceA)->dependencies);
    assert(sameText(a, beforeA) && sameText(b, beforeB));
    services->settings = nullptr;
    _wputenv_s(L"LOCALAPPDATA", previous ? previous : L"");
    std::free(previous);
    std::cout << "PASS: Content batch preview/rename, tag sidecars and reimport preference with Undo/Redo.\n";
}
