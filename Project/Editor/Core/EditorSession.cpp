#include "EditorSession.h"
#include "Runtime/Level/Prefab.h"
#include "Runtime/Scene/Components/PrefabInstanceComponent.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/Components/TransformComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Graphics/Grid/GridSettings.h"

/** \brief CLR非依存のMetadataを検証してからPlay設定へ接続する。失敗時は旧Catalogを維持する */
bool NexusEngine::EditorSession::SetCSharpRuntime(CSharpRuntimeSettings settings) {
    std::shared_ptr<const ManagedScriptMetadata> metadata;
    if(!settings.gameAssembly.empty()) {
        auto file = settings.gameAssembly; file.replace_extension(".metadata.json");
        auto loaded = ManagedScriptMetadata::Load(file);
        if(!loaded) {
            NEXUS_LOG_ERROR("Editor", "Managed metadata: " + loaded.error().GetMessageText() + " Rebuild GameScripts before opening the Editor.");
            return false;
        }
        metadata = std::move(*loaded);
    }
    // Runtimeが設定を受け入れた場合だけCatalogを置換し、失敗時は現在の編集状態を保つ。
    if(!playRuntime_.SetCSharpRuntime(std::move(settings))) return false;
    managedMetadata_ = std::move(metadata); return true;
}

bool NexusEngine::EditorSession::SetCameraPreview(PersistentId id) {
	auto* level = GetLevel();
	auto entity = level ? level->FindEntity(id) : Entity{};
	if(!entity.GetComponent<CameraComponent>() || !entity.GetComponent<TransformComponent>()) return false;
	previewCamera_ = id;
	return true;
}

NexusEngine::Result<NexusEngine::RenderCamera> NexusEngine::EditorSession::ResolveCameraPreview(float aspect) {
	auto* level = GetPreviewLevel();
	auto entity = level ? level->FindEntity(previewCamera_) : Entity{};
	const auto* camera = entity.GetComponent<CameraComponent>();
	const auto* transform = entity.GetComponent<TransformComponent>();
	if(!camera || !transform) {
		// 対象が削除された場合は解除し、別のカメラへ自動的に切り替えない。
		ClearCameraPreview();
		return std::unexpected(Error(ErrorCategory::Scene, 20, "Preview camera is no longer available."));
	}
	if(!std::isfinite(aspect) || aspect <= 0 || !std::isfinite(camera->verticalFieldOfViewRadians) ||
		camera->verticalFieldOfViewRadians <= 0 || camera->verticalFieldOfViewRadians >= 3.14159265f ||
		!std::isfinite(camera->nearClip) || !std::isfinite(camera->farClip) ||
		camera->nearClip <= 0 || camera->farClip <= camera->nearClip)
		return std::unexpected(Error(ErrorCategory::Scene, 21, "Preview camera projection settings are invalid."));
	const auto view = TryInverse(transform->worldMatrix);
	if(!view) return std::unexpected(Error(ErrorCategory::Scene, 22, "Preview camera transform is not invertible."));
	const auto projection = MakePerspectiveFovMatrix(camera->verticalFieldOfViewRadians, aspect, camera->nearClip, camera->farClip);
	const auto local = entity.GetId();
	return RenderCamera{{(static_cast<uint64_t>(local.generation) << 32) | local.index}, *view, projection, Multiply(*view, projection)};
}

bool NexusEngine::EditorSession::SetStaticLighting(PersistentId id, bool enabled) {
	auto* level=GetLevel();
	if(!level) return false;
	auto entity=level->FindEntity(id);
	auto* primitive=entity.GetComponent<PrimitiveRenderComponent>();
	if(!primitive) return false;
	primitive->staticLighting=enabled;
	dirty_=true;
	return true;
}


NexusEngine::Result<void> NexusEngine::EditorSession::SetCollisionConfiguration(const std::filesystem::path& file) {
    if(IsPlaying()) {
        return std::unexpected(Error(ErrorCategory::Resource, 274, "Stop Play before editing collision settings."));
    }
    if(GetLevel()) {
        auto configured = GetLevel()->SetCollisionConfiguration(file);
        if(!configured) {
            return configured;
        }
    }
    collisionConfiguration_ = file;
    return {};
}
void NexusEngine::EditorSession::SetMaterialContentRoots(std::filesystem::path project, std::filesystem::path engine) {
    materialContentRoot_ = std::move(project);
    engineMaterialContentRoot_ = std::move(engine);
    if (GetLevel()) {
        GetLevel()->SetMaterialContentRoots(materialContentRoot_, engineMaterialContentRoot_);
    }
}

NexusEngine::Result<void> NexusEngine::EditorSession::SetInputConfiguration(const std::filesystem::path& file, const std::filesystem::path& assets) {
    if(IsPlaying()) {
        return std::unexpected(Error(ErrorCategory::Resource, 280, "Stop Play before changing Input configuration."));
    }
    if(GetLevel()) {
        auto configured = GetLevel()->SetInputConfiguration(file, assets);
        if(!configured) {
            return configured;
        }
    }
    inputConfiguration_ = file;
    inputAssetRoot_ = assets;
    return {};
}
NexusEngine::Result<void> NexusEngine::EditorSession::Create() {
	auto document = std::make_unique<LevelDocument>(reflection_);
	auto result = document->Create("EditorLevel");
	if(!result) return result;
    if(!document->GetLevel()->SetPhysicsModelSource(physicsModels_)) return std::unexpected(Error(ErrorCategory::Resource,260,"Cannot configure document collision assets."));
    if(!resourceRoot_.empty()) { auto resources=document->GetLevel()->SetResourceRoot(resourceRoot_); if(!resources) return resources; }
    if(!inputConfiguration_.empty()) {
        auto configured = document->GetLevel()->SetInputConfiguration(inputConfiguration_, inputAssetRoot_);
        if(!configured) {
            return configured;
        }
    }
    if(!collisionConfiguration_.empty()) {
        auto configured = document->GetLevel()->SetCollisionConfiguration(collisionConfiguration_);
        if(!configured) {
            return configured;
        }
    }
	Close();
	levelDocument_ = std::move(document);
    GetLevel()->SetMaterialContentRoots(materialContentRoot_, engineMaterialContentRoot_);
	return {};
}

NexusEngine::SceneViewRestrictions& NexusEngine::EditorSession::ViewportRestrictions() {
    auto* level = GetLevel();
    viewportRestrictions_.Synchronize(level ? level->GetScene() : nullptr, Generation());
    return viewportRestrictions_;
}
NexusEngine::SceneViewRestrictionState NexusEngine::EditorSession::ViewportRestriction(EntityId id) {
    if (IsPlaying() || HasAnimationPreview()) {
        return {};
    }
    return ViewportRestrictions().Effective(id);
}
bool NexusEngine::EditorSession::CanManipulateViewportSelection() {
    if (IsPlaying() || HasAnimationPreview()) {
        return false;
    }
    auto& restrictions = ViewportRestrictions();
    if (restrictions.Empty()) {
        return true;
    }
    auto* level = GetLevel();
    if (!level) {
        return false;
    }
    // 複数選択の一部だけを黙って移動せず、制限を含む場合は操作全体を抑止する。
    for (auto id : Selection().All()) {
        if (restrictions.Effective(level->FindEntity(id).GetId()).BlocksPicking()) {
            return false;
        }
    }
    return true;
}
void NexusEngine::EditorSession::FilterEditorViewport(RenderScene& frame, std::vector<uint8_t>* sources) {
    if (!IsPlaying() && !HasAnimationPreview()) {
        auto& restrictions = ViewportRestrictions();
        restrictions.Prune();
        restrictions.Filter(frame, sources);
    }
}

void NexusEngine::EditorSession::Close() noexcept {
    viewportRestrictions_.Synchronize(nullptr, Generation());
    EndAnimationPreview();
	StopPlay();
	selection_.Clear();
	ClearCameraPreview(); diagnostics_.Clear();
	++generation_;
	dirty_	  = false;
	levelDocument_.reset();
}

bool NexusEngine::EditorSession::IsEditingPrefab() const {
    const auto path = levelDocument_ ? levelDocument_->GetFilePath() : std::nullopt;
    return path && path->extension() == ".nxprefab";
}

bool NexusEngine::EditorSession::StartPlay() {
    if(IsEditingPrefab()) {
        return false;
    }
    EndAnimationPreview();
	playError_.reset();
	if(IsPlaying() || !GetLevel() || !GetLevel()->GetScene()) return false;
    ++playEpoch_;
	auto scene = GetLevel()->GetScene()->Clone();
	if(!scene) return false;
	auto level = std::make_unique<Level>(GetLevel()->GetName(), reflection_);
    level->SetMaterialContentRoots(materialContentRoot_, engineMaterialContentRoot_);
    if(!level->SetPhysicsModelSource(GetLevel()->PhysicsModels())) return false;
    if(!GetLevel()->ResourceRoot().empty()) {
        auto resources=level->SetResourceRoot(GetLevel()->ResourceRoot());
        if(!resources) { playError_=resources.error(); return false; }
    }
    level->Animations().SetRoot(GetLevel()->Animations().Root());
	level->Lighting() = GetLevel()->Lighting();
    if(!level->SetCollisionLayers(GetLevel()->CollisionLayers())) {
        return false;
    }
    if(!inputConfiguration_.empty()) {
        auto configured = level->SetInputConfiguration(inputConfiguration_, inputAssetRoot_);
        if(!configured) {
            playError_ = configured.error();
            return false;
        }
    }
    if(!collisionConfiguration_.empty()) {
        auto configured = level->SetCollisionConfiguration(collisionConfiguration_);
        if(!configured) {
            playError_ = configured.error();
            return false;
        }
    }
	level->ExchangeScene(std::move(scene));
	auto result = playRuntime_.Start(std::move(level));
	if(!result) { playError_ = std::move(result.error()); return false; }
	return true;
}
NexusEngine::Result<void> NexusEngine::EditorSession::ReloadCSharp(const std::filesystem::path& assembly) {
    auto file = assembly; file.replace_extension(".metadata.json");
    auto metadata = ManagedScriptMetadata::Load(file); if(!metadata) return std::unexpected(metadata.error());
    auto result = playRuntime_.ReloadCSharp(assembly);
    if(result) managedMetadata_ = std::move(*metadata);
    return result;
}

NexusEngine::Result<void> NexusEngine::EditorSession::BeginAnimationPreview() {
    if(IsPlaying() || !GetLevel()) {
        return std::unexpected(Error(ErrorCategory::Scene, 392, "Animation preview requires an editing Level."));
    }
    auto scene = GetLevel()->GetScene()->Clone();
    if(!scene) {
        return std::unexpected(Error(ErrorCategory::Scene, 392, "Cannot clone the preview scene."));
    }
    auto preview = std::make_unique<Level>("Animation Preview", reflection_);
    auto root = preview->SetResourceRoot(GetLevel()->ResourceRoot().empty() ? std::filesystem::current_path() : GetLevel()->ResourceRoot());
    if(!root) {
        return root;
    }
    preview->Animations().SetRoot(GetLevel()->Animations().Root());
    preview->SetMaterialContentRoots(materialContentRoot_, engineMaterialContentRoot_);
    preview->ExchangeScene(std::move(scene));
    animationPreview_ = std::move(preview);
    return {};
}
NexusEngine::Result<std::unique_ptr<NexusEngine::Level>> NexusEngine::EditorSession::CreateInstancePreview(
    const std::filesystem::path& assets) const {
    auto level = std::make_unique<Level>("Instance Preview", reflection_);
    if(auto loaded = level->LoadEmpty(); !loaded) {
        return std::unexpected(loaded.error());
    }
    level->Animations().SetRoot(assets);
    level->SetMaterialContentRoots(assets, engineMaterialContentRoot_);
    return level;
}
void NexusEngine::EditorSession::EndAnimationPreview() noexcept {
    animationPreview_.reset();
}
bool NexusEngine::EditorSession::HasAnimationPreview() const noexcept {
    return animationPreview_ != nullptr;
}
NexusEngine::Result<void> NexusEngine::EditorSession::UpdatePreview(float deltaTime) {
	if(IsPlaying()) return playRuntime_.Update(deltaTime);
	if(!std::isfinite(deltaTime) || deltaTime < 0)
		return std::unexpected(Error(ErrorCategory::Framework, 43, "Preview delta time must be finite and non-negative."));
    if(GetLevel()) {
        GetLevel()->Animations().SetEnabled(false);
    }
	return GetPreviewLevel() ? GetPreviewLevel()->Update(0.0f) : Result<void>{};
}

NexusEngine::Result<void> NexusEngine::EditorSession::Open(const std::filesystem::path& path) {
	auto document = std::make_unique<LevelDocument>(reflection_);
    auto assets = inputAssetRoot_;
    if (assets.empty() && !resourceRoot_.empty()) {
        assets = resourceRoot_ / "Assets";
    }
	auto result = document->Open(path, assets);
	if(!result) return result;
    if(!document->GetLevel()->SetPhysicsModelSource(physicsModels_)) return std::unexpected(Error(ErrorCategory::Resource,260,"Cannot configure document collision assets."));
    if(!resourceRoot_.empty()) { auto resources=document->GetLevel()->SetResourceRoot(resourceRoot_); if(!resources) return resources; }
    if(!inputConfiguration_.empty()) {
        auto configured = document->GetLevel()->SetInputConfiguration(inputConfiguration_, inputAssetRoot_);
        if(!configured) {
            return configured;
        }
    }
    if(!collisionConfiguration_.empty()) {
        auto configured = document->GetLevel()->SetCollisionConfiguration(collisionConfiguration_);
        if(!configured) {
            return configured;
        }
    }
    bool prefabUpdated = false;
    if (!assets.empty() && path.extension() != ".nxprefab") {
        auto& level = *document->GetLevel();
        std::vector<PersistentId> instances;
        level.GetScene()->ForEach<PrefabInstanceComponent, PersistentIdComponent>(
            [&](Entity, const PrefabInstanceComponent& link, const PersistentIdComponent& id) {
                if (link.instance == id.value) {
                    instances.push_back(id.value);
                }
            });
        for (const auto id : instances) {
            // 個別の競合や欠落アセットがあっても、保存済みシーンは開けるようにする。
            bool changed = false;
            const auto updated = PrefabSerializer::UpdateInstance(assets, level, level.FindEntity(id),
                PrefabSerializer::Update::Refresh, &changed);
            if (!updated) {
                NEXUS_LOG_WARNING("Prefab", updated.error().GetMessageText());
            }
            prefabUpdated = prefabUpdated || changed;
        }
    }
	Close();
	levelDocument_ = std::move(document);
    GetLevel()->SetMaterialContentRoots(materialContentRoot_, engineMaterialContentRoot_);
    dirty_ = prefabUpdated;
	return {};
}

void NexusEngine::EditorSession::Select(PersistentId id) {
	auto* level = GetLevel();
	selection_.Select(level && level->FindEntity(id).IsAlive() ? id : PersistentId{});
}

NexusEngine::Result<void> NexusEngine::EditorSession::RefreshScriptProperties() {
    return playRuntime_.RefreshScriptProperties();
}

NexusEngine::Entity NexusEngine::EditorSession::GetSelectedEntity() {
	auto* level = GetLevel();
	return level ? level->FindEntity(selection_.Primary()) : Entity{};
}

bool NexusEngine::EditorSession::SetTransform(PersistentId id, Vector3 translation, Quaternion rotation, Vector3 scale) {
	const auto finite = [](Vector3 value) {
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	};
	const float lengthSquared = rotation.x * rotation.x + rotation.y * rotation.y + rotation.z * rotation.z + rotation.w * rotation.w;
	if(!finite(translation) || !finite(scale) || !std::isfinite(lengthSquared) || lengthSquared < 1.0e-12f) return false;
	auto* level = GetLevel();
	if(level == nullptr) return false;
	auto  entity	= level->FindEntity(id);
	auto* transform = entity.GetComponent<TransformComponent>();
	if(transform == nullptr) return false;
	const float inverseLength = 1.0f / std::sqrt(lengthSquared);
	rotation.x *= inverseLength;
	rotation.y *= inverseLength;
	rotation.z *= inverseLength;
	rotation.w *= inverseLength;
	transform->translation = translation;
	transform->rotation	   = rotation;
	transform->scale	   = scale;
	dirty_				   = true;
	return true;
}
NexusEngine::GridSettings NexusEngine::MakeEditorPreviewFloor(bool showLines) noexcept {
    GridSettings settings;
    settings.enabled = true;
    settings.fadeDistance = 100.0f;
    settings.color = {.30f, .34f, .39f, .75f};
    settings.previewFloor = true;
    settings.showFloorLines = showLines;
    return settings;
}
