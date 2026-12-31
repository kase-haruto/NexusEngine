#include "EditorWorkspace.h"
#include "Editor/Services/EditorPluginService.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/imgui_internal.h"

namespace NexusEngine {
ReflectionValue EditorWorkspace::CaptureForReinstancing() {
    auto viewport = viewportTools_.CaptureForReinstancing();
    properties_.Commit();
    ReflectionValue::Object panels;
    for(const auto& entry : panels_.Entries()) panels.emplace(entry.id, CaptureReflection(entry.isOpen));
    size_t iniSize = 0;
    const char* ini = ImGui::GetCurrentContext() ? ImGui::SaveIniSettingsToMemory(&iniSize) : "";

    // 描画コールバックは持ち越さず、セクションIDに対応するオフセット値だけを保存する。
    ReflectionValue::Object toolbarOffsets;
    ReflectionValue::Object toolbarPlacements;
    for(const auto& [id,placement] : toolbar_.GetPlacements()) toolbarPlacements.emplace(id,CaptureReflection(placement));
    for(const auto& [id, offset] : toolbar_.GetOffsets()) {
        toolbarOffsets.emplace(id, CaptureReflection(offset));
    }
    return ReflectionValue(ReflectionValue::Object{
        {"renderGraph", CaptureReflection(renderGraph_.Serialize())},
        {"graphAutoApply", CaptureReflection(renderGraph_.autoApply)},
        {"toolbarOffsets", ReflectionValue(std::move(toolbarOffsets))},
        {"toolbarPlacements", ReflectionValue(std::move(toolbarPlacements))},
        {"playInSeparateWindow", CaptureReflection(playMode_ == PlayMode::SeparateWindow)},
        {"dirty", CaptureReflection(documents_.IsDirty())}, {"panels", ReflectionValue(std::move(panels))},
        {"viewport", std::move(viewport)}, {"dpi", CaptureReflection(dpiScale_)},
        {"layout", CaptureReflection(std::string(ini, iniSize))},
        {"language", CaptureReflection(settings_.user.language)}, {"theme", CaptureReflection(settings_.user.theme)},
        {"fontSize", CaptureReflection(settings_.user.fontSize)}, {"uiScale", CaptureReflection(settings_.user.uiScale)},
        {"autoSaveLayout", CaptureReflection(settings_.user.autoSaveLayout)},
        {"workspace", CaptureReflection(settings_.user.workspace)}, {"recentLevels", CaptureReflection(recent_)},
        {"rayQualityPreset", CaptureReflection(settings_.editor.rayQualityPreset.Encode())},
        {"giMode", CaptureReflection(settings_.editor.giMode)}, {"grid", CaptureReflection(settings_.editor.grid)},
        {"gizmo", CaptureReflection(settings_.editor.gizmo)}, {"viewportOpen", CaptureReflection(settings_.editor.viewport)},
        {"tripleBuffering", CaptureReflection(settings_.editor.tripleBuffering)},
        {"displayVSync", CaptureReflection(settings_.editor.displayVSync)},
        {"experimentalShadowDrawConstantVaReuse", CaptureReflection(settings_.editor.experimentalShadowDrawConstantVaReuse)},
        {"experimentalMeshletBindingReuse", CaptureReflection(settings_.editor.experimentalMeshletBindingReuse)},
        {"experimentalRetainedRenderPreparation", CaptureReflection(settings_.editor.experimentalRetainedRenderPreparation)}});
}
void EditorWorkspace::ReleaseForReinstancing() noexcept {
    // ここでは設定ファイルを保存せず、破棄前に非所有参照と操作履歴を切断する。
    // Toolbarのコールバックは旧コードの関数を参照するため、再登録できるよう破棄する。
    if (editorPlugins_) {
        editorPlugins_->Shutdown();
        editorPlugins_.reset();
    }
    reloadPoller_ = {}; framePollers_.clear(); toolbar_.Clear(); commands_.Clear();
    panels_.Clear();
    // Source作成のcallbackも旧Project job/codeを借用するため、Panel破棄後に切断する。
    sourceCreation_.reset();
    // Workerが旧コードを実行し終わってからmoduleを解放する。
    contentBrowser_.reset();
    viewport_.Detach();
    properties_.Reset(nullptr);
    if(ImGui::GetCurrentContext()) ImGui::ClearActiveID();
}
void EditorWorkspace::RestoreAfterReinstancing(const ReflectionValue& snapshot) {
    // 古いコードで取得したスナップショットには配置情報がないため、存在する場合だけ復元する。
    const auto& fields = std::get<ReflectionValue::Object>(snapshot.data);
    if(auto found=fields.find("renderGraph"); found!=fields.end()) {
        std::string graph; RestoreReflection(found->second,graph);
        auto restored=renderGraph_.Deserialize(graph); renderGraph_.Applied(restored);
    }
    if(auto found=fields.find("graphAutoApply"); found!=fields.end()) RestoreReflection(found->second,renderGraph_.autoApply);
    if(auto found = fields.find("playInSeparateWindow"); found != fields.end()) {
        bool separate = false; RestoreReflection(found->second,separate);
        playMode_ = separate ? PlayMode::SeparateWindow : PlayMode::Editor;
    }
    if(auto found = fields.find("toolbarOffsets"); found != fields.end()) {
        ToolbarOffsets offsets;
        const auto& values = std::get<ReflectionValue::Object>(found->second.data);
        for(const auto& [id, value] : values) {
            ToolbarOffset offset{};
            RestoreReflection(value, offset);
            offsets.emplace(id, offset);
        }
        toolbar_.SetOffsets(offsets);
        settings_.user.toolbarOffsets = toolbar_.GetOffsets();
        toolbarLayoutRevision_ = toolbar_.LayoutRevision();
    }
    bool dirty = false; RestoreReflection(snapshot.At("dirty"), dirty);
    if(auto found = fields.find("toolbarPlacements"); found != fields.end()) {
        ToolbarPlacements placements;
        for(const auto& [id,value] : std::get<ReflectionValue::Object>(found->second.data)) {
            ToolbarPlacement placement{}; RestoreReflection(value,placement); placements.emplace(id,placement);
        }
        toolbar_.SetPlacements(placements); settings_.user.toolbarPlacements = toolbar_.GetPlacements();
        toolbarLayoutRevision_ = toolbar_.LayoutRevision();
    }
    if(dirty) session_.MarkDirty();
    const auto& panels = std::get<ReflectionValue::Object>(snapshot.At("panels").data);
    for(auto& entry : panels_.Entries()) {
        if(auto found = panels.find(entry.id); found != panels.end()) RestoreReflection(found->second, entry.isOpen);
    }
    RestoreReflection(snapshot.At("dpi"), dpiScale_);
    RestoreReflection(snapshot.At("language"), settings_.user.language);
    RestoreReflection(snapshot.At("theme"), settings_.user.theme);
    RestoreReflection(snapshot.At("fontSize"), settings_.user.fontSize);
    RestoreReflection(snapshot.At("uiScale"), settings_.user.uiScale);
    RestoreReflection(snapshot.At("autoSaveLayout"), settings_.user.autoSaveLayout);
    RestoreReflection(snapshot.At("workspace"), settings_.user.workspace);
    RestoreReflection(snapshot.At("recentLevels"), recent_); settings_.user.recentLevels = recent_;
    RestoreReflection(snapshot.At("giMode"), settings_.editor.giMode);
    if(const auto found = fields.find("rayQualityPreset"); found != fields.end()) {
        std::string value;
        RestoreReflection(found->second, value);
        settings_.editor.rayQualityPreset = EditorRayQuality::Decode(value);
    }
    RestoreReflection(snapshot.At("grid"), settings_.editor.grid);
    RestoreReflection(snapshot.At("gizmo"), settings_.editor.gizmo);
    RestoreReflection(snapshot.At("viewportOpen"), settings_.editor.viewport);
    if (const auto found = fields.find("tripleBuffering"); found != fields.end()) {
        RestoreReflection(found->second, settings_.editor.tripleBuffering);
    }
    if (const auto found = fields.find("displayVSync"); found != fields.end()) {
        RestoreReflection(found->second, settings_.editor.displayVSync);
    }
    if(auto found = fields.find("experimentalShadowDrawConstantVaReuse"); found != fields.end())
        RestoreReflection(found->second, settings_.editor.experimentalShadowDrawConstantVaReuse);
    if(auto found = fields.find("experimentalMeshletBindingReuse"); found != fields.end())
        RestoreReflection(found->second, settings_.editor.experimentalMeshletBindingReuse);
    if(auto found = fields.find("experimentalRetainedRenderPreparation"); found != fields.end())
        RestoreReflection(found->second, settings_.editor.experimentalRetainedRenderPreparation);
    text_.SetLanguage(settings_.user.language); settingsChanged_ = true;
    viewportTools_.RestoreAfterReinstancing(snapshot.At("viewport"));
    if(ImGui::GetCurrentContext()) {
        const auto& ini = std::get<std::string>(snapshot.At("layout").data);
        ImGui::LoadIniSettingsFromMemory(ini.data(), ini.size());
    }
}
}
