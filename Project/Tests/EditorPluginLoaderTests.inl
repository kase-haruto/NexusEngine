#include "Editor/Services/EditorPluginLoader.h"
#include "Foundation/Utility/String/ConvertString.h"
#include <fstream>

// Fixture DLLは意図的にPEでない。Discoverがコード実行せず候補化し、明示Loadのみ拒否する。
void EditorPluginLoaderIntegration() {
    const auto uuid = CreateUuid();
    assert(uuid);
    const auto root = std::filesystem::absolute("Generated/EditorPluginLoaderTests") / *uuid;
    std::filesystem::create_directories(root);
    const auto absent = EditorPluginLoader::Discover(root);
    assert(absent && absent->candidates.empty());
    const auto base = root / "EditorPlugins";
    const auto write = [&](std::string_view id, std::string_view manifest) {
        const auto path = base / ConvertString(std::string(id));
        std::filesystem::create_directories(path);
        std::ofstream(path / "plugin.json", std::ios::binary) << manifest;
        std::ofstream(path / "sample.dll", std::ios::binary) << "Not an executable";
    };
    write("com.example.good", R"({"schemaVersion":1,"id":"com.example.good","library":"sample.dll","name":"Good"})");
    write("bad.id", R"({"schemaVersion":1,"id":"not.matching","library":"sample.dll"})");
    write("bad.escape", R"({"schemaVersion":1,"id":"bad.escape","library":"../sample.dll"})");
    write("bad.abs", R"({"schemaVersion":1,"id":"bad.abs","library":"C:\\sample.dll"})");
    write("bad.unc", R"({"schemaVersion":1,"id":"bad.unc","library":"\\\\server\\sample.dll"})");
    write("bad.ads", R"({"schemaVersion":1,"id":"bad.ads","library":"sample.dll:payload.dll"})");
    write("bad.ext", R"({"schemaVersion":1,"id":"bad.ext","library":"sample.exe"})");
    write("bad.duplicate", R"({"schemaVersion":1,"id":"bad.duplicate","id":"bad.duplicate","library":"sample.dll"})");
    write("bad.version", R"({"schemaVersion":4294967297,"id":"bad.version","library":"sample.dll"})");
    write("bad.large", std::string(65537, 'x'));
    const auto result = EditorPluginLoader::Discover(root);
    assert(result && result->candidates.size() == 1 && result->warnings.size() == 9);
    const auto approved = result->candidates.front();
    assert(approved.id == "com.example.good" && approved.name == "Good" &&
        approved.manifestSha256.size() == 64 && approved.librarySha256.size() == 64);
    // 不正PEの候補化だけでは実行されず、OSの明示Loadでのみ失敗する。
    const NexusEditorImGuiLayoutV1 layout{};
    assert(!EditorPluginLoader::LoadApproved(root, approved, layout));
    std::ofstream(approved.library, std::ios::binary | std::ios::trunc) << "Changed since approval";
    const auto changed = EditorPluginLoader::LoadApproved(root, approved, layout);
    assert(!changed && changed.error().GetMessageText().find("fingerprint") != std::string::npos);
    const auto revised = EditorPluginLoader::Discover(root);
    assert(revised && revised->candidates.size() == 1 &&
        revised->candidates.front().librarySha256 != approved.librarySha256);
    assert(!EditorPluginLoader::LoadApproved(root.parent_path(), approved, layout));
    // Hardlinkもreparse作成権限を要しないWindows fixtureで確実に拒否する。
    const auto link = root / "outside.dll";
    std::error_code error;
    std::filesystem::create_hard_link(approved.library, link, error);
    if (!error) {
        const auto hardLinked = EditorPluginLoader::Discover(root);
        assert(hardLinked && hardLinked->candidates.empty());
    }
    // directory symlink/junctionを作成可能な環境のみreparse fixtureを検証する。
    error.clear();
    std::filesystem::create_directory_symlink(base / "com.example.good", base / "bad.reparse", error);
    if (!error) {
        const auto reparse = EditorPluginLoader::Discover(root);
        assert(reparse && std::ranges::none_of(reparse->candidates, [](const auto& candidate) {
            return candidate.id == "bad.reparse";
        }));
    }
    std::cout << "PASS: Editor plugin manifest discovery, bounded schema/path checks, approval fingerprint and invalid DLL rejection.\n";
}
