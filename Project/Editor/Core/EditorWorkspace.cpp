#include "Editor/Gui/Panels/InputConfigurationPanel.h"
#include "EditorWorkspace.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Gui/ContentBrowser/ContentAssetInspector.h"
#include "Editor/Services/Terminal/GitService.h"
#include "Editor/ImGui/ImGuiStyle.h"
#include "Editor/Gui/EditorChrome.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Panels/OutlinerPanel.h"
#include "Editor/Gui/Panels/DetailsPanel.h"
#include "Editor/Gui/Panels/UtilityPanels.h"
#include "Editor/Gui/Panels/PostProcessGraphPanel.h"
#include "Editor/Gui/Panels/AnimationStudioPanel.h"
#include "Editor/Services/EntityConsoleCommands.h"
#include "Foundation/Logging/Logger.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include "Editor/Gui/Panels/CurveEditorPanel.h"
#include "Editor/Gui/Panels/AnimationRigPanel.h"
#include "Editor/Services/AnimationCurvePreview.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "Runtime/Reflection/ReflectedInspector.h"
#include "Platform/Development/LiveCodingAgent.h"
#include "Tools/Project/SourceCodeEditor.h"
#include "Editor/Services/SourceFileActions.h"
#include <stdexcept>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace NexusEngine {
bool EditorWorkspace::AttachGeneratedScript(std::string_view type, std::span<const PersistentId> targets,
                                             size_t generation) {
    // 別Level、Play中、または削除済みEntityには非同期完了を適用しない。
    if(session_.Generation() != generation || session_.IsPlaying()) {
        return false;
    }
    return sceneEdits_.AttachGeneratedScript(type, targets);
}

SourceCreationService& EditorWorkspace::SourceCreation() {
    if(!sourceCreation_) {
        sourceCreation_ = std::make_shared<SourceCreationService>();
    }
    return *sourceCreation_;
}
CurveEditDocument& EditorWorkspace::CurveDocument() noexcept {
    return curveDocument_;
}
AnimationRigDocument& EditorWorkspace::AnimationRig() noexcept {
    return rigDocument_;
}
EditorWorkspace::EditorWorkspace(EditorSession& session)
    : session_(session), runtimeProperties_(types_), properties_(types_), sceneEdits_(session, properties_), documents_(session, properties_), viewportTools_(session, properties_) {
    runtimeProperties_.SetRuntimeRefresh([this] { return session_.RefreshScriptProperties(); });
}
AnimationStudioDocument& EditorWorkspace::AnimationStudio() noexcept {
    return animationStudio_;
}
EditorWorkspace::~EditorWorkspace() noexcept {
    animationStudio_.StopPreview(session_);
    // 部分初期化時も、Panel/Factoryが借用するAsset・Viewport・編集サービスより先に破棄する。
    reloadPoller_ = {}; framePollers_.clear(); toolbar_.Clear(); commands_.Clear(); panels_.Clear(); properties_.Reset(nullptr);
    sourceCreation_.reset();
    contentBrowser_.reset();
    if(logSink_) Logger::Get().RemoveSink(logSink_);
}
Result<void> EditorWorkspace::StartPreparedCSharp(CSharpRuntimeSettings settings) {
    // ビルド候補が既存の登録型と競合しないことを、現在の登録を変える前に確認する。
    auto file = settings.gameAssembly;
    file.replace_extension(".metadata.json");
    auto metadata = ManagedScriptMetadata::Load(file);
    if(!metadata) {
        return std::unexpected(metadata.error());
    }
    auto candidate = types_;
    if(const auto& old = session_.GetManagedScriptMetadata()) {
        old->Unregister(candidate);
    }
    if(!(*metadata)->Register(candidate) || !session_.SetCSharpRuntime(std::move(settings))) {
        return std::unexpected(Error(ErrorCategory::Framework, 235, "Could not apply the compiled C# scripts."));
    }
    properties_.Commit();
    if(properties_.IsDirty()) {
        session_.MarkDirty();
    }
    properties_.Reset(session_.GetLevel());
    types_ = std::move(candidate);
    if(!session_.StartPlay()) {
        if(session_.GetPlayError()) {
            return std::unexpected(*session_.GetPlayError());
        }
        return std::unexpected(Error(ErrorCategory::Framework, 235, "Could not start Play."));
    }
    return {};
}

Result<void> EditorWorkspace::ReloadCSharp(const std::filesystem::path& assembly, ManagedReloadState* outcome) {
    // Metadata検証でRuntimeへ到達しない失敗も、前回の結果と取り違えない。
    if(outcome) *outcome = ManagedReloadState::CompatibilityError;
    auto file = assembly; file.replace_extension(".metadata.json");
    auto metadata = ManagedScriptMetadata::Load(file); if(!metadata) return std::unexpected(metadata.error());
    auto candidate = types_;
    if(const auto& old = session_.GetManagedScriptMetadata()) old->Unregister(candidate);
    if(!(*metadata)->Register(candidate)) return std::unexpected(Error(ErrorCategory::Framework, 235, "Reload Metadata conflicts with an existing type."));
    auto result = session_.ReloadCSharp(assembly);
    if(outcome) *outcome = session_.CSharpReloadState();
    if(!result) return result;
    // 旧schemaのPropertyHandle履歴を新型へ適用させない。編集Documentの未保存状態は維持する。
    if(properties_.IsDirty()) session_.MarkDirty();
    properties_.Reset(session_.GetLevel()); types_ = std::move(candidate);
    return {};
}
void EditorWorkspace::SetRenderingSettingsDrawer(std::function<void(const LocalizationService&)> drawer) {
    renderingSettingsDrawer_ = std::move(drawer);
}

void EditorWorkspace::Initialize(const std::filesystem::path& root, const std::vector<std::function<void(EditorWorkspace&)>>& extensions,
                                 const std::filesystem::path& engineRoot, const ProjectContext* project) {
    settings_.Load(root, project); recent_ = settings_.user.recentLevels;
    const auto collisionFile = (project ? project->Config() : std::filesystem::absolute(root) / "Config") / "PhysicsLayers.settings";
    Report(collisionLayers_.Initialize(session_, collisionFile));
    renderGraph_.Initialize(root,project ? project->Config() : root/"Config");
    documents_.SetProjectRoot(std::filesystem::absolute(root));
    // 旧Propertiesだけを開いていた利用者も、統合先のDetailsへ移行する。
    if(auto legacy = settings_.user.panels.find("Properties"); legacy != settings_.user.panels.end()) {
        const auto details = settings_.user.panels.find("Details");
        const bool detailsWasOpen = details == settings_.user.panels.end() || details->second;
        settings_.user.panels["Details"] = detailsWasOpen || legacy->second;
        settings_.user.panels.erase(legacy);
    }
    if(!text_.Load((engineRoot.empty() ? root : engineRoot) / "Resources/Editor/Localization")) NEXUS_LOG_WARNING("Editor", "Localization dictionary unavailable.");
    text_.SetLanguage(settings_.user.language);
    RegisterSceneTypes(types_);
    session_.GetReflectionRegistration().RegisterInspector(types_);
    if(const auto& metadata = session_.GetManagedScriptMetadata(); metadata && !metadata->Register(types_))
        throw std::runtime_error("Managed Script metadata collides with a registered Reflection type.");
    drawers_.RegisterDefaults();
    RegisterPropertyPages(categories_);
    properties_.Reset(session_.GetLevel()); generation_ = session_.Generation();
    assets_ = std::make_unique<AssetCatalog>(root / std::filesystem::path{ConvertString(settings_.project.assetPath)});
    animationStudio_.Initialize(assets_->Root());
    curveDocument_.Initialize(assets_->Root());
    ConnectAnimationCurvePreview(curveDocument_, animationStudio_, session_);
    curveDocument_.changed = [this](const std::string& reference, std::shared_ptr<const FloatCurve> curve) {
        if(!curve && session_.GetLevel()) {
            // mini previewの保存済みcacheも保存/再読込で失効させる。draftは編集Worldへ適用しない。
            session_.GetLevel()->Animations().Curves().RemoveOverride(reference, true);
        }
        // 編集Worldにはoverrideを入れない。previewの寿命はsessionが所有する。
        if(session_.HasAnimationPreview() || session_.IsPlaying()) {
            if(auto* level = session_.GetPreviewLevel()) {
                if(curve) {
                    Report(level->Animations().Curves().Override(reference, *curve));
                } else {
                    level->Animations().Curves().RemoveOverride(reference, true);
                }
            }
        }
    };
    panels_.RegisterFactory("CurveEditor", "panel.curveEditor", [this] {
        return std::make_unique<CurveEditorPanel>(curveDocument_, assets_->Root());
    }, false);
    commands_.Register("curve.open", {[this] { panels_.Open("CurveEditor"); }, {}});
    menu_.RegisterTool({"panel.curveEditor", "curve.open"});
    rigDocument_.Initialize(assets_->Root());
    panels_.RegisterFactory("AnimationRig", "panel.animationRig", [this] {
        return std::make_unique<AnimationRigPanel>(rigDocument_, assets_->Root());
    }, false);
    commands_.Register("animation.rig.open", {[this] { panels_.Open("AnimationRig"); }, {}});
    menu_.RegisterTool({"panel.animationRig", "animation.rig.open"});
    if(session_.GetLevel()) {
        session_.GetLevel()->Animations().SetRoot(assets_->Root());
    }
    panels_.RegisterFactory("AnimationStudio", "panel.animationStudio", [this] {
        return std::make_unique<AnimationStudioPanel>(animationStudio_);
    }, false);
    commands_.Register("animation.open", {[this] { panels_.Open("AnimationStudio"); }, {}});
    menu_.RegisterTool({"panel.animationStudio", "animation.open"});
    for(const auto* type : {"KeyframeAnimation", "SkeletalAnimation", "CurveBinding"}) {
        const std::string id = type;
        const std::string curveProperty = id == "CurveBinding" ? "curveAsset" : "speedCurveAsset";
        commands_.Register("curve.editSelection." + id, {[this, id, curveProperty] {
            const auto value = properties_.Read({session_.GetSelection(), id, curveProperty, {}});
            if(value && std::holds_alternative<std::string>(*value)) {
                auto path = ResolveFileWithinRoot(assets_->Root(), std::get<std::string>(*value));
                if(path) {
                    pendingCurve_ = *path;
                }
            }
            panels_.Open("CurveEditor");
        }, {}});
        commands_.Register("curve.newSelection." + id, {[this, id, curveProperty] {
            panels_.Open("CurveEditor");
            if(curveDocument_.IsDirty()) {
                notifications_.Push("編集中のCurveを保存または破棄してから新規作成してください。", true);
                return;
            }
            std::string reference;
            for(size_t index = 1; index < 10000; ++index) {
                reference = "Curves/Curve" + std::to_string(index) + ".curve";
                auto path = ResolveFileWithinRoot(assets_->Root(), reference);
                if(path && !std::filesystem::exists(*path)) {
                    break;
                }
                reference.clear();
            }
            if(reference.empty()) {
                return;
            }
            curveDocument_.New();
            auto saved = curveDocument_.Save(reference);
            Report(saved);
            if(saved) {
                const PropertyHandle handle{session_.GetSelection(), id, curveProperty, {}};
                properties_.Begin(handle);
                if(!properties_.Preview(handle, curveDocument_.AssetReference())) {
                    properties_.Cancel();
                }
                properties_.Commit();
            }
        }, {}});
        commands_.Register("animation.previewSelection." + id, {[this, id] {
            panels_.Open("AnimationStudio");
            const auto value = properties_.Read({session_.GetSelection(), id, "clipAsset", {}});
            if(value && std::holds_alternative<std::string>(*value)) {
                auto path = ResolveFileWithinRoot(assets_->Root(), std::get<std::string>(*value));
                if(path) {
                    animationStudio_.pendingOpen = *path;
                    animationStudio_.pendingPreview = true;
                }
            }
        }, {}});
    }
    commands_.Register("animation.editSelection.SkeletalAnimation", {[this] {
        panels_.Open("AnimationStudio");
        if(!assets_) {
            return;
        }
        auto value = properties_.Read({session_.GetSelection(), "SkeletalAnimation", "controllerAsset", {}});
        if(!value || !std::holds_alternative<std::string>(*value) || std::get<std::string>(*value).empty()) {
            value = properties_.Read({session_.GetSelection(), "SkeletalAnimation", "clipAsset", {}});
        }
        if(value && std::holds_alternative<std::string>(*value) && !std::get<std::string>(*value).empty()) {
            const auto path = ResolveAnimationPath(assets_->Root(), std::get<std::string>(*value));
            if(path) {
                animationStudio_.pendingOpen = *path;
            } else {
                animationStudio_.Report(std::unexpected(path.error()));
            }
        }
    }, {}});
    commands_.Register("animation.previewCrossfade.SkeletalAnimation", {[this] {
        auto started = session_.BeginAnimationPreview();
        Report(started);
        if(!started) {
            return;
        }
        auto target = session_.GetPreviewLevel()->FindEntity(session_.GetSelection());
        if(auto* component = target.GetComponent<SkeletalAnimationComponent>()) {
            component->CrossFade(component->blendClipAsset, component->crossfadeDuration, component->blendSpeed, component->blendLoop);
            animationStudio_.preview = false;
            componentPreview_ = true;
        }
    }, {}});
    commands_.Register("animation.stopComponentPreview", {[this] {
        componentPreview_ = false;
        session_.EndAnimationPreview();
        animationStudio_.StopPreview(session_);
    }, {}});
    menu_.RegisterTool({"animation.stopPreview", "animation.stopComponentPreview"});
    levels_ = std::make_unique<AssetCatalog>(project ? project->Levels() : assets_->Root() / "Levels");
    sources_ = std::make_unique<AssetCatalog>(project ? project->Source() : root / "Source");
    logs_ = std::make_shared<BufferedLogBuffer>();
    auto sink = std::make_unique<BufferedLogSink>(logs_); logSink_ = sink.get();
    if(!Logger::Get().AddSink(std::move(sink))) logSink_ = nullptr;
    panels_.RegisterFactory("PlaceActors", "panel.placeActors", [] { return std::make_unique<PlaceActorsPanel>(); });
    panels_.RegisterFactory("Outliner", "panel.outliner", [] { return std::make_unique<OutlinerPanel>(); });
    panels_.RegisterFactory("Details", "panel.details", [this, project] {
        return std::make_unique<DetailsPanel>(categories_, &settings_, project);
    });
    panels_.RegisterFactory("CollisionLayers", "physics.settings", [this] {
        return std::make_unique<CollisionLayersPanel>(collisionLayers_);
    }, false);
    commands_.Register("physics.open", {[this] { panels_.Open("CollisionLayers"); }, {}});
    const auto inputFile = (project ? project->Config() : std::filesystem::absolute(root) / "Config") / "Input.settings";
    Report(session_.SetInputConfiguration(inputFile, assets_->Root()));
    panels_.RegisterFactory("InputConfiguration", "input.title", [this, inputFile] {
        return std::make_unique<InputConfigurationPanel>(inputFile, assets_->Root());
    }, false);
    assetEditor_.ConfigureInputOpen([this](const std::filesystem::path& path) {
        pendingInputAsset_ = path;
        panels_.Open("InputConfiguration");
    });
    commands_.Register("input.open", {[this] { panels_.Open("InputConfiguration"); }, {}});
    menu_.RegisterTool({"input.title", "input.open"});
    panels_.RegisterFactory("Viewport", "panel.viewport", [this] { return std::make_unique<ViewportPanel>(viewport_, viewportTools_, logs_); }, settings_.editor.viewport);
    panels_.RegisterFactory("OutputLog", "panel.log", [this] { return std::make_unique<OutputLogPanel>(logs_); });
    panels_.RegisterFactory("PostProcessGraph", "panel.postProcessGraph", [this] { return std::make_unique<PostProcessGraphPanel>(renderGraph_); }, false);
    commands_.Register("viewport.openLog", {[this] { panels_.Open("OutputLog"); }, {}});
    const auto projectRoot = project ? project->Root() : std::filesystem::absolute(root);
    const auto git = std::make_shared<GitService>(projectRoot);
    panels_.RegisterFactory("Terminal", "panel.terminal", [this, projectRoot, engineRoot, git] {
        return std::make_unique<TerminalPanel>(console_, settings_, projectRoot, engineRoot.empty() ? projectRoot : engineRoot, git);
    });
    panels_.RegisterFactory("GitChanges", "panel.gitChanges", [git] {
        return std::make_unique<GitChangesPanel>(git);
    }, false);
    const auto iconGuide = (engineRoot.empty() ? root : engineRoot) / "Resources/Editor/Icons/README.md";
    panels_.RegisterFactory("EditorIconGuide", "help.iconGuide", [iconGuide] {
        return std::make_unique<EditorIconGuidePanel>(iconGuide);
    }, false);
    InitializeContentServices(root, engineRoot, project);
    panels_.RegisterFactory("MaterialEditor", "panel.materialEditor", [] {
        return std::make_unique<UI::MaterialEditorPanel>();
    }, false);
    for (int index = 1; index <= 4; ++index) {
        const auto browserId = index == 1 ? std::string("ContentBrowser") : "ContentBrowser" + std::to_string(index);
        const auto title = index == 1 ? std::string("panel.content") : "panel.content" + std::to_string(index);
        panels_.RegisterFactory(
            browserId, title,
            [this, browserId, project] {
                return std::make_unique<ContentBrowserPanel>(
                    *assets_,
                    [this, project](const auto &path) {
                        if ((path.extension() == ".json" || path.extension() == ".level") &&
                            path.parent_path() == levels_->Root()) {
                            OpenLevel(path);
                        } else if (path.extension() == ".nxprefab" && ResolveFileWithinRoot(assets_->Root(),
                                   AssetCatalog::Utf8(path.lexically_relative(assets_->Root())))) {
                            pendingPrefab_ = path;
                        } else if (path.extension() == ".nxmat" || path.extension() == ".nxmatinstance") {
                            contentBrowser_->materialEditorFile = path;
                            panels_.Open("MaterialEditor");
                        } else if (path.extension() == ".nxanim" || path.extension() == ".nxcontroller" ||
                                   path.extension() == ".nxtimeline") {
                            animationStudio_.pendingOpen = path;
                            panels_.Open("AnimationStudio");
                        } else if (path.extension() == ".inputaction" || path.extension() == ".inputcontext") {
                            pendingInputAsset_ = path;
                            panels_.Open("InputConfiguration");
                        } else if (path.extension() == ".curve") {
                            // panel生成前でもdocument交換を保留し、未保存確認を経由する。
                            pendingCurve_ = path;
                            panels_.Open("CurveEditor");
                        } else if (SourceFileActions::Contains(sources_->Root(), path)) {
                            Report(SourceCodeEditor::OpenFile(path, project));
                        } else {
                            notifications_.Push(AssetCatalog::Utf8(path));
                        }
                    },
                    sources_.get(), &SourceCreation(), &settings_, levels_.get(), contentBrowser_, browserId);
            },
            index == 1);
    }
    panels_.RegisterFactory("Preferences", "edit.preferences", [this] {
        return std::make_unique<PreferencesPanel>(settings_, [this] {
            settingsChanged_ = true;
            if(!settings_.SaveEditor()) notifications_.Push(text_.Text("settings.saveFailed"), true);
        }, [this](const LocalizationService& text) {
            if(renderingSettingsDrawer_) {
                renderingSettingsDrawer_(text);
            }
        });
    }, false);
    RegisterCommands();
    RegisterToolbar();
    // 新規Panel/Commandは外部の機能登録から追加でき、中央の具象型一覧を変更しない。
    for(const auto& extension : extensions) extension(*this);

    // 拡張機能のセクションを登録した後、同じ安定IDへ保存済みの位置調整を適用する。
    toolbar_.SetOffsets(settings_.user.toolbarOffsets);
    toolbar_.SetPlacements(settings_.user.toolbarPlacements);
    toolbarLayoutRevision_ = toolbar_.LayoutRevision();
    for(auto& entry : panels_.Entries()) {
        auto it = settings_.user.panels.find(std::string(entry.Id()));
        if(it != settings_.user.panels.end()) entry.isOpen = it->second;
    }
    console_.Register("help", [this](auto) {
        std::string result; for(const auto& name : console_.Complete({})) result += name + '\n';
        result += "\nEntity targets: name, #ID from entity.list, or @selected. Quote names with spaces.\n"
            "Run an entity command without arguments for usage (entity.list lists entities).\n"
            "Example: entity.create Entity \"My Entity\"\n"
            "Example: entity.set @selected Transform.translation 1 2 3\n"
            "Use entity.info @selected to see components, properties and value formats.\n";
        return result;
    });
    console_.Register("echo", [](auto argument) { return std::string(argument); });
    console_.Register("log.clear", [this](auto) { logs_->Clear(); return std::string{}; });
    console_.Register("editor.undo", [this](auto) { return ConsoleService::Output{commands_.Execute("edit.undo") ? "" : "console.unavailable", true}; });
    console_.Register("editor.redo", [this](auto) { return ConsoleService::Output{commands_.Execute("edit.redo") ? "" : "console.unavailable", true}; });
    EntityConsoleCommands{session_, properties_, sceneEdits_, types_, [this] {
        SynchronizeDocument();
        return !session_.IsPlaying() && !documents_.ConfirmationRequired() && !documents_.NeedsSaveAs();
    }}.Register(console_);
    // FNV-1aでProjectの正規化パスを識別し、他Projectの配置を上書きしない。
    std::error_code pathError;
    const auto projectPath = AssetCatalog::Utf8(std::filesystem::weakly_canonical(root,pathError));
    uint64_t projectKey = 14695981039346656037ull;
    for(unsigned char byte : projectPath) { projectKey ^= byte; projectKey *= 1099511628211ull; }
    layout_.Initialize(settings_.UserDirectory() / "Workspaces" / std::to_string(projectKey),settings_.user.workspace);
    initialized_ = true;
    NEXUS_LOG_SUCCESS("Editor", "Editor workspace initialized.");
}
void EditorWorkspace::Report(const Result<void>& result, bool notify) {
    if(!result) {
        const auto message = result.error().GetMessageText();
        NEXUS_LOG_ERROR("Editor", message);
        if(notify) {
            notifications_.Push(message, true);
        }
    }
}
void EditorWorkspace::ReportDocumentError() {
    if(documents_.Error().empty()) { lastDocumentError_.clear(); return; }
    if(documents_.Error() != lastDocumentError_) {
        lastDocumentError_ = documents_.Error(); notifications_.Push(lastDocumentError_, true); NEXUS_LOG_ERROR("Editor", lastDocumentError_);
    }
}
void EditorWorkspace::SynchronizeDocument() {
    if(generation_ == session_.Generation()) return;
    if(session_.GetLevel() && assets_) {
        session_.GetLevel()->Animations().SetRoot(assets_->Root());
    }
    properties_.Reset(session_.GetLevel()); generation_ = session_.Generation();
    static_cast<void>(collisionLayers_.BindLevel());
    previousSelection_ = {}; revision_ = properties_.Revision();
}
// 同じAsset IDを別表記で開いた場合も、最初のセッションと配置を再利用する。
std::filesystem::path EditorWorkspace::WorkspaceFile(const std::filesystem::path& file) {
    const auto path = file.lexically_normal();
    if (path.empty() || !contentBrowser_) {
        return path;
    }
    const auto reference = contentBrowser_->Reference(path);
    const auto key = reference ? reference->root + "/" + reference->reference : AssetCatalog::Utf8(path);
    for (const auto& [open, id] : workspaceIds_) {
        if (id == key) {
            return open;
        }
    }
    workspaceIds_[path] = key;
    return path;
}

// パネルの参照先サービスは固定し、所有する文書とそのUndoコールバックを対で交換する。
void EditorWorkspace::SwitchWorld(const std::filesystem::path& key) {
    if (key == currentWorld_) {
        activeEditor_ = key.empty() ? "" : "Prefab";
        return;
    }
    if (session_.IsPlaying() || documents_.ConfirmationRequired() || documents_.SavePreviewPending() ||
        documents_.NeedsSaveAs() || viewportTools_.IsManipulating()) {
        return;
    }
    {
        if (key.empty() && !worlds_.contains(key)) {
            return;
        }
        session_.EndAnimationPreview();
        properties_.Commit();
        auto& old = worlds_[currentWorld_];
        old.document = std::move(session_.levelDocument_);
        old.selection = std::move(session_.selection_);
        old.history = std::move(properties_.History());
        old.dirty = session_.IsDirty();
        old.previewCamera = session_.previewCamera_;
        old.eye = viewportTools_.position_;
        old.yaw = viewportTools_.yaw_;
        old.pitch = viewportTools_.pitch_;
        auto destination = key;
        if (!worlds_.contains(key)) {
            // 新規Prefabの読込が失敗した場合は、退避した元文書をそのまま戻す。
            auto loaded = session_.Open(key);
            if (!loaded) {
                Report(loaded);
                destination = currentWorld_;
            } else {
                prefabTabs_.push_back(key);
            }
        }
        currentWorld_ = destination;
        if (auto it = worlds_.find(destination); it != worlds_.end()) {
            auto& next = it->second;
            session_.levelDocument_ = std::move(next.document);
            session_.selection_ = std::move(next.selection);
            session_.dirty_ = next.dirty;
            session_.previewCamera_ = next.previewCamera;
            ++session_.generation_;
            SynchronizeDocument();
            properties_.History() = std::move(next.history);
            revision_ = properties_.Revision();
            viewportTools_.position_ = next.eye;
            viewportTools_.yaw_ = next.yaw;
            viewportTools_.pitch_ = next.pitch;
            viewportTools_.generation_ = session_.Generation();
            worlds_.erase(it);
        } else {
            SynchronizeDocument();
        }
    }
    activeEditor_ = currentWorld_.empty() ? "" : "Prefab";
}

void EditorWorkspace::OpenLevel(const std::filesystem::path& path) {
    if (path.extension() == ".nxprefab") {
        SwitchWorld(WorkspaceFile(path));
        return;
    }
    if (!currentWorld_.empty()) {
        SwitchWorld({});
        if (!currentWorld_.empty()) {
            return;
        }
    }
    documents_.Request(EditorDocumentService::Action::Open, path);
    SynchronizeDocument(); ReportDocumentError();
    if(auto* document = session_.GetLevelDocument(); document && document->GetFilePath() == path && !session_.IsEditingPrefab()) RememberLevel(path);
}
void EditorWorkspace::RememberLevel(const std::filesystem::path& path) {
    // 保存・作成を通知したときだけ候補を無効化する。Level一覧の定期走査は行わない。
    if(levels_) {
        levels_->Refresh();
    }
    auto value = AssetCatalog::Utf8(path); std::erase(recent_, value); recent_.insert(recent_.begin(), value);
    if(recent_.size() > 10) recent_.resize(10);
    settings_.user.recentLevels = recent_;
    if(!settings_.SaveUser()) notifications_.Push(text_.Text("settings.saveFailed"), true);
}
// 保存と終了を扱う描画ループに、Workspace所有の文書サービスを渡す。
EditorDocumentService& EditorWorkspace::Documents() noexcept {
    return documents_;
}

void EditorWorkspace::RequestExit() {
    // アプリ終了もタブと同じ保存経路を使い、失敗・キャンセル時には終了を中断する。
    if (contentBrowser_) {
        for (const auto& file : materialTabs_) {
            if (contentBrowser_->MaterialDirty(file)) {
                exitAfterMaterials_ = true;
                closingMaterial_ = file;
                return;
            }
        }
    }
    for(const auto& entry : panels_.Entries()) {
        if(entry.Id() == "InputConfiguration" && entry.panel &&
            static_cast<InputConfigurationPanel*>(entry.panel.get())->HasUnsavedChanges()) {
            panels_.Open("InputConfiguration");
            notifications_.Push(text_.Text("input.workspace.unsavedClose"), true);
            return;
        }
    }
    if (!session_.IsPlaying()) {
        for (const auto& file : prefabTabs_) {
            if (file == currentWorld_ ? documents_.IsDirty() : worlds_.at(file).dirty || worlds_.at(file).history.IsDirty()) {
                exitAfterPrefabs_ = true;
                closePrefab_ = file;
                return;
            }
        }
        if (!currentWorld_.empty()) {
            SwitchWorld({});
            if (!currentWorld_.empty()) {
                return;
            }
        }
    }
    if(curveDocument_.IsDirty() && !curveExitApproved_) {
        curveExitRequested_ = true;
        panels_.Open("CurveEditor");
        return;
    }
    if(rigDocument_.IsDirty() && !rigExitApproved_) {
        rigExitRequested_ = true;
        panels_.Open("AnimationRig");
        return;
    }
    if(animationStudio_.HasUnsaved()) {
        animationStudio_.exitRequested = true;
        return;
    }
    curveExitApproved_ = false;
    rigExitApproved_ = false;
    if(session_.IsPlaying()) {
        exitAfterPlay_ = true;
        RequestPlayStop();
    } else {
        documents_.Request(EditorDocumentService::Action::Exit);
    }
}
void EditorWorkspace::RegisterToolbar() {
    // 機能の実行処理はRegisterCommandsで登録する。ここでは表示名と配置順だけを接続する。
    toolbar_.RegisterButton("file.save", "file.save", "file.save", 10);
    toolbar_.RegisterButton("edit.undo", "edit.undo", "edit.undo", 20);
    toolbar_.RegisterButton("edit.redo", "edit.redo", "edit.redo", 30);
    toolbar_.RegisterSection({"play.mode",90,12,[this](const auto& text,const auto&) {
        ImGui::TextDisabled("%s",text.Text(playMode_ == PlayMode::Editor ? "play.mode.editor" : "play.mode.window").c_str());
    }});
    toolbar_.RegisterButton("play.start", "play.start", "play.start", 100);

    // Pauseは現在状態に応じて表示名が変わるため、専用セクションとして登録する。
    // 実行可否と実行処理は、通常のボタンと同じCommandを使用する。
    toolbar_.RegisterSection({"play.pause", 110, 7, [this](const auto& text, const auto& commands) {
        const auto label = session_.IsPaused() ? "play.resume" : "play.pause";
        ImGui::BeginDisabled(!commands.CanExecute("play.pause"));
        if(UI::EditorIconButton(label, text.Label(label, "button").c_str())) {
            commands.Execute("play.pause");
        }
        ImGui::EndDisabled();

        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip(); ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
            ImGui::TextUnformatted(text.Text(std::string(label) + ".hint").c_str());
            ImGui::PopTextWrapPos(); ImGui::EndTooltip();
        }
    }});
    toolbar_.RegisterButton("play.stop", "play.stop", "play.stop", 120);
    toolbar_.RegisterButton("project.reloadCpp", "Reload C++", "project.reloadCpp", 125);

    // ギズモ・視点・表示の操作はViewport内のオプションへ配置する。
}

void EditorWorkspace::RequestPlayStop() {
    // Toolbarと終了要求から同じ確認経路を使う。Pauseを先に固定してから一覧を開く。
    if(confirmPlayStop_) {
        return;
    }
    if (runtimeEpoch_ != session_.PlayEpoch()) {
        runtimeProperties_.ClearRuntimeChanges();
        runtimeEpoch_ = session_.PlayEpoch();
    }
    runtimeProperties_.Commit();
    if (auto* play = session_.GetPlayLevel(); play && session_.GetLevel()) {
        auto& changes = runtimeProperties_.RuntimeChanges();
        play->GetScene()->ForEach<PrimitiveRenderComponent, PersistentIdComponent>(
            [&](Entity entity, const PrimitiveRenderComponent& renderer, const PersistentIdComponent& id) {
                const auto* values = renderer.GetDynamicMaterial();
                const auto original = session_.GetLevel()->FindEntity(id.value);
                const auto* authored = original.GetComponent<PrimitiveRenderComponent>();
                if ((!values && renderer.dynamicSlots.empty()) || !authored || renderer.materialAsset != authored->materialAsset ||
                    renderer.meshAsset != authored->meshAsset || renderer.shape != authored->shape ||
                    renderer.materialSlotName != authored->materialSlotName) {
                    return;
                }
                const auto queue = [&](const char* property, const auto& value) {
                    if (!value) {
                        return;
                    }
                    const PropertyHandle handle{id.value, "PrimitiveRender", property};
                    const auto baseline = properties_.Read(handle);
                    if (!baseline || *baseline == PropertyValue(*value) ||
                        std::ranges::find(changes, handle, &PropertyEditService::RuntimeChange::handle) != changes.end()) {
                        return;
                    }
                    const auto* name = entity.GetComponent<NameComponent>();
                    changes.push_back({handle, baseline, *baseline, PropertyValue(*value),
                        name ? name->name : std::string{}, types_.Generation(), false, true});
                };
                // 名前付きSlotや継承材質は、元の材質値を展開せずに差分を一括で保持する。
                auto slots = authored->materialSlotOverrides;
                bool keepSlots = false;
                const auto keepSlot = [&](const std::string& slotName, const DynamicMaterialValues& valuesToKeep) {
                    if (valuesToKeep == DynamicMaterialValues{}) {
                        return;
                    }
                    auto found = std::ranges::find_if(slots, [&](const auto& slot) {
                        return slot.first == slotName;
                    });
                    if (found == slots.end()) {
                        slots.emplace_back(slotName, DynamicMaterialValues{});
                        found = std::prev(slots.end());
                    }
                    MergeMaterialValues(found->second, valuesToKeep);
                    keepSlots = true;
                };
                for (const auto& slot : renderer.dynamicSlots) {
                    if (const auto* slotValues = renderer.GetDynamicMaterial(slot.token)) {
                        keepSlot(slot.target, *slotValues);
                    }
                }
                const bool keepBinding = values && (!values->graphValues.empty() || !renderer.materialSlotName.empty() || !authored->material.enabled ||
                    !renderer.material.enabled || authored->material.slot != 0 || renderer.material.slot != 0);
                if (keepBinding) {
                    keepSlot(renderer.materialSlotName, *values);
                }
                if (keepSlots) {
                    queue("materialSlotOverrides", std::optional{SerializeMaterialSlots(slots)});
                }
                if (!values || keepBinding) {
                    return;
                }
                queue("materialBaseColor", values->baseColor);
                queue("materialMetallic", values->metallic);
                queue("materialRoughness", values->roughness);
                queue("materialNormalScale", values->normalScale);
                queue("materialEmissive", values->emissive);
                queue("materialOcclusion", values->occlusionStrength);
            });
    }
    if(runtimeProperties_.RuntimeChanges().empty()) {
        FinishPlayStop();
        return;
    }
    const bool wasPaused = session_.IsPaused();
    if(!wasPaused && session_.IsPlaying()) {
        session_.TogglePause();
    }
    resumePlayOnCancel_ = !wasPaused && session_.IsPaused();
    confirmPlayStop_ = true;
    runtimeProperties_.BindRuntime(session_.GetPlayLevel(), properties_, false);
}

void EditorWorkspace::FinishPlayStop() {
    session_.StopPlay();
    if(auto* level = session_.GetLevel()) {
        // 実行Worldだけで生成された選択は、編集Worldへ戻る時点で外す。
        std::vector<PersistentId> restoredSelection;
        for(const auto id : session_.Selection().All()) {
            if(level->FindEntity(id).IsAlive()) {
                restoredSelection.push_back(id);
            }
        }
        if(restoredSelection.size() != session_.Selection().All().size()) {
            session_.Selection().Replace(restoredSelection);
        }
    }
    runtimeProperties_.ClearRuntimeChanges();
    confirmPlayStop_ = false;
    showRuntimeChanges_ = false;
    runtimeChangeSearch_.clear();
    if(exitAfterPlay_) {
        exitAfterPlay_ = false;
        documents_.Request(EditorDocumentService::Action::Exit);
    }
}

void EditorWorkspace::RegisterCommands() {
    EditorCommandRegistry::Command nativeReload{[this] {
        if(!LiveCodingAgent::RequestReload()) Report(std::unexpected(Error(ErrorCategory::Framework, 239, "Native Reload unavailable or busy. Module-only mode requires an opt-in development build and an active Native Game Module session.")));
    }, [this] { return LiveCodingAgent::CanReload() && !IsProjectOperationActive() && !commands_.IsChecked("project.runStandalone"); }};
    // Compile要求からpatch完了までを公開し、Managed Compileや通常Buildとの競合を防ぐ。
    nativeReload.isChecked = [] { const auto state = LiveCodingAgent::State(); return state == NativeReloadState::Queued || state == NativeReloadState::Reloading; };
    commands_.Register("project.reloadCpp", std::move(nativeReload));
    menu_.RegisterTool({"Reload C++", "project.reloadCpp"});
    const auto editing = [this] { return !session_.IsPlaying() && !documents_.ConfirmationRequired() && !documents_.NeedsSaveAs(); };
    const auto sceneResult = [this](bool result) { if(!result) notifications_.Push(text_.Text("edit.rejected"), true); };
    commands_.Register("file.new", {[this] {
        SwitchWorld({});
        if (currentWorld_.empty()) {
            documents_.Request(EditorDocumentService::Action::New);
        }
    }, editing});
    commands_.Register("file.open", {[this] { fileOperation_ = "open"; filePath_.fill(0); }, editing});
    commands_.Register("file.save", {[this] {
        if(documents_.Save()) notifications_.Push(text_.Text("file.saved"));
        ReportDocumentError();
    }, [this, editing] { return editing() && session_.GetLevelDocument(); }});
    commands_.Register("file.saveAs", {[this] { fileOperation_ = "saveAs"; filePath_.fill(0); }, editing});
    commands_.Register("file.exit", {[this] { RequestExit(); }, {}});
    commands_.Register("edit.undo", {[this] {
        if(curveDocument_.focused) {
            curveDocument_.Undo();
            return;
        }
        const bool success = collisionLayers_.focused ? collisionLayers_.Undo() : properties_.Undo();
        if(!success) {
            notifications_.Push(text_.Text("edit.rejected"), true);
        }
    }, [this, editing] {
        if(curveDocument_.focused) {
            return curveDocument_.CanUndo();
        }
        return editing() && (collisionLayers_.focused ? collisionLayers_.CanUndo() : properties_.CanUndo());
    }});
    commands_.Register("edit.redo", {[this] {
        if(curveDocument_.focused) {
            curveDocument_.Redo();
            return;
        }
        const bool success = collisionLayers_.focused ? collisionLayers_.Redo() : properties_.Redo();
        if(!success) {
            notifications_.Push(text_.Text("edit.rejected"), true);
        }
    }, [this, editing] {
        if(curveDocument_.focused) {
            return curveDocument_.CanRedo();
        }
        return editing() && (collisionLayers_.focused ? collisionLayers_.CanRedo() : properties_.CanRedo());
    }});
    commands_.Register("edit.delete", {[this, sceneResult] { sceneResult(sceneEdits_.DeleteSelection()); },
        [this, editing] { return editing() && session_.GetSelectedEntity().IsAlive(); }});
    commands_.Register("scene.entity", {[this, sceneResult] { sceneResult(sceneEdits_.Create("Entity")); }, editing});
    commands_.Register("scene.camera", {[this, sceneResult] { sceneResult(sceneEdits_.Create("Camera")); }, editing});
    commands_.Register("scene.model", {[this, sceneResult] { sceneResult(sceneEdits_.Create("Model")); }, editing});
    commands_.Register("scene.light", {[this, sceneResult] { sceneResult(sceneEdits_.Create("DirectionalLight")); }, editing});
    commands_.Register("scene.sky", {[this, sceneResult] { sceneResult(sceneEdits_.Create("Sky")); }, editing});
    const auto canChangeMode = [this] { return !session_.IsPlaying() && !IsProjectOperationActive() && !commands_.IsChecked("project.runStandalone"); };
    EditorCommandRegistry::Command editorMode{[this] { playMode_ = PlayMode::Editor; },canChangeMode};
    editorMode.isChecked = [this] { return playMode_ == PlayMode::Editor; };
    commands_.Register("play.mode.editor",std::move(editorMode));
    EditorCommandRegistry::Command windowMode{[this] { playMode_ = PlayMode::SeparateWindow; },[this,canChangeMode] {
        return canChangeMode() && commands_.CanExecute("project.runStandalone");
    }};
    windowMode.isChecked = [this] { return playMode_ == PlayMode::SeparateWindow; };
    commands_.Register("play.mode.window",std::move(windowMode));
    commands_.Register("prefab.close", {[this] {
        pendingPrefab_ = std::filesystem::path{};
    }, [this] {
        return session_.IsEditingPrefab();
    }});
    commands_.Register("play.start", {[this, sceneResult] {
        if(playMode_ == PlayMode::SeparateWindow) { commands_.Execute("project.runStandalone"); return; }
        if(commands_.Execute("project.prepareCSharpPlay")) {
            return;
        }
        properties_.Commit();
        if(!session_.StartPlay()) {
            if(session_.GetPlayError()) notifications_.Push(session_.GetPlayError()->GetMessageText(), true);
            else sceneResult(false);
        }
    }, [this,editing] {
        return editing() && !session_.IsEditingPrefab() && !IsProjectOperationActive() && !commands_.IsChecked("project.runStandalone") &&
            (playMode_ == PlayMode::Editor || commands_.CanExecute("project.runStandalone"));
    }});
    EditorCommandRegistry::Command pause{[this] { session_.TogglePause(); },[this] { return session_.IsPlaying() && !confirmPlayStop_ && !session_.IsCSharpSuspended(); }};
    pause.isChecked = [this] { return session_.IsPaused(); };
    commands_.Register("play.pause",std::move(pause));
    commands_.Register("play.stop", {[this] {
        if(session_.IsPlaying()) {
            RequestPlayStop();
        }
        else if(!commands_.Execute("project.cancelCSharpPlay")) {
            commands_.Execute("project.stopStandalone");
        }
    }, [this] {
        return session_.IsPlaying() || commands_.CanExecute("project.cancelCSharpPlay") ||
            commands_.CanExecute("project.stopStandalone");
    }});
    commands_.Register("runtimeEdit.open", {[this] { showRuntimeChanges_ = true; }, {}});
    commands_.Register("edit.preferences", {[this] { panels_.Open("Preferences"); }, {}});
    commands_.Register("focus.details", {[this] { panels_.Open("Details"); ImGui::SetWindowFocus(text_.Label("panel.details", "Details").c_str()); }, {}});
    commands_.Register("window.reset", {[this] { layout_.Reset(); }, {}});
    for(const std::string name : {"General", "Lighting", "Animation"}) {
        commands_.Register("workspace." + name, {[this, name] {
            layout_.SwitchProfile(name,settings_.user.autoSaveLayout); settings_.user.workspace = name;
            if(!settings_.SaveUser()) notifications_.Push(text_.Text("settings.saveFailed"),true);
        }, {}});
    }
    commands_.Register("viewport.focus", {[this] { viewportTools_.FocusSelection(); }, [this, editing] { return editing() && session_.GetSelectedEntity().IsAlive(); }});
    commands_.Register("help.about", {[this] { showAbout_ = true; }, {}});
    commands_.Register("help.iconGuide", {[this] { panels_.Open("EditorIconGuide"); }, {}});
    commands_.Bind("file.new", ImGuiKey_N, true, false, false, "Ctrl+N");
    commands_.Bind("file.open", ImGuiKey_O, true, false, false, "Ctrl+O");
    commands_.Bind("file.save", ImGuiKey_S, true, false, false, "Ctrl+S");
    commands_.Bind("file.saveAs", ImGuiKey_S, true, true, false, "Ctrl+Shift+S");
    commands_.Bind("edit.undo", ImGuiKey_Z, true, false, false, "Ctrl+Z");
    commands_.Bind("edit.redo", ImGuiKey_Y, true, false, false, "Ctrl+Y");
    commands_.Bind("edit.delete", ImGuiKey_Delete, false, false, false, "Delete");
    commands_.Bind("play.start", ImGuiKey_F5, false, false, false, "F5");
    commands_.Bind("play.stop", ImGuiKey_F5, false, true, false, "Shift+F5");
    commands_.Bind("viewport.focus", ImGuiKey_F, false, false, false, "F");
}
void EditorWorkspace::ApplyUserSettings() {
    viewportTools_.SetGizmoVisible(settings_.editor.gizmo);
    text_.SetLanguage(settings_.user.language);
    UI::ApplyEditorStyle({settings_.user.theme == "Light", settings_.user.fontSize, settings_.user.uiScale * dpiScale_});
    if(!settings_.SaveUser()) notifications_.Push(text_.Text("settings.saveFailed"), true);
    settingsChanged_ = false;
}
void EditorWorkspace::DrawUnsavedDialog() {
    if(documents_.ConfirmationRequired()) ImGui::OpenPopup("###Unsaved");
    if(ImGui::BeginPopupModal(text_.Label("file.unsaved", "Unsaved").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(text_.Text("file.unsavedBody").c_str());
        if(ImGui::Button(text_.Label("file.save", "save").c_str())) {
            if(documents_.Save() || documents_.NeedsSaveAs()) ImGui::CloseCurrentPopup();
            ReportDocumentError();
        }
        ImGui::SameLine();
        if(ImGui::Button(text_.Label("file.discard", "discard").c_str())) { documents_.Discard(); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if(ImGui::Button(text_.Label("cancel", "cancel").c_str())) { documents_.Cancel(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}
void EditorWorkspace::DrawFileDialog() {
    if(documents_.NeedsSaveAs() && fileOperation_.empty()) { fileOperation_ = "saveAs"; filePath_.fill(0); }
    if(!fileOperation_.empty()) ImGui::OpenPopup("###LevelPath");
    if(ImGui::BeginPopupModal(text_.Label("file.path", "LevelPath").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::InputText(text_.Label("file.path", "path").c_str(), filePath_.data(), filePath_.size());
        if(ImGui::Button(text_.Label("apply", "apply").c_str()) && filePath_[0]) {
            auto path = std::filesystem::path{ConvertString(std::string{filePath_.data()})};
            bool complete = true;
            if(fileOperation_ == "open") OpenLevel(path);
            else {
                complete = documents_.Save(path); ReportDocumentError();
                if(complete) {
                    if(path.extension() == ".nxprefab") {
                        assets_->Refresh();
                    } else {
                        RememberLevel(path);
                    }
                    notifications_.Push(text_.Text("file.saved"));
                }
            }
            if(complete) { fileOperation_.clear(); ImGui::CloseCurrentPopup(); }
        }
        if(!documents_.Error().empty()) ImGui::TextWrapped("%s", documents_.Error().c_str());
        ImGui::SameLine();
        if(ImGui::Button(text_.Label("cancel", "cancel").c_str())) { fileOperation_.clear(); documents_.Cancel(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}
void EditorWorkspace::PrepareFrame() {
    if(!initialized_) return;
    if(reloadPoller_) reloadPoller_();
    // ToolbarやPanelの表示有無で完了通知と子Runtime起動の進行を変えない。
    for(const auto& poll : framePollers_) poll();
    if(settingsChanged_) ApplyUserSettings();
}
// メニューが確保した領域の下にタブを置く。DockSpaceのWorkRectを確定する前に選択を処理する。
void EditorWorkspace::DrawWorkspaceBar() {
    if (!contentBrowser_) {
        return;
    }
    auto& browser = *contentBrowser_;
    auto requested = std::exchange(panels_.requestedEditor, {});
    const auto previous = activeMaterial_;
    const auto previousSuffix = workspaceSuffix_;
    const auto selectMaterial = [&](const auto& file) {
        activeMaterial_ = file;
        activeEditor_ = "MaterialEditor";
        browser.materialEditorFile = file;
    };
    if (requested == "InputConfiguration") {
        activeEditor_ = requested;
    } else if (requested == "AnimationStudio") {
        studioTab_ = true;
        activeEditor_ = requested;
    } else if (!browser.materialEditorFile.empty() &&
               (requested == "MaterialEditor" || browser.materialEditorFile != activeMaterial_)) {
        const auto file = WorkspaceFile(browser.materialEditorFile);
        if (std::ranges::find(materialTabs_, file) == materialTabs_.end()) {
            materialTabs_.push_back(file);
        }
        selectMaterial(file);
    }
    if (activeEditor_ == "MaterialEditor" && activeMaterial_.empty()) {
        activeEditor_.clear();
    }
    if (activeEditor_.empty() && !currentWorld_.empty()) {
        activeEditor_ = "Prefab";
    } else if (activeEditor_ == "Prefab" && !session_.IsEditingPrefab()) {
        activeEditor_.clear();
    }
    // 横スクロールのための空行を予約せず、フォントに合わせた一段だけを確保する。
    const float em = ImGui::GetFontSize();
    const float height = ImGui::GetFrameHeight() + 4.f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {4.f, 0.f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_TitleBg));
    const bool visible = ImGui::BeginViewportSideBar("###WorkspaceTabs", ImGui::GetMainViewport(), ImGuiDir_Up,
        height, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (visible) {
        if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.f) {
            ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * em * 5.f);
        }
        if (exitAfterMaterials_ && !closingMaterial_.empty() && browser.MaterialDirty(closingMaterial_) &&
            !ImGui::IsPopupOpen("Unsaved material") && browser.saveAndClose.empty()) {
            selectMaterial(closingMaterial_);
            ImGui::OpenPopup("Unsaved material");
        }
        // アイコン・ラベル・未保存印は同じヒット領域に収め、閉じる操作だけを分ける。
        bool closePressed = false;
        const auto tab = [&](const char* icon, const std::string& name, bool selected, bool dirty, bool closable) {
            const auto pos = ImGui::GetCursorScreenPos();
            const float textWidth = ImGui::CalcTextSize(name.c_str()).x;
            const float labelWidth = (std::min)(textWidth, em * 13.f);
            const float mainWidth = em * (dirty ? 3.25f : 2.5f) + labelWidth;
            const float width = mainWidth + (closable ? em * 1.35f : 0.f);
            const float mid = pos.y + height * .5f;
            const bool pressed = ImGui::InvisibleButton("##SelectWorkspace", {mainWidth, height});
            // 選択が変わった時だけ追従し、利用者のホイール操作とは競合させない。
            if (selected) {
                auto* storage = ImGui::GetStateStorage();
                const auto last = ImHashStr("WorkspaceSelection");
                const int id = static_cast<int>(ImGui::GetItemID());
                if (storage->GetInt(last) != id) {
                    storage->SetInt(last, id);
                    const float x = pos.x - ImGui::GetWindowPos().x;
                    if (x < 0.f || x + width > ImGui::GetWindowWidth()) {
                        ImGui::SetScrollFromPosX(x + width * .5f, .5f);
                    }
                }
            }
            const bool hovered = ImGui::IsItemHovered();
            closePressed = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle) && closable;
            if (hovered && labelWidth < textWidth) {
                ImGui::SetTooltip("%s", name.c_str());
            }
            bool closeHovered = false;
            if (closable) {
                ImGui::SameLine(0, 0);
                const bool clicked = ImGui::InvisibleButton("##CloseWorkspace", {width - mainWidth, height});
                closePressed = closePressed || clicked;
                closeHovered = ImGui::IsItemHovered();
            }
            auto* draw = ImGui::GetWindowDrawList();
            const ImVec2 end{pos.x + width, pos.y + height};
            const auto accent = ImGui::GetColorU32(ImGuiCol_TabSelectedOverline);
            if (selected || hovered || closeHovered) {
                draw->AddRectFilled(pos, end, ImGui::GetColorU32(selected ? ImGuiCol_WindowBg : ImGuiCol_FrameBgHovered));
            }
            if (selected) {
                draw->AddRectFilled(pos, {end.x, pos.y + 2.f}, accent);
            } else {
                draw->AddLine({end.x, pos.y + 6.f}, {end.x, end.y - 6.f}, ImGui::GetColorU32(ImGuiCol_Border));
            }
            const float left = pos.x + em * .55f;
            const float top = mid - em * .5f;
            if (const auto* image = UI::FindEditorIcon(icon)) {
                const auto region = UI::ResolveEditorIconRegion(*image, em);
                draw->AddImage(*image, {left, top}, {left + em, top + em}, region.uv0, region.uv1, ImGui::GetColorU32(region.tint));
            }
            const float textX = left + em * 1.35f;
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetColorU32(ImGuiCol_Text, selected || hovered ? 1.f : .8f));
            // 端数座標を丸める省略描画は長い名前だけに使い、短い名前の末尾が欠けるのを防ぐ。
            if (textWidth <= labelWidth) {
                draw->AddText({textX, top}, ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
            } else {
                ImGui::RenderTextEllipsis(draw, {textX, top}, {textX + labelWidth, top + em},
                    textX + labelWidth, name.c_str(), nullptr, nullptr);
            }
            ImGui::PopStyleColor();
            if (dirty) {
                draw->AddCircleFilled({textX + labelWidth + em * .55f, mid}, em * .19f, accent);
            }
            if (closable) {
                const float x = end.x - em * .75f;
                const float r = em * .21f;
                if (closeHovered) {
                    draw->AddCircleFilled({x, mid}, em * .53f, ImGui::GetColorU32(ImGuiCol_ButtonHovered));
                }
                const auto ink = ImGui::GetColorU32(ImGuiCol_Text, closeHovered ? 1.f : .65f);
                draw->AddLine({x-r, mid-r}, {x+r, mid+r}, ink, 1.4f);
                draw->AddLine({x-r, mid+r}, {x+r, mid-r}, ink, 1.4f);
            }
            return pressed;
        };
        const auto dirtyWorld = [&](const std::filesystem::path& path) {
            if (path == currentWorld_) {
                return documents_.IsDirty();
            }
            const auto& parked = worlds_.at(path);
            return parked.dirty || parked.history.IsDirty();
        };
        if (tab("asset_level", "Scene Editor", activeEditor_.empty(), dirtyWorld({}), false)) {
            pendingPrefab_ = std::filesystem::path{};
        }
        for (auto& entry : panels_.Entries()) {
            if (entry.Id() != "InputConfiguration" || !entry.isOpen) {
                continue;
            }
            auto* input = static_cast<InputConfigurationPanel*>(entry.panel.get());
            const bool dirty = input && input->HasUnsavedChanges();
            ImGui::PushID("InputConfiguration");
            ImGui::SameLine(0, 1.f);
            if (tab("asset_input_action", text_.Text("input.title"), activeEditor_ == entry.id, dirty, true)) {
                activeEditor_ = entry.id;
            }
            if (closePressed) {
                if (dirty) {
                    activeEditor_ = entry.id;
                    notifications_.Push(text_.Text("input.workspace.unsavedClose"), true);
                } else {
                    entry.isOpen = false;
                    if (activeEditor_ == entry.id) {
                        activeEditor_.clear();
                    }
                }
            }
            ImGui::PopID();
            break;
        }
        for (const auto& file : prefabTabs_) {
            ImGui::SameLine(0, 1.f);
            ImGui::PushID(AssetCatalog::Utf8(file).c_str());
            const auto label = AssetCatalog::Utf8(file.stem());
            if (tab("asset_prefab", label, activeEditor_ == "Prefab" && currentWorld_ == file, dirtyWorld(file), true)) {
                pendingPrefab_ = file;
            }
            if (closePressed) {
                closePrefab_ = file;
            }
            ImGui::PopID();
        }
        if (!closePrefab_.empty() && !session_.IsPlaying()) {
            bool close = !dirtyWorld(closePrefab_);
            if (!close) {
                ImGui::OpenPopup("Unsaved prefab");
            }
            if (ImGui::BeginPopupModal("Unsaved prefab", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextUnformatted(AssetCatalog::Utf8(closePrefab_.filename()).c_str());
                if (ImGui::Button("Save & Close")) {
                    if (currentWorld_ == closePrefab_) {
                        close = documents_.Save();
                    } else {
                        auto saved = worlds_.at(closePrefab_).document->Save();
                        close = saved.has_value();
                        Report(saved);
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Discard")) {
                    close = true;
                }
                ImGui::SameLine();
                if (ImGui::Button("Cancel")) {
                    closePrefab_.clear();
                    exitAfterPrefabs_ = false;
                    ImGui::CloseCurrentPopup();
                }
                if (close) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (close) {
                if (currentWorld_ == closePrefab_) {
                    SwitchWorld({});
                }
                if (currentWorld_ != closePrefab_) {
                    worlds_.erase(closePrefab_);
                    workspaceIds_.erase(closePrefab_);
                    std::erase(prefabTabs_, closePrefab_);
                    closePrefab_.clear();
                    if (exitAfterPrefabs_) {
                        exitAfterPrefabs_ = false;
                        RequestExit();
                    }
                }
            }
        }
        for (const auto& file : materialTabs_) {
            ImGui::SameLine(0, 1.f);
            ImGui::PushID(AssetCatalog::Utf8(file).c_str());
            const auto label = AssetCatalog::Utf8(file.stem());
            if (tab("asset_material", label, activeEditor_ == "MaterialEditor" && activeMaterial_ == file, browser.MaterialDirty(file), true)) {
                selectMaterial(file);
            }
            if (closePressed) {
                closingMaterial_ = file;
                if (browser.MaterialDirty(file)) {
                    selectMaterial(file);
                    ImGui::PopID();
                    ImGui::OpenPopup("Unsaved material");
                    continue;
                }
            }
            ImGui::PopID();
        }
        if (studioTab_) {
            const auto& current = animationStudio_.reference;
            if (!animationStudio_.pendingOpen && std::ranges::find(studioTabs_, current) == studioTabs_.end()) {
                studioTabs_.push_back(current);
            }
            bool close = false;
            for (const auto& path : studioTabs_) {
                ImGui::SameLine(0, 1.f);
                ImGui::PushID(path.c_str());
                const auto name = AssetCatalog::Utf8(std::filesystem::path(ConvertString(path)).stem());
                const bool selected = activeEditor_ == "AnimationStudio" && current == path;
                if (tab("asset_animation", name, selected, animationStudio_.DraftDirty(path), selected)) {
                    activeEditor_ = "AnimationStudio";
                    if (current != path) {
                        animationStudio_.pendingOpen = assets_->Root() / ConvertString(path);
                    }
                }
                if (closePressed) {
                    close = true;
                }
                ImGui::PopID();
            }
            if (close && animationStudio_.dirty) {
                close = false;
                ImGui::OpenPopup("Close Animation Studio");
            }
            if (ImGui::BeginPopupModal("Close Animation Studio", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                if (ImGui::Button("Save & Close")) {
                    const auto result = animationStudio_.Save();
                    animationStudio_.Report(result);
                    close = result.has_value();
                }
                ImGui::SameLine();
                if (ImGui::Button("Discard")) {
                    close = true;
                }
                ImGui::SameLine();
                if (close || ImGui::Button("Cancel")) {
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (close) {
                std::erase(studioTabs_, current);
                animationStudio_.StopPreview(session_);
                animationStudio_.CloseActive();
                studioTab_ = !studioTabs_.empty();
                if (studioTab_) {
                    animationStudio_.pendingOpen = assets_->Root() / ConvertString(studioTabs_.back());
                } else {
                    activeEditor_.clear();
                }
            }
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {.5f, .5f});
        if (ImGui::BeginPopupModal("Unsaved material", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(AssetCatalog::Utf8(closingMaterial_.filename()).c_str());
            if (ImGui::Button("Save & Close")) {
                // 保存は文書の競合検査・Undo登録を通し、成功後のフレームでのみ閉じる。
                browser.saveAndClose = closingMaterial_;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Discard")) {
                browser.ApplyMaterialDraft(closingMaterial_, std::nullopt);
                browser.materialDocuments.erase(closingMaterial_);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                exitAfterMaterials_ = false;
                closingMaterial_.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    if (!closingMaterial_.empty() && !browser.MaterialDirty(closingMaterial_)) {
        std::erase(materialTabs_, closingMaterial_);
        workspaceIds_.erase(closingMaterial_);
        if (activeMaterial_ == closingMaterial_) {
            activeMaterial_.clear();
            browser.materialEditorFile.clear();
            if (activeEditor_ == "MaterialEditor") {
                activeEditor_.clear();
            }
        }
        closingMaterial_.clear();
        if (exitAfterMaterials_) {
            exitAfterMaterials_ = false;
            RequestExit();
        }
    }
    if (previous != activeMaterial_) {
        if (!previous.empty()) {
            browser.previewStates[previous] = browser;
        }
        static_cast<MaterialPreviewState&>(browser) = browser.previewStates[activeMaterial_];
    }
    workspaceSuffix_ = activeEditor_.empty() ? "" : "/" + activeEditor_;
    if (activeEditor_ == "MaterialEditor") {
        workspaceSuffix_ += "/" + workspaceIds_.at(activeMaterial_);
    } else if (activeEditor_ == "AnimationStudio") {
        workspaceSuffix_ += "/" + animationStudio_.reference;
    } else if (activeEditor_ == "Prefab") {
        workspaceSuffix_ += "/" + workspaceIds_[currentWorld_];
    }
    // パネルの開閉状態はレイアウトと同じキーで分ける。初回はSceneの設定を引き継ぐ。
    if (previousSuffix != workspaceSuffix_) {
        for (auto& entry : panels_.Entries()) {
            if (entry.id == "ContentBrowser" || entry.id == "OutputLog" || entry.id == "Terminal") {
                auto& saved = settings_.user.panels;
                saved[entry.id + previousSuffix] = entry.isOpen;
                const auto it = saved.find(entry.id + workspaceSuffix_);
                // Enhanced Inputは初回の編集面を広く確保する。補助パネルの開閉は個別に保存する。
                entry.isOpen = it == saved.end() ? activeEditor_ != "InputConfiguration" && saved[entry.id] : it->second;
            }
        }
    }
}

void EditorWorkspace::Draw(const InputFrame* editorInput) {
    if(!initialized_) return;
    SynchronizeDocument();
    std::string activeLevel;
    auto* document = session_.GetLevelDocument();
    if(document && document->GetFilePath()) {
        std::error_code error; activeLevel = AssetCatalog::Utf8(std::filesystem::weakly_canonical(*document->GetFilePath(), error));
    }
    menu_.Draw(text_, commands_, panels_, recent_, [this](const auto& path) { OpenLevel(std::filesystem::path{ConvertString(path)}); },
        [this] {
            std::vector<std::string> levels;
            for(const auto& entry : *levels_->Snapshot(levels_->Root()))
                if(!entry.directory && (entry.path.extension() == ".json" || entry.path.extension() == ".level")) levels.push_back(AssetCatalog::Utf8(entry.path));
            return levels;
        }, activeLevel);
    if(runtimeEpoch_ != session_.PlayEpoch()) {
        runtimeProperties_.ClearRuntimeChanges();
        runtimeEpoch_ = session_.PlayEpoch();
    }
    if(session_.IsPlaying()) {
        runtimeProperties_.BindRuntime(session_.GetPlayLevel(), properties_, !confirmPlayStop_ &&
            !session_.IsCSharpSuspended() && session_.NativePatchStatus() != NativePatchState::Prepared &&
            session_.NativePatchStatus() != NativePatchState::StateRestoreError);
    }
    if(!session_.IsPlaying() && !runtimeProperties_.RuntimeChanges().empty() && !confirmPlayStop_) {
        RequestPlayStop();
    }
    DrawWorkspaceBar();
    DrawEditorToolbar(text_, commands_, activeLevel.empty() ? text_.Text("file.untitled") : activeLevel,
        documents_.IsDirty(), session_.IsPlaying(), session_.IsPaused(), toolbar_);

    // ドラッグの途中はメモリ上の位置だけを更新し、操作が終わってから設定を書き込む。
    // 変更番号で判定するため、操作していないフレームではディスクへアクセスしない。
    if(toolbarLayoutRevision_ != toolbar_.LayoutRevision() && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        settings_.user.toolbarOffsets = toolbar_.GetOffsets();
        settings_.user.toolbarPlacements = toolbar_.GetPlacements();
        if(!settings_.SaveUser()) {
            notifications_.Push(text_.Text("settings.saveFailed"), true);
        }
        toolbarLayoutRevision_ = toolbar_.LayoutRevision();
    }
    layout_.Draw(activeEditor_, workspaceSuffix_);
    const EditorContext context{
        session_,        session_.Selection(), properties_,   types_,         drawers_,          text_,
        commands_,       sceneEdits_,          &assetEditor_, sources_.get(), &collisionLayers_, assets_.get(),
        &curveDocument_, contentBrowser_.get(), &SourceCreation(), {}, editorInput, &viewport_,
        session_.IsPlaying() ? &runtimeProperties_ : nullptr};
    // Panelを閉じた後にProject履歴へUndoを送り続けないよう、実際のfocusを毎frame確認する。
    collisionLayers_.focused = false;
    viewport_.SetCameraPreviewVisible(false);
    animationStudio_.focused = false;
    animationStudio_.previewImageVisible = false;
    if (contentBrowser_) {
        contentBrowser_->materialPreviewRequest.clear();
    }
    curveDocument_.focused = false;
    renderGraph_.capturesKeyboard = false;
    if (contentBrowser_) {
        contentBrowser_->UpdateSourceTypes(types_, sources_->Root());
        contentBrowser_->Poll();
    }
    // 非表示のDockタブも読み取り、出力パイプが一杯になってシェルが停止するのを防ぐ。
    TerminalPanel* terminal = nullptr;
    for (const auto& entry : panels_.Entries()) {
        if (entry.Id() == "Terminal" && entry.panel) {
            terminal = static_cast<TerminalPanel*>(entry.panel.get());
            terminal->Tick();
        }
        if (entry.Id() == "GitChanges" && entry.panel) {
            static_cast<GitChangesPanel*>(entry.panel.get())->Tick();
        }
    }
    panels_.Draw(context, session_.IsPlaying() || session_.HasAnimationPreview(), activeEditor_, workspaceSuffix_);
    DrawRuntimeChanges(context);
    if(pendingInputAsset_) {
        for(auto& entry : panels_.Entries()) {
            if(entry.Id() == "InputConfiguration" && entry.panel) {
                Report(static_cast<InputConfigurationPanel*>(entry.panel.get())->RequestOpen(*pendingInputAsset_));
                pendingInputAsset_.reset();
                break;
            }
        }
    }
    if(pendingCurve_) {
        for(auto& entry : panels_.Entries()) {
            if(entry.Id() == "CurveEditor" && entry.panel) {
                static_cast<CurveEditorPanel*>(entry.panel.get())->RequestOpen(*pendingCurve_);
                pendingCurve_.reset();
                break;
            }
        }
    }
    if(curveExitRequested_) {
        ImGui::OpenPopup("Curveを保存して終了");
    }
    if(ImGui::BeginPopupModal("Curveを保存して終了", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Curveに未保存の変更があります。");
        bool proceed = false;
        if(ImGui::Button("保存")) {
            auto saved = curveDocument_.Save(curveDocument_.Reference());
            Report(saved);
            proceed = saved.has_value();
        }
        ImGui::SameLine();
        if(ImGui::Button("破棄")) {
            proceed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル")) {
            curveExitRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        if(proceed) {
            curveExitRequested_ = false;
            curveExitApproved_ = true;
            ImGui::CloseCurrentPopup();
            RequestExit();
        }
        ImGui::EndPopup();
    }
    if(rigExitRequested_) {
        ImGui::OpenPopup("Rig/Layerを保存して終了");
    }
    if(ImGui::BeginPopupModal("Rig/Layerを保存して終了", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Rig/Layerに未保存の変更があります。");
        bool proceed = false;
        if(ImGui::Button("保存")) {
            const auto saved = rigDocument_.Save(rigDocument_.Reference());
            Report(saved);
            proceed = saved.has_value();
        }
        ImGui::SameLine();
        if(ImGui::Button("破棄")) {
            proceed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル")) {
            rigExitRequested_ = false;
            curveExitApproved_ = false;
            ImGui::CloseCurrentPopup();
        }
        if(proceed) {
            rigExitRequested_ = false;
            rigExitApproved_ = true;
            ImGui::CloseCurrentPopup();
            RequestExit();
        }
        ImGui::EndPopup();
    }
    auto& studioDocument = animationStudio_;
    if(studioDocument.exitRequested) {
        if(studioDocument.HasUnsaved() && !ImGui::IsPopupOpen("未保存のアニメーション")) {
            ImGui::OpenPopup("未保存のアニメーション");
        } else if(!studioDocument.HasUnsaved()) {
            studioDocument.exitRequested = false;
            studioDocument.exitReady = true;
        }
    }
    // Studioのドッキング状態に依存せず、メイン画面で終了確認を操作できるようにする。
    if(ImGui::IsPopupOpen("未保存のアニメーション")) {
        ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, {0.5f, 0.5f});
    }
    if(ImGui::BeginPopupModal("未保存のアニメーション", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("編集中のすべてのアニメーションを保存しますか？");
        bool proceed = false;
        if(ImGui::Button("すべて保存して終了")) {
            const auto result = studioDocument.SaveAll();
            studioDocument.Report(result);
            proceed = result.has_value();
        }
        ImGui::SameLine();
        if(ImGui::Button("破棄して終了")) {
            studioDocument.DiscardOnExit();
            proceed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("キャンセル")) {
            studioDocument.exitRequested = false;
            ImGui::CloseCurrentPopup();
        }
        if(proceed) {
            studioDocument.StopPreview(session_);
            studioDocument.exitRequested = false;
            studioDocument.exitReady = true;
            ImGui::CloseCurrentPopup();
        } else if(studioDocument.error) {
            ImGui::TextWrapped("%s", studioDocument.status.c_str());
        }
        ImGui::EndPopup();
    }
    if(animationStudio_.exitReady) {
        animationStudio_.exitReady = false;
        RequestExit();
    }
    curveDocument_.RefreshLocation();
    rigDocument_.RefreshLocation();
    if(rigSavedRevision_ != rigDocument_.SavedRevision()) {
        // 保存したLayer/profileを次の評価から使う。EditorだけのdraftをRuntimeへ直結しない。
        if(auto* level = session_.GetLevel()) {
            level->Animations().Invalidate();
        }
        if(auto* preview = session_.GetPreviewLevel(); preview && preview != session_.GetLevel()) {
            preview->Animations().Invalidate();
        }
        rigSavedRevision_ = rigDocument_.SavedRevision();
    }
    animationStudio_.RefreshLocation();
    if((session_.HasAnimationPreview() || session_.IsPlaying()) && (curveDocument_.HasSavedFile() || curveDocument_.IsDirty())) {
        if(auto* level = session_.GetPreviewLevel()) {
            // previewの作り直し・接続し直し後も現在draftを再公開する。
            // CurveAssets側で同一内容のsnapshot再作成を省略する。
            Report(level->Animations().Curves().Override(curveDocument_.AssetReference(), curveDocument_.Value()));
        }
    }
    if(auto* studio = animationStudio_.PreviewLevel(); studio && (curveDocument_.HasSavedFile() || curveDocument_.IsDirty())) {
        Report(studio->Animations().Curves().Override(curveDocument_.AssetReference(), curveDocument_.Value()));
    }
    const bool studioOpen = activeEditor_ == "AnimationStudio" && std::ranges::any_of(panels_.Entries(), [](const auto& entry) {
        return entry.Id() == "AnimationStudio" && entry.isOpen;
    });
    if(animationStudio_.preview && componentPreview_) {
        session_.EndAnimationPreview();
        componentPreview_ = false;
    }
    if(componentPreview_ && session_.HasAnimationPreview() && !session_.IsPlaying()) {
        Report(session_.GetPreviewLevel()->Update(ImGui::GetIO().DeltaTime));
    } else if(session_.IsPlaying()) {
        animationStudio_.StopPreview(session_);
    } else if (studioOpen) {
        // 非表示中は時刻とPreview Levelを維持し、更新も描画要求も発行しない。
        animationStudio_.Report(animationStudio_.Preview(session_, ImGui::GetIO().DeltaTime));
    }
    viewportTools_.CompleteInteraction();
    if(previousSelection_ != session_.GetSelection()) { properties_.Commit(); previousSelection_ = session_.GetSelection(); }
    if(!ImGui::IsAnyItemActive() && !viewportTools_.IsManipulating()) properties_.Commit();
    if(ImGui::IsKeyPressed(ImGuiKey_Escape) && ImGui::IsAnyItemActive()) properties_.Cancel();
    if(pendingPrefab_) {
        auto path = std::move(*pendingPrefab_);
        pendingPrefab_.reset();
        SwitchWorld(WorkspaceFile(path));
    }
    DrawUnsavedDialog(); DrawFileDialog(); SynchronizeDocument(); ReportDocumentError();
    const auto& io = ImGui::GetIO();
    if((!terminal || !terminal->CapturesKeyboard()) && !io.WantTextInput && !ImGui::IsAnyItemActive() && !viewportTools_.IsManipulating() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
        commands_.Dispatch(io.KeyCtrl, io.KeyShift, io.KeyAlt, [this](int key) {
            return ((!renderGraph_.capturesKeyboard && !animationStudio_.focused && !curveDocument_.focused && !rigDocument_.focused && !UI::IsMaterialEditorFocused()) || key==ImGuiKey_F5) && ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false);
        });
    if(showAbout_) { ImGui::OpenPopup("###About"); showAbout_ = false; }
    if(ImGui::BeginPopupModal(text_.Label("help.about", "About").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(text_.Text("about.body").c_str());
        if(ImGui::Button(text_.Label("close", "close").c_str())) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    DrawEditorNotifications(notifications_);
}
void EditorWorkspace::Shutdown() {
    if(!initialized_) return;
    properties_.Commit();
    for (const auto& entry : panels_.Entries()) {
        const bool common = entry.id == "ContentBrowser" || entry.id == "OutputLog" || entry.id == "Terminal";
        settings_.user.panels[entry.id + (common ? workspaceSuffix_ : "")] = entry.isOpen;
    }

    // 編集中に終了した場合も、最後に表示したオフセットを保存対象へ反映する。
    settings_.user.toolbarOffsets = toolbar_.GetOffsets();
    settings_.user.toolbarPlacements = toolbar_.GetPlacements();
    if(!settings_.SaveUser()) NEXUS_LOG_WARNING("Editor", "Failed to save user settings.");
    layout_.Save(settings_.user.autoSaveLayout);

    // 借用先のサービスを切断する前に、ツールバーの描画コールバックを解除する。
    reloadPoller_ = {}; framePollers_.clear(); toolbar_.Clear(); commands_.Clear();
    panels_.Clear();
    sourceCreation_.reset();
    contentBrowser_.reset();
    viewport_.Detach();
    properties_.Reset(nullptr);
    if(logSink_) { Logger::Get().RemoveSink(logSink_); logSink_ = nullptr; }
    initialized_ = false;
}
}
