#include "InspectorPinState.h"
#include "Editor/Gui/Panels/IEditorPanel.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/AssetCatalog.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Reflection/TypeRegistry.h"

namespace NexusEngine {
InspectorPinState::InspectorPinState() : mode_(ContentInspectorMode::Metadata) {}
InspectorPinKind InspectorPinState::Kind() const noexcept {
    return kind_;
}
SelectionService& InspectorPinState::Selection() noexcept {
    return selection_;
}
std::span<const std::filesystem::path> InspectorPinState::Files() const noexcept {
    return files_;
}
ContentInspectorMode& InspectorPinState::Mode() noexcept {
    return mode_;
}
ContentMetadataRequest& InspectorPinState::Metadata() noexcept {
    return metadata_;
}
bool InspectorMatchesWorkspaceSelection(const EditorContext& context) {
    return std::ranges::equal(context.selection.All(), context.session.Selection().All());
}
bool InspectorPinState::CanCapture(const EditorContext& context, bool assetDisplayed) const {
    if (assetDisplayed) {
        return context.browser && !context.browser->Selected().empty() &&
            std::ranges::all_of(context.browser->Selected(), [&](const auto& file) {
                std::error_code error;
                return context.browser->RootFor(file).has_value() &&
                    std::filesystem::is_regular_file(file, error) && !error;
            });
    }
    auto* level = context.DetailsLevel();
    return level && !context.selection.All().empty() &&
        std::ranges::all_of(context.selection.All(), [&](auto id) {
            return level->FindEntity(id).IsAlive();
        });
}
void InspectorPinState::Clear() {
    kind_ = InspectorPinKind::None;
    selection_.Clear();
    locals_.clear();
    files_.clear();
    stamps_.clear();
    level_ = nullptr;
    runtimeScene_ = nullptr;
    runtimeProperties_ = nullptr;
    browser_ = nullptr;
    metadata_.Request({}, {});
    mode_ = ContentInspectorMode::Metadata;
}
bool InspectorPinState::Capture(const EditorContext& context, bool assetDisplayed) {
    Clear();
    if (!CanCapture(context, assetDisplayed)) {
        return false;
    }
    generation_ = context.session.Generation();
    playEpoch_ = context.session.PlayEpoch();
    typeGeneration_ = context.types.Generation();
    level_ = context.DetailsLevel();
    runtimeProperties_ = context.runtimeProperties;
    runtimeScene_ = runtimeProperties_ && level_ ? level_->GetScene() : nullptr;
    if (!assetDisplayed) {
        selection_.Replace(context.selection.All());
        for (auto id : selection_.All()) {
            locals_.push_back(level_->FindEntity(id).GetId());
        }
        kind_ = InspectorPinKind::Entities;
        return true;
    }

    auto& service = *context.browser;
    browser_ = &service;
    mode_ = service.InspectorMode();
    files_.assign(service.Selected().begin(), service.Selected().end());
    for (const auto& file : files_) {
        const auto owner = service.RootFor(file);
        if (!owner) {
            Clear();
            return false;
        }
        const auto& root = service.roots[*owner];
        // pinのために新規sidecarやasset登録を作らない。実在する安定GUIDを優先する。
        const auto relative = AssetCatalog::Utf8(file.lexically_relative(root.catalog->Root()));
        const auto canonical = ResolveFileWithinRoot(root.catalog->Root(), relative);
        std::error_code error;
        const auto write = std::filesystem::last_write_time(file, error);
        if (!canonical || error) {
            Clear();
            return false;
        }
        const auto bytes = std::filesystem::file_size(file, error);
        if (error) {
            Clear();
            return false;
        }
        stamps_.push_back({root.id, ReadAssetIdentity(root.catalog->Root(), file), root.catalog->Root(),
            *canonical, write, bytes, root.catalog->Revision()});
    }
    kind_ = InspectorPinKind::Assets;
    metadata_.Request(files_.back(), stamps_.back().root);
    return true;
}
bool InspectorPinState::Validate(const EditorContext& context) {
    // Undo/RedoやComponent transactionは同じ編集文書の論理IDを維持する。
    // 文書、型schema、Play epochの交換を跨いで古いHandleを流用しない。
    if (kind_ == InspectorPinKind::None) {
        return true;
    }
    if (generation_ != context.session.Generation() || playEpoch_ != context.session.PlayEpoch() ||
        typeGeneration_ != context.types.Generation() || level_ != context.DetailsLevel() ||
        runtimeProperties_ != context.runtimeProperties ||
        (runtimeScene_ && (!level_ || runtimeScene_ != level_->GetScene()))) {
        Clear();
        return false;
    }
    if (kind_ == InspectorPinKind::Entities) {
        if (!level_ || selection_.All().size() != locals_.size()) {
            Clear();
            return false;
        }
        auto* scene = level_->GetScene();
        if (!scene) {
            Clear();
            return false;
        }
        for (size_t index = 0; index < locals_.size(); ++index) {
            // IDと世代の照合はslotから解決して、毎frameの全Entity走査を増やさない。
            const auto entity = scene->GetEntity(locals_[index]);
            const auto* persistent = entity.GetComponent<PersistentIdComponent>();
            if (!entity.IsAlive() || !persistent || persistent->value != selection_.All()[index]) {
                // 対象集合の部分的な変更は意図しない別Entity編集につながるため全解除する。
                Clear();
                return false;
            }
        }
        return true;
    }
    if (!browser_ || browser_ != context.browser || files_.size() != stamps_.size() || files_.empty()) {
        Clear();
        return false;
    }
    browser_->Poll();
    if (generation_ != context.session.Generation() || typeGeneration_ != context.types.Generation() ||
        playEpoch_ != context.session.PlayEpoch() || level_ != context.DetailsLevel()) {
        Clear();
        return false;
    }
    bool changed = false;
    for (size_t index = 0; index < files_.size(); ++index) {
        auto& stamp = stamps_[index];
        const auto& file = files_[index];
        const auto owner = browser_->RootFor(file);
        std::error_code error;
        if (!owner || !std::filesystem::is_regular_file(file, error) || error) {
            Clear();
            return false;
        }
        const auto& root = browser_->roots[*owner];
        if (root.id != stamp.rootId || root.catalog->Root() != stamp.root) {
            Clear();
            return false;
        }
        const auto revision = root.catalog->Revision();
        const auto write = std::filesystem::last_write_time(file, error);
        if (error) {
            Clear();
            return false;
        }
        const auto bytes = std::filesystem::file_size(file, error);
        if (error) {
            Clear();
            return false;
        }
        if (revision != stamp.revision || write != stamp.modified || bytes != stamp.bytes) {
            const auto canonical = ResolveFileWithinRoot(stamp.root, AssetCatalog::Utf8(file.lexically_relative(stamp.root)));
            const auto identity = ReadAssetIdentity(stamp.root, file);
            // GUIDのない旧/readonlyファイルは実体の変更後に同一と断定せず解除。
            // GUID付きの通常Assetは編集・保存による更新を許すが移動・置換は追従しない。
            if (!canonical || *canonical != stamp.canonical || identity != stamp.identity ||
                (identity.empty() && (write != stamp.modified || bytes != stamp.bytes))) {
                Clear();
                return false;
            }
            stamp.revision = revision;
            stamp.modified = write;
            stamp.bytes = bytes;
            changed = true;
        }
    }
    if (changed) {
        metadata_.Invalidate();
    }
    metadata_.Poll();
    return true;
}
}
