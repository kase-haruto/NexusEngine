#include "ProjectDevelopmentCommands.h"
#include "Editor/Services/SourceFileActions.h"
#include "Editor/Core/EditorWorkspace.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Project/ProjectService.h"
#include "Runtime/Project/ProjectJson.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/imgui/imgui.h"
#include <future>
#include <thread>
#include <algorithm>
#include <stdexcept>
#include <iterator>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace NexusEngine {
namespace {
/*-----------------------------------------------------------------------------------------
 * ProjectDevelopmentJob
 * - 既存Process / ProjectBuildへ作業を委譲し、UIへ値結果だけを返す
 * - Module追加の短いcommitは中断せず、Build / Packageだけ所有Jobを取消可能にする
 *---------------------------------------------------------------------------------------*/
struct ProjectDevelopmentJob {
    std::future<Result<void>> future; //< Worldを参照しないworker
    std::stop_source cancel; //< 自分が開始したProcessだけを停止する
    std::shared_ptr<const ProjectContext> project; //< worker用の値snapshot。開始時に現在の定義を読み直す
    EngineInstallation engine; //< 選択済みEngine。Registryからの自動fallbackは行わない
    ProjectBuildOptions options; //< 通常・Native patchの成果物を区別する
    std::string status = "Idle"; //< UI threadが表示する結果文字列
    SourceCreationService* sourceCreation = nullptr; //< Workspace所有。結果配送はUI threadで行う
    std::filesystem::path pendingSource;
    SourceCreationTarget pendingTarget;
    std::string pendingType;
    std::filesystem::path log; //< 子processごとに新規作成するログ
    bool building = false; //< コンパイラ診断をOutput Logへ配送する実行中の操作
    ~ProjectDevelopmentJob() { cancel.request_stop(); if(future.valid()) future.wait(); }
    void ReportFailure(EditorWorkspace& workspace, const Error& error) {
        // ビルド診断は長い複数行を含むため、Content Browserに重なる前景通知へ渡さない。
        workspace.Report(std::unexpected(error), !building);
        status = building ? "Build failed. See Output Log." : error.GetMessageText();
    }
    /** \brief 完了を所有Threadで回収する。futureの例外も既存Consoleへ値として通知する */
    void Poll(EditorWorkspace& workspace) {
        if(future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto result = future.get();
                if(sourceCreation && !pendingSource.empty()) {
                    if(result) {
                        if(!pendingTarget.entities.empty() &&
                           !workspace.AttachGeneratedScript(pendingType, pendingTarget.entities, pendingTarget.generation)) {
                            workspace.Report(std::unexpected(Error(ErrorCategory::Resource, 281,
                                "Script created, but the original entities could not be updated. Attach it after building.")));
                        }
                        sourceCreation->Complete(pendingSource);
                    } else {
                        sourceCreation->Complete(std::unexpected(result.error()));
                    }
                    pendingSource.clear();
                }
                if(result) {
                    status = "Completed. Build and restart after changing Modules.";
                    if (building) {
                        // 完了と詳細ログを Output Log に残し、編集中のパネルのフォーカスを維持する。
                        NEXUS_LOG_SUCCESS("ProjectBuild", "Build succeeded. Log: " + ProjectJson::Utf8(log));
                    }
                } else {
                    ReportFailure(workspace, result.error());
                }
            } catch(const std::exception& exception) {
                ReportFailure(workspace, Error(ErrorCategory::Framework, 246, exception.what()));
            } catch(...) {
                ReportFailure(workspace, Error(ErrorCategory::Framework, 246, "Unknown project operation failure."));
            }
            // future自体の例外でもBrowserへ失敗を配送し、要求を次jobへ持ち越さない。
            if(sourceCreation && !pendingSource.empty()) {
                sourceCreation->Complete(std::unexpected(Error(ErrorCategory::Framework, 246, status)));
                pendingSource.clear();
            }
        }
    }
    /** \brief 描画上の無効化に加えて実行直前にも競合を確認する。Worldはworkerへ渡さない */
    void Start(EditorWorkspace& workspace, std::string action, std::vector<std::wstring> arguments = {}, std::vector<std::wstring> setup = {}) {
        if(future.valid() || workspace.Session().IsPlaying() || workspace.Commands().IsChecked("project.runStandalone") || workspace.IsProjectOperationActive()) return;
        building = action == "Build" || action == "Rebuild" || action == "RebuildScripts";
        try {
            auto id = CreateUuid();
            if(!id) {
                ReportFailure(workspace, id.error());
                return;
            }
            log = project->Root() / "Build/Logs/Project" / (*id + ".log"); std::filesystem::create_directories(log.parent_path());
            cancel = std::stop_source{}; status = "Working...";
            future = std::async(std::launch::async, [project = project, engine = engine, options = options, action, building = building, arguments = std::move(arguments), setup = std::move(setup), log = log, stop = cancel.get_token()]() mutable -> Result<void> {
            try {
                auto current = ProjectService::Open(project->File()); if(!current) return std::unexpected(current.error());
                project = std::make_shared<const ProjectContext>(std::move(*current));
                if(building) {
                    // Script再構築の要求を通常Buildへ潰さず、追加Managed Moduleまで伝える。
                    // Nativeは差分Buildのままにし、共通の配置・Metadata・stamp確定を通す。
                    options.rebuild = action == "Rebuild";
                    options.rebuildManaged = action == "RebuildScripts";
                    auto result = ProjectBuild::Build(*project, engine, ProjectHostKind::Editor, log, stop, options);
                    if(!result) return std::unexpected(result.error()); return {};
                }
                const auto run = [&](const std::string& script, const std::vector<std::wstring>& args) -> Result<void> {
                    wchar_t system[32768]{}; if(!GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)))) throw std::runtime_error("Cannot locate PowerShell.");
                    std::vector<std::wstring> command{L"-NoProfile", L"-ExecutionPolicy", L"Bypass", L"-File", (engine.sdk / "Tools/Project" / (script + ".ps1")).wstring(), L"-ProjectFile", project->File().wstring(), L"-EngineManifest", engine.manifest.wstring()};
                    command.insert(command.end(), args.begin(), args.end());
                    auto process = Process::Start(std::filesystem::path(system) / "WindowsPowerShell/v1.0/powershell.exe", command, project->Root(), true, log, true);
                    if(!process) return std::unexpected(process.error());
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(30);
                    for(;;) {
                        auto state = process->Poll(); if(!state) return std::unexpected(state.error());
                        if(*state) {
                            if(**state) {
                                const auto diagnostics = Process::FailureOutput(log);
                                if(script == "Add-GameSource") {
                                    constexpr std::string_view marker = "NEXUS_SOURCE_ERROR: ";
                                    const auto position = diagnostics.find(marker);
                                    if(position != std::string::npos) {
                                        const auto start = position + marker.size();
                                        const auto end = diagnostics.find_first_of("\r\n", start);
                                        return std::unexpected(Error(ErrorCategory::Resource, 281,
                                            diagnostics.substr(start, end - start)));
                                    }
                                }
                                return std::unexpected(Error(ErrorCategory::Framework, 246,
                                    "Project operation failed. Log: " + ProjectJson::Utf8(log) + diagnostics));
                            }
                            return {};
                        }
                        if(script == "Package-Game" && (stop.stop_requested() || std::chrono::steady_clock::now() > deadline)) { static_cast<void>(process->Terminate()); return std::unexpected(Error(ErrorCategory::Framework, 246, "Package cancelled; only its new staging may remain.")); }
                        std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    }
                };
                if(!setup.empty()) {
                    // モジュール生成が成功してから、同じJobでソースを生成する。
                    auto added = run("Add-GameModule", setup);
                    if(!added) {
                        return added;
                    }
                }
                return run(action, arguments);
            } catch(const std::exception& exception) { return std::unexpected(Error(ErrorCategory::Framework, 246, exception.what())); }
              catch(...) { return std::unexpected(Error(ErrorCategory::Framework, 246, "Unknown project operation failure.")); }
            });
        } catch(const std::exception& exception) {
            ReportFailure(workspace, Error(ErrorCategory::Framework, 246, exception.what()));
        } catch(...) {
            ReportFailure(workspace, Error(ErrorCategory::Framework, 246, "Cannot start project operation."));
        }
    }
};
/*-----------------------------------------------------------------------------------------
 * ProjectDevelopmentPanel
 * - 言語共通のModule一覧・作成・Build / Package入力を表示する
 * - InspectorやCLRを所有せず、Level / Assetの編集は既存サービスへ残す
 *---------------------------------------------------------------------------------------*/
class ProjectDevelopmentPanel final : public IEditorPanel {
    EditorWorkspace& workspace_; //< Panelより長寿命。開始条件の再検査だけに借用しworkerへ渡さない
    std::shared_ptr<ProjectDevelopmentJob> job_; //< 閉じたPanelでもWorkspaceが完了を回収する共有Job
    char module_[65] = "GameplayExtra", source_[65] = "Controller", dependencies_[512]{}, package_[1024]{}, dotnet_[1024]{}; //< 値入力だけを所有する
    int language_ = 0, selected_ = 0; //< 言語は新Moduleの初期実装方式でありProjectの制約ではない
    int sourceKind_ = 0; //< 通常はEntity単位のBehaviour。一括Native Systemは明示選択で残す
    char sdk_[1024]{}; //< マシン固有の明示SDK配置。Projectへ保存しない
public:
    ProjectDevelopmentPanel(EditorWorkspace& workspace, std::shared_ptr<ProjectDevelopmentJob> job) : workspace_(workspace), job_(std::move(job)) { const auto path = ProjectJson::Utf8(job_->options.livePPDirectory); if(path.size() < sizeof(sdk_)) std::copy(path.begin(), path.end(), sdk_); }
    std::string_view Id() const noexcept override { return "project.development"; }
    std::string_view TitleKey() const noexcept override { return "Project"; }
    void Draw(const EditorContext& context) override {
        auto project = ProjectService::Open(job_->project->File());
        if(project) for(const auto& item : project->Descriptor().modules) {
            ImGui::TextWrapped("%s (%s) %s", item.id.c_str(), item.language == ProjectModuleLanguage::Cpp ? "C++" : "C#", item.path.c_str());
            for(const auto& dependency : item.dependencies) ImGui::TextDisabled("  requires %s", dependency.c_str());
        }
        ImGui::Separator();
        if (!job_->building) {
            ImGui::TextWrapped("%s", job_->status.c_str());
            if (!job_->log.empty()) {
                ImGui::TextWrapped("Log: %s", ProjectJson::Utf8(job_->log).c_str());
            }
        }
        const bool disabled = context.session.IsPlaying() || context.commands.IsChecked("project.runStandalone") || workspace_.IsProjectOperationActive(); ImGui::BeginDisabled(disabled);
        int profile = job_->options.profile == ProjectBuildProfile::NativeLivePatch ? 1 : 0;
        if(ImGui::Combo("Build profile", &profile, "Standard\0Native Live++\0")) job_->options.profile = profile ? ProjectBuildProfile::NativeLivePatch : ProjectBuildProfile::Standard;
        ImGui::InputText("Live++ SDK", sdk_, sizeof(sdk_)); job_->options.livePPDirectory = profile ? ProjectJson::Path(sdk_) : std::filesystem::path{};
        if(ImGui::Button("Build")) job_->Start(workspace_, "Build"); ImGui::SameLine(); if(ImGui::Button("Rebuild")) job_->Start(workspace_, "Rebuild");
        if(project && std::ranges::any_of(project->Descriptor().modules, [](const auto& item) { return item.language == ProjectModuleLanguage::CSharp; })) {
            ImGui::SameLine(); if(ImGui::Button("Rebuild Scripts")) job_->Start(workspace_, "RebuildScripts");
        }
        ImGui::InputText("Module ID", module_, sizeof(module_)); ImGui::Combo("Initial implementation", &language_, "C++ Native\0C# Managed\0");
        ImGui::InputText("Dependencies (IDs)", dependencies_, sizeof(dependencies_));
        if(ImGui::Button("Add Module")) {
            std::vector<std::wstring> args{L"-ModuleId", ProjectJson::Path(module_).wstring(), L"-Language", language_ == 0 ? L"Cpp" : L"CSharp"};
            if(*dependencies_) { args.push_back(L"-Dependencies"); args.push_back(ProjectJson::Path(dependencies_).wstring()); }
            job_->Start(workspace_, "Add-GameModule", std::move(args));
        }
        if(project && !project->Descriptor().modules.empty()) {
            selected_ = (std::min)(selected_, static_cast<int>(project->Descriptor().modules.size()) - 1);
            const auto& selected = project->Descriptor().modules[static_cast<size_t>(selected_)];
            if(ImGui::BeginCombo("Source Module", selected.id.c_str())) { for(size_t index = 0; index < project->Descriptor().modules.size(); ++index) if(ImGui::Selectable(project->Descriptor().modules[index].id.c_str(), selected_ == static_cast<int>(index))) selected_ = static_cast<int>(index); ImGui::EndCombo(); }
            ImGui::InputText("Source name", source_, sizeof(source_));
            if(selected.language == ProjectModuleLanguage::Cpp) {
                ImGui::Combo("Source type", &sourceKind_, "Entity Behaviour\0Native System (advanced)\0");
            }
            const bool nativeSystem = selected.language == ProjectModuleLanguage::Cpp && sourceKind_ == 1;
            ImGui::TextWrapped("%s", nativeSystem ? "Creates a batch Native System." : "Creates OnCreate / OnEnable / OnUpdate / OnDisable / OnDestroy with Japanese guidance comments.");
            if(ImGui::Button(nativeSystem ? "Create Native System" : "Create Behaviour")) {
                job_->Start(workspace_, "Add-GameSource", {L"-ModuleId", ProjectJson::Path(selected.id).wstring(),
                    L"-Name", ProjectJson::Path(source_).wstring(), L"-Kind", nativeSystem ? L"System" : L"Behaviour"});
            }
        }
        ImGui::InputText("New Package directory", package_, sizeof(package_)); ImGui::InputText("Private .NET root (optional)", dotnet_, sizeof(dotnet_));
        if(ImGui::Button("Package")) { std::vector<std::wstring> args{L"-OutputDirectory", ProjectJson::Path(package_).wstring()}; if(*dotnet_) { args.push_back(L"-DotNetRoot"); args.push_back(ProjectJson::Path(dotnet_).wstring()); } job_->Start(workspace_, "Package-Game", std::move(args)); }
        ImGui::EndDisabled();
        ImGui::TextWrapped("C#: Build / Reload C#, then attach the Script Type in Details. C++ Behaviour: add it as a Component after Build / restart. Function bodies start empty; no automatic movement is added.");
    }
};
}
void RegisterProjectDevelopmentCommands(EditorWorkspace& workspace, std::shared_ptr<const ProjectContext> project, EngineInstallation engine, ProjectBuildOptions options) {
    auto job = std::make_shared<ProjectDevelopmentJob>(); job->project = std::move(project); job->engine = std::move(engine); job->options = std::move(options);
    job->sourceCreation = &workspace.SourceCreation();
    workspace.SourceCreation().Configure(
        job->project->File(),
        [&workspace, job] {
            return !job->future.valid() && !workspace.Session().IsPlaying() &&
                   !workspace.Commands().IsChecked("project.runStandalone") && !workspace.IsProjectOperationActive();
        },
        [&workspace, job](const SourceCreationRequest &request) -> Result<void> {
            std::vector<std::wstring> setup;
            if(request.createModule) {
                setup = {L"-ModuleId", ProjectJson::Path(request.module).wstring(), L"-Language",
                         request.cpp ? L"Cpp" : L"CSharp"};
            }
            job->Start(workspace, "Add-GameSource",
                       {L"-ModuleId", ProjectJson::Path(request.module).wstring(), L"-Name",
                        ProjectJson::Path(request.name).wstring(), L"-Kind",
                        ProjectJson::Path(request.options.kind).wstring(), L"-Namespace",
                        ProjectJson::Path(request.options.nameSpace).wstring(), L"-BaseClass",
                        ProjectJson::Path(request.options.baseClass).wstring(), L"-BaseHeader",
                        ProjectJson::Path(request.options.baseHeader).wstring(), L"-RelativeDirectory",
                        ProjectJson::Path(request.options.directory).wstring(), L"-CloneFrom",
                        ProjectJson::Path(request.options.cloneFrom).wstring(), L"-CloneClass",
                        ProjectJson::Path(request.options.cloneClass).wstring()}, std::move(setup));
            if (!job->future.valid()) {
                return std::unexpected(Error(ErrorCategory::Resource, 281, job->status));
            }
            job->pendingSource = request.file;
            job->pendingTarget = request.target;
            job->pendingType = request.module + ".behaviours." + request.name;
            return {};
        });
    workspace.Panels().Register(std::make_unique<ProjectDevelopmentPanel>(workspace, job), false);
    EditorCommandRegistry::Command development{[&workspace] { workspace.Panels().Open("project.development"); }};
    // Panelを開く操作は許可したまま、Job寿命だけを他の開始条件へ公開する。
    development.isChecked = [job] { return job->future.valid(); };
    workspace.Commands().Register("project.development", std::move(development));
    workspace.Commands().Register("project.buildGeneratedScript", {
        [job, &workspace] { job->Start(workspace, "Build"); },
        [&workspace] { return workspace.SourceCreation().CanCreate(); }
    });
    EditorCommandRegistry::Command build{
        [&workspace] { workspace.Commands().Execute("project.buildGeneratedScript"); },
        [&workspace] { return workspace.Commands().CanExecute("project.buildGeneratedScript"); }
    };
    build.isChecked = [job] { return job->building && job->future.valid(); };
    workspace.Commands().Register("project.build", std::move(build));
    workspace.Menu().RegisterTool({"Project Modules / Build / Package", "project.development"});
    workspace.AddFramePoller([job, &workspace] { job->Poll(workspace); });
    workspace.Toolbar().RegisterSection({"project.operations", 215, 7, [job](const auto&, const auto&) { if(job->future.valid()) ImGui::TextUnformatted("Project operation..."); }});
}
}
