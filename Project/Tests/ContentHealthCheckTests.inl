#include "Editor/Services/ContentHealthCheck.h"
#include <chrono>
#include <thread>

// 実際の登録root/依存Graph/worker/Reveal要求を通す。実Project・GPU・sidecar生成には触れない。
void ContentHealthCheckIntegration() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto base = std::filesystem::absolute("Generated/ContentHealthCheckTests") / *uuid;
    const auto assets = base / "Assets", levels = base / "Levels", engine = base / "Engine";
    std::filesystem::create_directories(assets);
    std::filesystem::create_directories(levels);
    std::filesystem::create_directories(engine);
    const auto used = assets / "Used.gltf", unused = assets / "Unused.gltf";
    const auto brokenModel = assets / "Broken.gltf", badTexture = assets / "Invalid.png";
    const auto hdr = assets / "Unverified.hdr", unknown = assets / "unknown.bin";
    std::ofstream(used) << R"({"asset":{"version":"2.0"},"images":[{"uri":"Invalid.png"},{"uri":"Missing.png"}]})";
    std::ofstream(unused) << R"({"asset":{"version":"2.0"}})";
    std::ofstream(brokenModel) << "{invalid";
    std::ofstream(badTexture) << "Not a PNG";
    std::ofstream(hdr) << "Not inspected by WIC";
    std::ofstream(unknown) << "Unsupported";
    std::ofstream(levels / "Scene.level") << R"(MODEL "Used.gltf")";
    std::ofstream(engine / "ReadOnly.gltf") << "{not scanned";
    AssetCatalog catalog(assets), levelCatalog(levels), readOnly(engine, true);
    ContentBrowserServices services;
    services.AddRoot("Content", "browser.assets", "folder", catalog);
    services.AddRoot("Levels", "asset.level", "folder", levelCatalog);
    services.AddRoot("Engine", "cb.engineContentRoot", "folder", readOnly, true);

    ContentHealthCheck check;
    const auto run = [&](const std::string& recent = {}) {
        assert(check.Start(services, recent));
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (check.Busy() && std::chrono::steady_clock::now() < limit) {
            services.Poll();
            check.Poll(services);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(!check.Busy() && check.Status() == ContentHealthCheck::State::Ready);
        assert(!check.Stale(services));
    };
    run("Import fixture rejected");
    const auto kind = static_cast<size_t>(ContentHealthKind::Count);
    assert(check.Report().counts.size() == kind);
    const auto findIssue = [&](ContentHealthKind target, const std::filesystem::path& file, std::string_view detail = {}) {
        for (size_t index = 0; index < check.Report().issues.size(); ++index) {
            const auto& issue = check.Report().issues[index];
            if (issue.kind == target && issue.file == file && (detail.empty() || issue.detail.find(detail) != std::string::npos)) {
                return std::optional<size_t>{index};
            }
        }
        return std::optional<size_t>{};
    };
    const auto reportUnused = findIssue(ContentHealthKind::UnusedCandidate, unused);
    const auto missing = findIssue(ContentHealthKind::MissingReferenceCandidate, used, "Missing.png");
    assert(reportUnused && missing);
    assert(findIssue(ContentHealthKind::AssetValidation, brokenModel));
    assert(findIssue(ContentHealthKind::AssetValidation, badTexture));
    assert(findIssue(ContentHealthKind::RecentImportError, {}, "Import fixture rejected"));
    assert(!findIssue(ContentHealthKind::UnusedCandidate, used));
    assert(!findIssue(ContentHealthKind::UnusedCandidate, badTexture));
    assert(!findIssue(ContentHealthKind::UnusedCandidate, levels / "Scene.level"));
    assert(!findIssue(ContentHealthKind::UnusedCandidate, unknown));
    assert(!findIssue(ContentHealthKind::AssetValidation, hdr));
    assert(check.Report().indexedFiles == 7 && check.Report().readOnlyRoots == 1);
    assert(check.Report().unparsedFiles >= 3 && check.Report().unsupportedValidation >= 2);
    for (const auto& issue : check.Report().issues) {
        assert(issue.file.empty() || issue.file.parent_path() != engine);
    }
    assert(check.Reveal(services, *missing) && services.revealAsset == used);
    assert(services.Selected().empty());
    services.revealAsset.reset();
    for (const auto& file : {used, unused, brokenModel, badTexture}) {
        assert(!std::filesystem::exists(std::filesystem::path(file.wstring() + L".nxmeta")));
    }
    assert(!std::filesystem::exists(assets / ".nexusassets.json"));

    // watcherを止めた状態でも、実ファイルが移動されれば古い行からのRevealを拒否する。
    std::filesystem::rename(unused, assets / "Moved.gltf");
    assert(!check.Reveal(services, *reportUnused) && !services.revealAsset);
    catalog.Refresh();
    services.Poll();
    assert(check.Stale(services) && !check.Reveal(services, *missing));
    // 明示再検査のFresh結果が移動先を反映する。
    run();
    assert(findIssue(ContentHealthKind::UnusedCandidate, assets / "Moved.gltf"));
    assert(!findIssue(ContentHealthKind::UnusedCandidate, unused));
    assert(!findIssue(ContentHealthKind::RecentImportError, {}));

    assert(check.Start(services, {}));
    check.Cancel();
    check.Poll(services);
    assert(!check.Busy() && check.Status() == ContentHealthCheck::State::Cancelled && check.Report().issues.empty());
    // Graph workerは共有依存ビューを妨げない。次回の明示要求で正常に再利用する。
    run();
    assert(findIssue(ContentHealthKind::UnusedCandidate, assets / "Moved.gltf"));
    std::cout << "PASS: Asset health actual dependency worker, missing/unused candidates, validation, import message, safe reveal, rescan and cancellation.\n";
}
