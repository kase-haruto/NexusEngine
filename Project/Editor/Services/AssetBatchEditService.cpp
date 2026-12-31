#include "AssetBatchEditService.h"
#include "ContentBrowserServices.h"
#include "ContentMetadata.h"
#include "EditorHistory.h"
#include "EditorSettings.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "ThirdParty/nlohmann/json.hpp"
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace NexusEngine {
namespace {
using Json = nlohmann::json;
Error BatchError(std::string message) {
    return Error(ErrorCategory::Resource, 303, std::move(message));
}

std::filesystem::path Utf8Path(const std::string& text) {
    return std::filesystem::path(reinterpret_cast<const char8_t*>(text.c_str()));
}

// Windowsの予約名・ADS・trailing dot/spaceも拒否する。拡張子は元のfileから引き継ぐ。
bool SafeName(const std::string& name) {
    if (name.empty() || name.size() > 180 || name.find_first_of("<>:\"/\\|?*") != std::string::npos ||
        name.back() == '.' || name.back() == ' ' ||
        std::ranges::any_of(name, [](unsigned char c) { return c < 32; })) {
        return false;
    }
    const auto wide = Utf8Path(name).wstring();
    auto stem = wide.substr(0, wide.find(L'.'));
    std::ranges::transform(stem, stem.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towupper(ch)); });
    if (stem == L"CON" || stem == L"PRN" || stem == L"AUX" || stem == L"NUL" ||
        stem == L"CONIN$" || stem == L"CONOUT$") {
        return false;
    }
    return !(stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) &&
        ((stem.back() >= L'0' && stem.back() <= L'9') || stem.back() == L'¹' ||
          stem.back() == L'²' || stem.back() == L'³'));
}

std::string TagsLabel(const std::vector<std::string>& tags) {
    std::string result;
    for (const auto& tag : tags) {
        if (!result.empty()) {
            result += ", ";
        }
        result += tag;
    }
    return result;
}

void Mark(AssetBatchRow& row, std::string key, bool conflict = false) {
    row.statusKey = std::move(key);
    row.changed = false;
    row.conflict = conflict;
}

bool MatchesResolvedIdentity(const AssetBatchRow& row) {
    if (row.identity.empty()) {
        return false;
    }
    const auto resolved = ResolveAssetIdentity(row.root, row.identity);
    return resolved && SameFilePath(*resolved, row.file);
}

bool ValidSource(const AssetBatchRow& row, const ContentBrowserServices& services, bool strict = true) {
    const auto owner = services.RootFor(row.file);
    if (!owner || services.roots[*owner].id != row.rootId || services.roots[*owner].readOnly ||
        services.roots[*owner].source || !SameFilePath(services.roots[*owner].catalog->Root(), row.root) ||
        services.documents.Dirty(row.file)) {
        return false;
    }
    std::error_code error;
    const auto checked = ResolveFileWithinRoot(row.root, AssetCatalog::Utf8(row.file.lexically_relative(row.root)));
    return checked && SameFilePath(*checked, row.file) && std::filesystem::is_regular_file(*checked, error) && !error &&
        (!strict || (std::filesystem::file_size(*checked, error) == row.bytes && !error &&
            std::filesystem::last_write_time(*checked, error) == row.stamp && !error)) &&
        ReadAssetIdentity(row.root, row.file) == row.identity;
}

bool VacantTarget(const AssetBatchRow& row) {
    const auto target = ResolveFileWithinRoot(row.root, AssetCatalog::Utf8(row.target.lexically_relative(row.root)));
    const auto meta = ResolveFileWithinRoot(row.root,
        AssetCatalog::Utf8(row.target.lexically_relative(row.root)) + ".nxmeta");
    std::error_code error;
    return target && meta && SameFilePath(*target, row.target) &&
        !std::filesystem::exists(*target, error) && !error && !std::filesystem::exists(*meta, error) && !error;
}

void PrepareRename(AssetBatchRow& row, const AssetBatchOptions& options, size_t number) {
    auto name = AssetCatalog::Utf8(row.file.stem());
    row.beforeLabel = AssetCatalog::Utf8(row.file.filename());
    if (!options.find.empty()) {
        size_t offset = 0;
        while ((offset = name.find(options.find, offset)) != std::string::npos) {
            name.replace(offset, options.find.size(), options.replace);
            offset += options.replace.size();
        }
    }
    name = options.prefix + name + options.suffix;
    if (options.number) {
        const auto value = std::to_string(number);
        name += "_" + std::string(value.size() < 3 ? 3 - value.size() : 0, '0') + value;
    }
    if (!SafeName(name)) {
        Mark(row, "cb.batch.invalidName", true);
        return;
    }
    row.target = row.file.parent_path() / (Utf8Path(name).wstring() + row.file.extension().wstring());
    row.afterLabel = AssetCatalog::Utf8(row.target.filename());
    if (row.file == row.target) {
        Mark(row, "cb.batch.unchanged");
        return;
    }
    // 大小文字だけの変更や既存宛先・sidecarは、既存Mutationの契約どおり上書きしない。
    if (SameFilePath(row.file, row.target) || !VacantTarget(row)) {
        Mark(row, "cb.batch.collision", true);
        return;
    }
    row.changed = true;
}

// 既存version1 identity sidecarを拡張する。ID発行・registry更新はタグ操作の範囲外。
// 無関係なJSONキーと元のbyte列を履歴に保持する。
void PrepareTags(AssetBatchRow& row, const AssetBatchOptions& options) {
    if (!MatchesResolvedIdentity(row)) {
        Mark(row, "cb.batch.noIdentity");
        return;
    }
    const auto meta = ResolveFileWithinRoot(row.root, AssetCatalog::Utf8(row.file.lexically_relative(row.root)) + ".nxmeta");
    if (!meta || !SameFilePath(*meta, std::filesystem::path(row.file.wstring() + L".nxmeta"))) {
        Mark(row, "cb.batch.badMetadata");
        return;
    }
    row.sidecar = *meta;
    const auto current = ContentMetadataProvider::Text(row.sidecar, 65536);
    if (!current) {
        Mark(row, "cb.batch.badMetadata");
        return;
    }
    try {
        auto json = Json::parse(*current);
        if (!json.is_object() || json.at("version") != 1 ||
            json.at("id").get<std::string>() != row.identity.substr(8)) {
            Mark(row, "cb.batch.badMetadata");
            return;
        }
        auto tags = json.value("editorTags", std::vector<std::string>{});
        if (tags.size() > 64 || std::ranges::any_of(tags, [](const auto& tag) {return tag.size() > 128;})) {
            Mark(row, "cb.batch.badMetadata");
            return;
        }
        row.beforeLabel = TagsLabel(tags);
        if (options.mode == AssetBatchMode::AddTag) {
            if (std::ranges::find(tags, options.tag) == tags.end()) {
                if (tags.size() == 64) {
                    Mark(row, "cb.batch.tagLimit");
                    return;
                }
                tags.push_back(options.tag);
            }
        } else {
            std::erase(tags, options.tag);
        }
        row.afterLabel = TagsLabel(tags);
        if (row.beforeLabel == row.afterLabel) {
            Mark(row, "cb.batch.unchanged");
            return;
        }
        json["editorTags"] = tags;
        row.before = *current;
        row.after = json.dump(2) + "\n";
        if (row.after.size() > 65536) {
            Mark(row, "cb.batch.tagLimit");
            return;
        }
        row.changed = true;
    } catch (const std::exception&) {
        Mark(row, "cb.batch.badMetadata");
    }
}

void PrepareImport(AssetBatchRow& row, const ContentBrowserServices& services, const AssetBatchOptions& options) {
    if (!services.settings || !MatchesResolvedIdentity(row)) {
        Mark(row, "cb.batch.noOrigin");
        return;
    }
    row.settingKey = "import:" + row.rootId + ":" + row.identity;
    const auto found = services.settings->user.contentBrowser.find(row.settingKey);
    const auto origin = services.Origin({row.rootId, row.identity});
    if (!origin || found == services.settings->user.contentBrowser.end()) {
        Mark(row, "cb.batch.noOrigin");
        return;
    }
    try {
        auto json = Json::parse(found->second);
        const bool previous = json.value("dependencies", true);
        row.beforeLabel = previous ? "cb.batch.enabled" : "cb.batch.disabled";
        row.afterLabel = options.dependencies ? "cb.batch.enabled" : "cb.batch.disabled";
        if (previous == options.dependencies) {
            Mark(row, "cb.batch.unchanged");
            return;
        }
        json["dependencies"] = options.dependencies;
        row.before = found->second;
        row.after = json.dump();
        row.changed = true;
    } catch (const std::exception&) {
        Mark(row, "cb.batch.noOrigin");
    }
}

// registryとGUIDが一致するものだけを書き込む。別fileに同じpathが再利用された場合も拒否。
bool ValidSidecar(const AssetBatchRow& row, bool forward) {
    const auto checked = ResolveFileWithinRoot(row.root, AssetCatalog::Utf8(row.sidecar.lexically_relative(row.root)));
    if (!checked || !SameFilePath(*checked, row.sidecar) || ReadAssetIdentity(row.root, row.file) != row.identity ||
        !MatchesResolvedIdentity(row)) {
        return false;
    }
    const auto value = ContentMetadataProvider::Text(*checked, 65536);
    return value && *value == (forward ? row.before : row.after);
}

Result<void> WriteTag(const AssetBatchRow& row, bool forward) {
    return WithFileLock(row.sidecar, [&]() -> Result<void> {
        if (!ValidSidecar(row, forward)) {
            return std::unexpected(BatchError("Asset sidecar changed after preview."));
        }
        return WriteFileAtomically(row.sidecar, forward ? row.after : row.before);
    });
}

Result<void> ApplyTags(const AssetBatchPlan& plan, const ContentBrowserServices& services, bool forward, bool strict) {
    for (const auto& row : plan.rows) {
        if (row.changed && (!ValidSource(row, services, strict) || !ValidSidecar(row, forward))) {
            return std::unexpected(BatchError("Asset or tag metadata changed after preview."));
        }
    }
    std::vector<const AssetBatchRow*> written;
    for (const auto& row : plan.rows) {
        if (!row.changed) {
            continue;
        }
        if (const auto result = WriteTag(row, forward); !result) {
            bool restored = true;
            for (auto it = written.rbegin(); it != written.rend(); ++it) {
                if (!WriteTag(**it, !forward)) {
                    restored = false;
                }
            }
            return std::unexpected(BatchError(restored ? result.error().GetMessageText() :
                "Tag update failed; rollback conflicted with an outside edit. Review affected sidecars."));
        }
        written.push_back(&row);
    }
    return {};
}

Result<void> ApplyImport(const AssetBatchPlan& plan, ContentBrowserServices& services, bool forward, bool strict) {
    auto* settings = services.settings;
    if (!settings || settings->UserDirectory() != plan.settingsUserDirectory ||
        settings->ProjectDirectory() != plan.settingsProjectDirectory) {
        return std::unexpected(BatchError("The original project settings are unavailable."));
    }
    // User.settingsは既存のquoted key/value形式。原本の各対象originも照合してからUI設定へ反映。
    // 別Editorの再Import等で対象行が変更された場合は古いpreviewを上書きしない。
    std::ifstream input(NativeFilePath(settings->UserDirectory() / "User.settings"));
    if (!input) {
        return std::unexpected(BatchError("Local import settings are unavailable."));
    }
    std::map<std::string, std::string> disk;
    std::string line, key, value;
    while (std::getline(input, line)) {
        std::istringstream stream(line);
        if (stream >> key >> std::quoted(value) && key.starts_with("contentBrowser.import:")) {
            disk[key.substr(std::string_view("contentBrowser.").size())] = value;
        }
    }
    input.close();
    // 対象のoriginだけを照合・変更し、他Assetのoriginや現在のUI設定は維持する。
    for (const auto& row : plan.rows) {
        if (!row.changed) {
            continue;
        }
        const auto actual = settings->user.contentBrowser.find(row.settingKey);
        const auto persisted = disk.find(row.settingKey);
        if (!ValidSource(row, services, strict) || !MatchesResolvedIdentity(row) || actual == settings->user.contentBrowser.end() ||
            actual->second != (forward ? row.before : row.after) || persisted == disk.end() ||
            persisted->second != (forward ? row.before : row.after)) {
            return std::unexpected(BatchError("Imported asset or origin changed after preview."));
        }
    }
    for (const auto& row : plan.rows) {
        if (row.changed) {
            settings->user.contentBrowser[row.settingKey] = forward ? row.after : row.before;
        }
    }
    if (!settings->SaveUser()) {
        for (const auto& row : plan.rows) {
            if (row.changed) {
                settings->user.contentBrowser[row.settingKey] = forward ? row.before : row.after;
            }
        }
        return std::unexpected(BatchError("Could not save reimport settings."));
    }
    return {};
}

Result<void> Apply(const AssetBatchPlan& plan, ContentBrowserServices& services, bool forward, bool strict) {
    if (plan.mode == AssetBatchMode::ReimportDependencies) {
        return ApplyImport(plan, services, forward, strict);
    }
    return ApplyTags(plan, services, forward, strict);
}
}

size_t AssetBatchPlan::ChangedCount() const {
    return static_cast<size_t>(std::ranges::count_if(rows, [](const auto& row) { return row.changed; }));
}
bool AssetBatchPlan::HasConflicts() const {
    return std::ranges::any_of(rows, [](const auto& row) { return row.conflict; });
}

Result<AssetBatchPlan> AssetBatchEditService::Prepare(const ContentBrowserServices& services,
    std::span<const std::filesystem::path> files, const AssetBatchOptions& options) {
    if (files.empty() || files.size() > 256) {
        return std::unexpected(BatchError("Select 1 to 256 asset files."));
    }
    if ((options.mode == AssetBatchMode::AddTag || options.mode == AssetBatchMode::RemoveTag) &&
        (options.tag.empty() || options.tag.size() > 128 ||
         std::ranges::any_of(options.tag, [](unsigned char c) { return c < 32; }))) {
        return std::unexpected(BatchError("Enter one tag (1–128 UTF-8 bytes; no control characters)."));
    }
    AssetBatchPlan plan;
    plan.mode = options.mode;
    if (services.settings) {
        plan.settingsUserDirectory = services.settings->UserDirectory();
        plan.settingsProjectDirectory = services.settings->ProjectDirectory();
    }
    std::optional<size_t> renameRoot;
    size_t number = 0;
    // 選択snapshotの順を連番に使い、Preview内に対象外も全て列挙する。
    for (const auto& file : files) {
        AssetBatchRow row;
        row.file = file;
        const auto owner = services.RootFor(file);
        if (!owner || services.roots[*owner].readOnly || services.roots[*owner].source) {
            Mark(row, "cb.batch.readOnly");
        } else if (std::ranges::any_of(plan.rows, [&](const auto& previous) { return SameFilePath(previous.file, file); })) {
            Mark(row, "cb.batch.duplicate");
        } else {
            const auto& root = services.roots[*owner];
            row.root = root.catalog->Root();
            row.rootId = root.id;
            const auto checked = ResolveFileWithinRoot(row.root, AssetCatalog::Utf8(file.lexically_relative(row.root)));
            std::error_code error;
            if (!checked || !SameFilePath(*checked, file) || !std::filesystem::is_regular_file(*checked, error) ||
                error || root.catalog->Types().Classify(file, false).source ||
                file.extension() == ".nxmeta" || file.filename() == ".nexusassets.json") {
                Mark(row, "cb.batch.unsupported");
            } else if (services.documents.Dirty(file)) {
                Mark(row, "cb.batch.dirty");
            } else {
                row.bytes = std::filesystem::file_size(file, error);
                if (!error) {
                    row.stamp = std::filesystem::last_write_time(file, error);
                }
                row.identity = ReadAssetIdentity(row.root, file);
                if (error) {
                    Mark(row, "cb.batch.unsupported");
                } else if (options.mode == AssetBatchMode::Rename) {
                    if (renameRoot && *renameRoot != *owner) {
                        Mark(row, "cb.batch.otherRoot");
                    } else {
                        renameRoot = owner;
                        PrepareRename(row, options, ++number);
                    }
                } else if (options.mode == AssetBatchMode::ReimportDependencies) {
                    PrepareImport(row, services, options);
                } else {
                    PrepareTags(row, options);
                }
            }
        }
        plan.rows.push_back(std::move(row));
    }
    if (plan.mode == AssetBatchMode::Rename) {
        for (size_t i = 0; i < plan.rows.size(); ++i) {
            auto& row = plan.rows[i];
            if (!row.changed) {
                continue;
            }
            for (size_t j = i + 1; j < plan.rows.size(); ++j) {
                auto& other = plan.rows[j];
                if (other.changed && SameFilePath(row.target, other.target)) {
                    Mark(row, "cb.batch.collision", true);
                    Mark(other, "cb.batch.collision", true);
                }
            }
        }
    }
    return plan;
}

Result<std::vector<std::pair<std::filesystem::path, std::filesystem::path>>> AssetBatchEditService::RenameMoves(
    const ContentBrowserServices& services, const AssetBatchPlan& plan) {
    if (plan.mode != AssetBatchMode::Rename || plan.HasConflicts() || plan.ChangedCount() == 0) {
        return std::unexpected(BatchError("No conflict-free rename plan."));
    }
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moves;
    for (const auto& row : plan.rows) {
        if (!row.changed) {
            continue;
        }
        if (!ValidSource(row, services) || !VacantTarget(row)) {
            return std::unexpected(BatchError("A source or target changed after preview. Prepare again."));
        }
        moves.emplace_back(row.file, row.target);
    }
    return moves;
}

Result<void> AssetBatchEditService::Publish(std::shared_ptr<ContentBrowserServices> services,
    const AssetBatchPlan& plan, EditorHistory& history) {
    if (!services || plan.mode == AssetBatchMode::Rename || plan.HasConflicts() || plan.ChangedCount() == 0) {
        return std::unexpected(BatchError("No valid metadata changes."));
    }
    if (const auto result = Apply(plan, *services, true, true); !result) {
        return result;
    }
    // UI/Panelは破棄できる。履歴は値planを保持し、元Workspaceが無い時には安全に失敗する。
    const auto snapshot = std::make_shared<AssetBatchPlan>(plan);
    const std::weak_ptr<ContentBrowserServices> owner = services;
    const auto undoRedo = [snapshot, owner](bool forward) {
        const auto live = owner.lock();
        if (!live || !Apply(*snapshot, *live, forward, false)) {
            return false;
        }
        ++*live->fileRevision;
        return true;
    };
    history.Record({"cb.batch.title", [undoRedo] { return undoRedo(false); }, [undoRedo] { return undoRedo(true); }});
    ++*services->fileRevision;
    return {};
}
}
