#include "InputConfigurationPanel.h"
#include "InputWorkspaceWidgets.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Application/ApplicationPaths.h"
#include "ThirdParty/imgui/imgui.h"
#include <cstring>
#include <fstream>
#include <algorithm>
#include <utility>

namespace NexusEngine {
using namespace InputWorkspace;
namespace {
std::string Bytes(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
}
InputConfigurationPanel::InputConfigurationPanel(std::filesystem::path file, std::filesystem::path assets) :
    file_(std::move(file)), assets_(assets.empty() ? file_.parent_path().parent_path() / "Assets" : std::move(assets)) {
    Reload();
    RefreshAssets();
}
std::string_view InputConfigurationPanel::Id() const noexcept {
    return "InputConfiguration";
}
std::string_view InputConfigurationPanel::TitleKey() const noexcept {
    return "input.title";
}
std::array<float, 2> InputConfigurationPanel::InitialSize() const noexcept {
    return {1280, 760};
}
bool InputConfigurationPanel::IsScrollable() const noexcept {
    return false;
}
const std::filesystem::path& InputConfigurationPanel::EditedPath() const noexcept {
    return edited_;
}
void InputConfigurationPanel::Reload() {
    std::error_code status;
    const bool exists = std::filesystem::exists(file_, status);
    if(status) {
        error_ = "Cannot inspect Input configuration.";
        return;
    }
    references_.clear();
    if(exists) {
        const auto references = InputAssets::LoadProjectReferences(file_);
        if(!references) {
            error_ = references.error().GetMessageText();
            return;
        }
        references_ = *references;
    }
    savedReferences_ = references_;
    savedProject_ = Bytes(file_);

    // 参照切れでも一覧を開けるよう、設定の読込と参照先の検証を分ける。
    const auto config = InputConfiguration::Load(file_, assets_);
    error_ = config ? "" : config.error().GetMessageText();
}
void InputConfigurationPanel::RefreshAssets() {
    actions_.clear();
    contexts_.clear();
    actionCatalog_.clear();
    contextCatalog_.clear();
    pathsByReference_.clear();
    std::error_code error;
    std::filesystem::recursive_directory_iterator files(assets_, std::filesystem::directory_options::skip_permission_denied, error), end;
    for(; !error && files != end; files.increment(error)) {
        // 外部directoryを列挙せず、ProjectのAssetsだけを候補にする。
        if(files->is_symlink(error)) {
            files.disable_recursion_pending();
            continue;
        }
        const auto path = files->path();
        if(path.extension() == ".inputaction") {
            actions_.push_back(path);
            if (auto loaded = InputAssets::LoadAction(path)) {
                actionCatalog_.emplace(path, std::move(*loaded));
            }
        } else if(path.extension() == ".inputcontext") {
            contexts_.push_back(path);
            if (auto loaded = InputAssets::LoadContext(path)) {
                contextCatalog_.emplace(path, std::move(*loaded));
            }
        }
    }
    std::sort(actions_.begin(), actions_.end());
    std::sort(contexts_.begin(), contexts_.end());
}
Result<void> InputConfigurationPanel::RequestOpen(const std::filesystem::path& file) {
    if(HasUnsavedChanges()) {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Save or discard Input edits before opening another Asset."));
    }
    const auto resolved = ResolveProjectPath(assets_, file);
    if(!resolved) {
        return std::unexpected(resolved.error());
    }
    if(file.extension() == ".inputaction") {
        const auto loaded = InputAssets::LoadAction(*resolved);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        action_ = savedAction_ = *loaded;
        actionMode_ = true;
    } else if(file.extension() == ".inputcontext") {
        const auto loaded = InputAssets::LoadContext(*resolved);
        if(!loaded) {
            return std::unexpected(loaded.error());
        }
        context_ = savedContext_ = *loaded;
        actionMode_ = false;
    } else {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Select an Input Action or Mapping Context Asset."));
    }
    edited_ = *resolved;
    expandedBinding_.reset();
    previewAction_.clear();
    undo_.clear();
    redo_.clear();
    editStart_.reset();
    savedAsset_ = Bytes(edited_);
    RefreshAssets();
    return {};
}
bool InputConfigurationPanel::HasUnsavedChanges() const {
    return references_ != savedReferences_ || (!edited_.empty() && (actionMode_ ? action_ != savedAction_ : context_ != savedContext_));
}
Result<void> InputConfigurationPanel::SaveDraft() {
    // 保存元bytesとの比較で外部編集を保護する。失敗したdraftは画面に保持する。
    if(!edited_.empty() && (actionMode_ ? action_ != savedAction_ : context_ != savedContext_)) {
        if(Bytes(edited_) != savedAsset_) {
            return std::unexpected(Error(ErrorCategory::Resource, 280, "Input Asset changed externally. Discard and reload before saving."));
        }
        const auto result = actionMode_ ? InputAssets::Save(edited_, action_) : InputAssets::Save(edited_, context_);
        if(!result) {
            return result;
        }
        savedAsset_ = Bytes(edited_);
        savedAction_ = action_;
        savedContext_ = context_;
        if (actionMode_) {
            actionCatalog_.insert_or_assign(edited_, action_);
        } else {
            contextCatalog_.insert_or_assign(edited_, context_);
        }
    }
    if(references_ != savedReferences_) {
        if(Bytes(file_) != savedProject_) {
            return std::unexpected(Error(ErrorCategory::Resource, 280, "Input configuration changed externally. Reload before saving."));
        }
        const auto id = CreateUuid();
        if(!id) {
            return std::unexpected(id.error());
        }
        const auto candidate = file_.parent_path() / (*id + ".inputcandidate");
        std::error_code error;
        std::filesystem::create_directories(file_.parent_path(), error);
        auto saved = InputAssets::SaveProject(candidate, references_);
        if(!saved) {
            return saved;
        }
        const auto validated = InputAssets::LoadProject(candidate, assets_);
        std::filesystem::remove(candidate, error);
        if(!validated) {
            return std::unexpected(validated.error());
        }
        saved = InputAssets::SaveProject(file_, references_);
        if(!saved) {
            return saved;
        }
        savedProject_ = Bytes(file_);
        savedReferences_ = references_;
    }
    return {};
}
InputConfigurationPanel::Draft InputConfigurationPanel::SnapshotDraft() const {
    return {action_, context_, references_};
}

////////////////////////////
// 履歴移動ではディスクを更新せず、通常の保存判定を通す
////////////////////////////
void InputConfigurationPanel::RestoreDraft(Draft draft) {
    action_ = std::move(draft.action);
    context_ = std::move(draft.context);
    references_ = std::move(draft.references);
    expandedBinding_.reset();
}

////////////////////////////
// スライダーやテキスト入力の連続変更を操作単位で確定する
////////////////////////////
void InputConfigurationPanel::FinishDraftEdit() {
    if(!editStart_) {
        return;
    }
    if(*editStart_ != SnapshotDraft()) {
        constexpr size_t historyLimit = 64;
        if(undo_.size() == historyLimit) {
            undo_.erase(undo_.begin());
        }
        undo_.push_back(std::move(*editStart_));
        redo_.clear();
    }
    editStart_.reset();
}

void InputConfigurationPanel::DiscardAndReload() {
    undo_.clear();
    redo_.clear();
    editStart_.reset();
    expandedBinding_.reset();
    action_ = savedAction_;
    context_ = savedContext_;
    references_ = savedReferences_;
    const auto path = std::exchange(edited_, {});
    Reload();
    RefreshAssets();
    if (!path.empty()) {
        if (const auto result = RequestOpen(path); !result) {
            error_ = result.error().GetMessageText();
        }
    }
}

void InputConfigurationPanel::DrawToolbar(const EditorContext& context) {
    const auto& text = context.text;
    const bool dirty = HasUnsavedChanges();
    ImGui::BeginDisabled(context.session.IsPlaying());
    ImGui::BeginDisabled(!dirty);
    if (ImGui::Button(text.Label("input.workspace.save", "Save Input Changes").c_str())) {
        const auto result = SaveDraft();
        error_ = result ? "" : result.error().GetMessageText();
    }
    ImGui::SameLine();
    if (ImGui::Button(text.Label("input.workspace.discard", "Discard and Reload").c_str())) {
        DiscardAndReload();
    }
    ImGui::EndDisabled();
    const auto historyButton = [&](const char* key, const char* id, std::vector<Draft>& from, std::vector<Draft>& to) {
        ImGui::SameLine();
        ImGui::BeginDisabled(from.empty());
        if (ImGui::Button(text.Label(key, id).c_str())) {
            to.push_back(SnapshotDraft());
            RestoreDraft(std::move(from.back()));
            from.pop_back();
        }
        ImGui::EndDisabled();
    };
    historyButton("input.workspace.undo", "Undo Input Edit", undo_, redo_);
    historyButton("input.workspace.redo", "Redo Input Edit", redo_, undo_);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button(text.Label("input.workspace.reload", "Reload").c_str())) {
        if (HasUnsavedChanges()) {
            RefreshAssets();
        } else {
            DiscardAndReload();
        }
    }
    ImGui::SetItemTooltip("%s", text.Text("input.workspace.reloadHelp").c_str());

    // 狭いウィンドウでは検索欄を次の行へ送り、各ボタンの幅を維持する。
    const float searchWidth = ImGui::GetFontSize() * 17.f;
    const float searchX = ImGui::GetWindowContentRegionMax().x - searchWidth;
    if (searchX > ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x + ImGui::GetStyle().ItemSpacing.x) {
        ImGui::SameLine(searchX);
    }
    ImGui::SetNextItemWidth(std::min(searchWidth, ImGui::GetContentRegionAvail().x));
    EditText("##InputSearch", search_, 256, text.Text("input.workspace.search").c_str());
    if (HasUnsavedChanges()) {
        ImGui::TextColored({1.f, .7f, .28f, 1.f}, "%s", text.Text("input.workspace.unsaved").c_str());
    }
    if (!error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.f, .65f, .4f, 1.f));
        ImGui::TextWrapped("%s", error_.c_str());
        ImGui::PopStyleColor();
    }
}

void InputConfigurationPanel::Draw(const EditorContext& context) {
    if (!ImGui::IsAnyItemActive()) {
        FinishDraftEdit();
    }
    DrawToolbar(context);
    const auto& text = context.text;
    const auto breadcrumb = text.Text("input.workspace.project") + (edited_.empty() ? "  /  Input.settings" :
        std::string("  /  ") + text.Text(actionMode_ ? "input.workspace.action" : "input.workspace.context") +
        "  /  " + ProjectJson::Utf8(edited_.stem()));
    ImGui::TextDisabled("%s", breadcrumb.c_str());

    // 各列を独立してスクロールする。Tableの列幅と配置は他のワークスペース同様にiniで復元する。
    const float footer = ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.f;
    const float height = std::max(ImGui::GetFrameHeight(), ImGui::GetContentRegionAvail().y - footer);
    if (ImGui::BeginTable("EnhancedInputColumns", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_SizingStretchProp, {0, height})) {
        ImGui::TableSetupColumn("Assets", ImGuiTableColumnFlags_WidthStretch, 19.f);
        ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 62.f);
        ImGui::TableSetupColumn("Diagnostics", ImGuiTableColumnFlags_WidthStretch, 19.f);
        auto before = SnapshotDraft();
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("InputAssets", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding)) {
            DrawNavigation(context);
        }
        ImGui::EndChild();
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("InputDetails", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding)) {
            ImGui::BeginDisabled(context.session.IsPlaying());
            if (edited_.empty()) {
                DrawProject(context);
            } else {
                const auto name = ProjectJson::Utf8(edited_.stem());
                ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.3f);
                ImGui::TextUnformatted(name.c_str());
                ImGui::PopFont();
                CopyDetails(text, ProjectJson::Utf8(edited_.lexically_relative(assets_)), ReadAssetIdentity(assets_, edited_));
                if (actionMode_) {
                    DrawAction(context);
                } else {
                    DrawContext(context);
                }
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
        if (!editStart_ && before != SnapshotDraft()) {
            editStart_ = std::move(before);
        }
        if (!ImGui::IsAnyItemActive()) {
            FinishDraftEdit();
        }
        if (detailOpen_) {
            const auto path = *std::exchange(detailOpen_, std::nullopt);
            OpenFromUi(path);
        }

        ImGui::TableNextColumn();
        if (ImGui::BeginChild("InputPreview", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding)) {
            DrawPreview(context);
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
    ImGui::Separator();
    if (!edited_.empty() && !actionMode_) {
        ImGui::TextDisabled("Context %zu/32   Action %zu/32   Binding %zu/256",
            references_.size(), actions_.size(), context_.mappings.size());
    } else {
        ImGui::TextDisabled("Context %zu/32   Action %zu/32", references_.size(), actions_.size());
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", text.Text("input.workspace.nextPlay").c_str());
}
}
