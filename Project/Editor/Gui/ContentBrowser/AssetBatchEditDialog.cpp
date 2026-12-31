#include "AssetBatchEditDialog.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Panels/IEditorPanel.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Core/EditorSession.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>

namespace NexusEngine {
void AssetBatchEditDialog::Open(std::span<const std::filesystem::path> selection, size_t generation) {
    selection_.assign(selection.begin(), selection.end());
    generation_ = generation;
    plan_.reset();
    error_.clear();
    mode_ = 0;
    prefix_.fill(0);
    suffix_.fill(0);
    find_.fill(0);
    replace_.fill(0);
    tag_.fill(0);
    number_ = false;
    dependencies_ = true;
    newPopup_ = true;
}
void AssetBatchEditDialog::Draw(const EditorContext& context, std::shared_ptr<ContentBrowserServices> services,
    std::span<const std::filesystem::path> currentSelection, const RenameRequest& rename) {
    if (newPopup_) {
        ImGui::OpenPopup("###AssetBatchEdit");
        newPopup_ = false;
    }
    const auto title = context.text.Label("cb.batch.title", "AssetBatchEdit");
    ImGui::SetNextWindowSize({std::min(ImGui::GetIO().DisplaySize.x * .9f, ImGui::GetFontSize() * 43.f),
        std::min(ImGui::GetIO().DisplaySize.y * .9f, ImGui::GetFontSize() * 38.f)}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str())) {
        return;
    }
    // 一覧を開いた後に別選択やSceneへすり替わった操作は実行しない。
    const bool stale = !services || generation_ != context.session.Generation() || context.session.IsPlaying() ||
        !std::ranges::equal(selection_, currentSelection);
    ImGui::Text(context.text.Text("cb.batch.selectionCount").c_str(), selection_.size());
    if (stale) {
        ImGui::TextWrapped("%s", context.text.Text("cb.batch.stale").c_str());
    }
    ImGui::BeginDisabled(stale);
    const std::array modes{context.text.Text("cb.batch.rename"), context.text.Text("cb.batch.addTag"),
        context.text.Text("cb.batch.removeTag"), context.text.Text("cb.batch.import")};
    const char* names[] = {modes[0].c_str(), modes[1].c_str(), modes[2].c_str(), modes[3].c_str()};
    bool changed = ImGui::Combo(context.text.Label("cb.batch.operation", "BatchOperation").c_str(), &mode_, names, 4);
    const auto input = [&](const char* key, const char* id, auto& buffer) {
        return ImGui::InputText(context.text.Label(key, id).c_str(), buffer.data(), buffer.size());
    };
    if (mode_ == static_cast<int>(AssetBatchMode::Rename)) {
        changed |= input("cb.batch.prefix", "BatchPrefix", prefix_);
        changed |= input("cb.batch.suffix", "BatchSuffix", suffix_);
        changed |= input("cb.batch.find", "BatchFind", find_);
        changed |= input("cb.batch.replace", "BatchReplace", replace_);
        changed |= ImGui::Checkbox(context.text.Label("cb.batch.number", "BatchNumber").c_str(), &number_);
        ImGui::TextWrapped("%s", context.text.Text("cb.batch.renameHelp").c_str());
    } else if (mode_ == static_cast<int>(AssetBatchMode::ReimportDependencies)) {
        changed |= ImGui::Checkbox(context.text.Label("cb.importDependencies", "BatchDependencies").c_str(), &dependencies_);
        ImGui::TextWrapped("%s", context.text.Text("cb.batch.importHelp").c_str());
    } else {
        changed |= input("cb.batch.tag", "BatchTag", tag_);
        ImGui::TextWrapped("%s", context.text.Text("cb.batch.tagHelp").c_str());
    }
    if (changed) {
        plan_.reset();
        error_.clear();
    }
    if (ImGui::Button(context.text.Label("cb.batch.preview", "BatchPreview").c_str())) {
        AssetBatchOptions options;
        options.mode = static_cast<AssetBatchMode>(mode_);
        options.prefix = prefix_.data();
        options.suffix = suffix_.data();
        options.find = find_.data();
        options.replace = replace_.data();
        options.tag = tag_.data();
        options.number = number_;
        options.dependencies = dependencies_;
        const auto result = AssetBatchEditService::Prepare(*services, selection_, options);
        plan_.reset();
        error_.clear();
        if (result) {
            plan_ = *result;
        } else {
            error_ = result.error().GetMessageText();
        }
    }
    if (plan_) {
        const size_t count = plan_->ChangedCount();
        ImGui::Text(context.text.Text("cb.batch.count").c_str(), count, plan_->rows.size() - count);
        if (plan_->HasConflicts()) {
            ImGui::TextWrapped("%s", context.text.Text("cb.batch.blocked").c_str());
        }
        // 適用前後と非対象理由を実値で並べる。行数が多い場合は子Windowでスクロール。
        const float height = std::max(ImGui::GetTextLineHeightWithSpacing() * 3.f,
            ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 3.f);
        ImGui::BeginChild("##BatchPreviewRows", {0, height}, ImGuiChildFlags_Borders);
        if (ImGui::BeginTable("BatchPlan", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) {
            for (const auto* key : {"cb.name", "cb.batch.before", "cb.batch.after", "cb.batch.status"}) {
                ImGui::TableSetupColumn(context.text.Text(key).c_str());
            }
            ImGui::TableHeadersRow();
            for (const auto& row : plan_->rows) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", AssetCatalog::Utf8(row.file.filename()).c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", AssetCatalog::Utf8(row.file).c_str());
                }
                ImGui::TableNextColumn();
                const auto before = plan_->mode == AssetBatchMode::ReimportDependencies && !row.beforeLabel.empty()
                    ? context.text.Text(row.beforeLabel) : row.beforeLabel;
                ImGui::TextWrapped("%s", before.c_str());
                ImGui::TableNextColumn();
                const auto after = plan_->mode == AssetBatchMode::ReimportDependencies && !row.afterLabel.empty()
                    ? context.text.Text(row.afterLabel) : row.afterLabel;
                ImGui::TextWrapped("%s", after.c_str());
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", context.text.Text(row.changed ? "cb.batch.ready" : row.statusKey).c_str());
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::BeginDisabled(count == 0 || plan_->HasConflicts());
        const bool renaming = plan_->mode == AssetBatchMode::Rename;
        if (ImGui::Button(context.text.Label(renaming ? "cb.batch.reviewReferences" : "cb.apply", "BatchApply").c_str())) {
            // 先行する値編集とfile metadataのtransactionを同じUndoへ混ぜない。
            context.properties.Commit();
            if (renaming) {
                auto moves = AssetBatchEditService::RenameMoves(*services, *plan_);
                if (moves) {
                    // 実Renameは既存の非同期参照更新と最終Reviewへ渡す。
                    rename(std::move(*moves));
                    ImGui::CloseCurrentPopup();
                    plan_.reset();
                } else {
                    error_ = moves.error().GetMessageText();
                }
            } else {
                const auto result = AssetBatchEditService::Publish(services, *plan_, context.properties.History());
                if (result) {
                    ImGui::CloseCurrentPopup();
                    plan_.reset();
                } else {
                    error_ = result.error().GetMessageText();
                }
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    } else {
        ImGui::SameLine();
    }
    ImGui::EndDisabled();
    if (ImGui::Button(context.text.Label("cancel", "BatchCancel").c_str())) {
        plan_.reset();
        ImGui::CloseCurrentPopup();
    }
    if (!error_.empty()) {
        ImGui::TextWrapped("%s", error_.c_str());
    }
    ImGui::EndPopup();
}
}
