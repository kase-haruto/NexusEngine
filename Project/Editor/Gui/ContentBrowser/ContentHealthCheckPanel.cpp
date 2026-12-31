#include "ContentHealthCheckPanel.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <array>

namespace NexusEngine {
namespace {
constexpr std::array<const char*, 5> KindKeys{
    "cb.health.missing", "cb.health.validation", "cb.health.importMessage", "cb.health.coverage", "cb.health.unused"
};
}

void ContentHealthCheckPanel::UpdateRows(const ContentHealthReport& report) {
    if (displayedReport_ == &report && displayedSize_ == report.issues.size() && displayedFilter_ == filter_) {
        return;
    }
    // 絞り込み結果も変更時だけ計算し、行はClipperで描画する。
    displayedReport_ = &report;
    displayedSize_ = report.issues.size();
    displayedFilter_ = filter_;
    rows_.clear();
    for (size_t index = 0; index < report.issues.size(); ++index) {
        if (filter_ == 0 || static_cast<int>(report.issues[index].kind) == filter_ - 1) {
            rows_.push_back(index);
        }
    }
    selected_.reset();
    revealRejected_ = false;
}

void ContentHealthCheckPanel::Draw(bool openRequested, ContentBrowserServices& services,
    const LocalizationService& text, const std::string& recentImportError) {
    check_.Poll(services);
    const auto title = text.Label("cb.health.title", "ContentHealthCheck");
    if (openRequested) {
        ImGui::OpenPopup(title.c_str());
    }
    if (!ImGui::IsPopupOpen(title.c_str())) {
        return;
    }
    const auto display = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(900.f, display.x * .92f), std::min(740.f, display.y * .9f)}, ImGuiCond_FirstUseEver);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_None)) {
        return;
    }
    ImGui::TextWrapped("%s", text.Text("cb.health.limits").c_str());
    if (check_.Busy()) {
        if (ImGui::Button(text.Label("cb.health.cancel", "CancelHealth").c_str())) {
            check_.Cancel();
        }
    } else {
        if (UI::IconTextButton("refresh", text.Label("cb.health.run", "RunHealth").c_str())) {
            if (check_.Start(services, recentImportError)) {
                selected_.reset();
                filter_ = 0;
                displayedReport_ = nullptr;
                revealRejected_ = false;
            }
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(text.Label("cb.health.close", "CloseHealth").c_str())) {
        ImGui::CloseCurrentPopup();
    }
    using State = ContentHealthCheck::State;
    const auto state = check_.Status();
    if (state == State::Indexing || state == State::Checking) {
        UI::EditorIcon("loading");
        ImGui::SameLine();
        ImGui::TextWrapped("%s", text.Text(state == State::Indexing ? "cb.health.indexing" : "cb.health.checking").c_str());
    } else if (state == State::Cancelled) {
        ImGui::TextDisabled("%s", text.Text("cb.health.cancelled").c_str());
    } else if (state == State::Failed) {
        ImGui::TextWrapped("%s", check_.ErrorText().c_str());
    } else if (state == State::Ready) {
        const bool stale = check_.Stale(services);
        if (stale) {
            UI::EditorIcon("warning");
            ImGui::SameLine();
            ImGui::TextWrapped("%s", text.Text("cb.health.stale").c_str());
        }
        const auto& report = check_.Report();
        ImGui::Separator();
        ImGui::TextWrapped(text.Text("cb.health.summary").c_str(), report.indexedFiles,
            report.unparsedFiles, report.unsupportedValidation, report.readOnlyRoots);
        ImGui::TextWrapped(text.Text("cb.health.counts").c_str(),
            report.counts[0], report.counts[1], report.counts[2], report.counts[3], report.counts[4]);
        if (report.omittedRows != 0) {
            ImGui::TextWrapped(text.Text("cb.health.omitted").c_str(), report.omittedRows);
        }
        ImGui::SetNextItemWidth(-1.f);
        std::array<std::string, KindKeys.size() + 1> labels;
        labels[0] = text.Text("cb.health.all");
        for (size_t index = 0; index < KindKeys.size(); ++index) {
            labels[index + 1] = text.Text(KindKeys[index]) + " (" + std::to_string(report.counts[index]) + ")";
        }
        if (ImGui::BeginCombo("###HealthFilter", labels[filter_].c_str())) {
            for (size_t index = 0; index < labels.size(); ++index) {
                ImGui::PushID(static_cast<int>(index));
                if (ImGui::Selectable(labels[index].c_str(), filter_ == static_cast<int>(index))) {
                    filter_ = static_cast<int>(index);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        UpdateRows(report);
        const float detailsHeight = ImGui::GetFrameHeightWithSpacing() * 7.f;
        ImGui::BeginChild("HealthRows", {0, -detailsHeight}, ImGuiChildFlags_Borders);
        if (rows_.empty()) {
            ImGui::TextDisabled("%s", text.Text("cb.health.noRows").c_str());
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows_.size()), ImGui::GetFrameHeightWithSpacing());
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto issueIndex = rows_[static_cast<size_t>(index)];
                const auto& issue = report.issues[issueIndex];
                const auto kind = static_cast<size_t>(issue.kind);
                ImGui::PushID(static_cast<int>(issueIndex));
                const auto label = text.Text(KindKeys[kind]) + "    " +
                    (issue.file.empty() ? issue.detail : AssetCatalog::Utf8(issue.file.filename()));
                {
                    const UI::SelectedItemStyleScope selection(selected_ == issueIndex);
                    if (ImGui::Selectable((label + "###HealthRow").c_str(), selected_ == issueIndex, 0,
                        {std::max(1.f, ImGui::GetContentRegionAvail().x), ImGui::GetFrameHeight()})) {
                        selected_ = issueIndex;
                        revealRejected_ = false;
                    }
                }
                if (selected_ == issueIndex) {
                    UI::DrawSelectionIndicator();
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.f);
                    if (!issue.file.empty()) {
                        ImGui::TextWrapped("%s", AssetCatalog::Utf8(issue.file).c_str());
                    }
                    ImGui::TextWrapped("%s", issue.detail.empty() ? text.Text("cb.health.candidate").c_str() : issue.detail.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::BeginChild("HealthDetails", {0, -ImGui::GetFrameHeightWithSpacing()}, ImGuiChildFlags_Borders);
        if (selected_ && *selected_ < report.issues.size()) {
            const auto& issue = report.issues[*selected_];
            if (!issue.file.empty()) {
                ImGui::TextWrapped("%s", AssetCatalog::Utf8(issue.file).c_str());
            }
            ImGui::TextWrapped("%s", issue.detail.empty() ? text.Text("cb.health.candidate").c_str() : issue.detail.c_str());
        } else {
            ImGui::TextDisabled("%s", text.Text("cb.health.choose").c_str());
        }
        ImGui::EndChild();
        const bool canReveal = !stale && selected_ && *selected_ < report.issues.size() &&
            report.issues[*selected_].revealable && !revealRejected_;
        ImGui::BeginDisabled(!canReveal);
        if (UI::IconTextButton("folder_open", text.Label("cb.health.reveal", "HealthReveal").c_str())) {
            if (check_.Reveal(services, *selected_)) {
                // 二つ目のContent Browserから実行した場合も主Browserを開く。
                if (services.showBrowser) {
                    services.showBrowser();
                }
                ImGui::CloseCurrentPopup();
            } else {
                revealRejected_ = true;
            }
        }
        ImGui::EndDisabled();
        if (revealRejected_) {
            ImGui::SameLine();
            ImGui::TextWrapped("%s", text.Text("cb.health.stale").c_str());
        }
    }
    ImGui::EndPopup();
}
}
