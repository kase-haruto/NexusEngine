#include "RenderSceneExtractor.h"
#include <algorithm>
#include <atomic>

// c++
#include <cmath>
#include <optional>
#include <utility>

// engine
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Runtime/Scene/Components/CameraEffectComponent.h"
#include "Runtime/Scene/Components/AnimationPlayerComponent.h"
#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Runtime/Scene/Components/SkyRendererComponent.h"
#include "Runtime/Scene/Components/FogComponent.h"
#include "Runtime/Scene/Components/SkyAtmosphereComponent.h"
#include "Runtime/Scene/Components/SkyLightComponent.h"
#include "Runtime/Scene/Components/ExponentialHeightFogComponent.h"

#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Runtime/Scene/Components/PersistentIdComponent.h"
#include "Runtime/Scene/Components/TransformComponent.h"
#include "Runtime/Scene/Scene.h"

namespace NexusEngine {
    uint64_t PrimitiveRenderComponent::CreateDynamicMaterial(std::string_view slot) {
        static std::atomic<uint64_t> next{1};
        auto found = std::ranges::find_if(dynamicSlots, [&](const auto& entry) { return entry.target == slot; });
        if (!slot.empty() && (slot.size() > 512 || (found == dynamicSlots.end() && dynamicSlots.size() >= 64))) {
            return 0;
        }
        const auto* current = slot.empty() ? GetDynamicMaterial() :
            found == dynamicSlots.end() ? nullptr : GetDynamicMaterial(found->token);
        const auto token = next.fetch_add(1, std::memory_order_relaxed);
        RuntimeMaterial value{token, materialAsset, meshAsset, materialSlotName, shape,
            current ? *current : DynamicMaterialValues{}, std::string(slot)};
        if (slot.empty()) {
            dynamicMaterial = std::move(value);
        } else if (found == dynamicSlots.end()) {
            dynamicSlots.push_back(std::move(value));
        } else {
            *found = std::move(value);
        }
        return token;
    }

    const DynamicMaterialValues* PrimitiveRenderComponent::GetDynamicMaterial(uint64_t token) const {
        auto* entry = dynamicMaterial ? &*dynamicMaterial : nullptr;
        if (token && (!entry || entry->token != token)) {
            const auto found = std::ranges::find(dynamicSlots, token, &RuntimeMaterial::token);
            entry = found == dynamicSlots.end() ? nullptr : &*found;
        }
        if (!entry || entry->asset != materialAsset || entry->mesh != meshAsset ||
            entry->slot != materialSlotName || entry->shape != shape) {
            return nullptr;
        }
        return &entry->values;
    }

    bool PrimitiveRenderComponent::SetDynamicMaterial(uint64_t token, const DynamicMaterialValues& values) {
        const auto* current = token ? GetDynamicMaterial(token) : nullptr;
        if (!current || !values.IsValid()) {
            return false;
        }
        const_cast<DynamicMaterialValues&>(*current) = values;
        return true;
    }

    bool PrimitiveRenderComponent::ReleaseDynamicMaterial(uint64_t token) {
        if (!token || !GetDynamicMaterial(token)) {
            return false;
        }
        if (dynamicMaterial && dynamicMaterial->token == token) {
            dynamicMaterial.reset();
        } else {
            std::erase_if(dynamicSlots, [token](const auto& entry) { return entry.token == token; });
        }
        return true;
    }

	namespace {
		constexpr int32_t kInvalidViewport = 10;
		constexpr int32_t kInvalidCameraProjection = 11;
		constexpr int32_t kMultiplePrimaryCameras = 12;
		constexpr int32_t kNonInvertibleCameraTransform = 13;
		constexpr float kPi = 3.14159265358979323846f;

		[[nodiscard]] constexpr RenderObjectId MakeRenderObjectId(const EntityId entity) noexcept {
			return { (static_cast<uint64_t>(entity.generation) << 32) | entity.index };
		}

        Result<void> ExtractPrimaryCameraInto(Scene& scene, float aspectRatio,
            std::optional<RenderCamera>& primary, std::vector<ScreenEffect>* effects);
	}

	Result<RenderScene> RenderSceneExtractor::Extract(Scene& scene, const float aspectRatio) const {
		RenderScene result;
		auto status = ExtractInto(scene, aspectRatio, result);
		if(!status) return std::unexpected(std::move(status.error()));
		return result;
	}

	Result<void> RenderSceneExtractor::ExtractInto(Scene& scene, const float aspectRatio, RenderScene& result, bool includePrimaryCamera) const {
        return ExtractInto(scene, aspectRatio, result, includePrimaryCamera, nullptr);
    }

    Result<void> RenderSceneExtractor::ExtractInto(Scene& scene, const float aspectRatio, RenderScene& result, bool includePrimaryCamera,
        std::vector<uint8_t>* primitiveRuntimeSources) const {
        return ExtractInto(scene, aspectRatio, result, includePrimaryCamera, primitiveRuntimeSources, false);
    }

    Result<void> RenderSceneExtractor::ExtractInto(Scene& scene, const float aspectRatio, RenderScene& result,
        bool includePrimaryCamera, std::vector<uint8_t>* primitiveRuntimeSources, bool reusePrimitiveStorage) const {
        return ExtractInto(scene, aspectRatio, result, includePrimaryCamera, primitiveRuntimeSources,
            reusePrimitiveStorage, false);
    }

    Result<void> RenderSceneExtractor::ExtractInto(Scene& scene, const float aspectRatio, RenderScene& result,
        bool includePrimaryCamera, std::vector<uint8_t>* primitiveRuntimeSources, bool reusePrimitiveStorage,
        bool hoistOptionalReads) const {
		if(!std::isfinite(aspectRatio) || aspectRatio <= 0.0f) {
			return std::unexpected(Error(ErrorCategory::Scene, kInvalidViewport, "Render viewport aspect ratio must be positive and finite."));
		}

		// clearはcapacityを保持するので、安定したEntity数なら毎frameの再確保は発生しない。
        if (!reusePrimitiveStorage) result.primitives.clear();
        // Preserve legacy output on every return, including invalid scene light/fog/camera.
        // The unread suffix is never exposed to the caller, even when extraction fails.
        struct TrimDraws {
            std::vector<PrimitiveRenderItem>& items;
            bool enabled;
            size_t written = 0;
            ~TrimDraws() { if (enabled) while (items.size() > written) items.pop_back(); }
        } trim{result.primitives, reusePrimitiveStorage};
        if (primitiveRuntimeSources) primitiveRuntimeSources->clear();
        scene.CopyDebugLines(result.debugLines);
		result.camera.reset();
        result.screenEffects.clear();
        result.atmosphere = {};
        result.skyLight.reset();
        result.fog = {};
        bool invalidFog = false;
        scene.ForEach<FogComponent>([&](Entity, const FogComponent& fog) {
            if(!fog.enabled) return;
            if(!fog.IsValid() || result.fog.enabled) { invalidFog = true; return; }
            result.fog = fog.GetSettings();
        });
        if(invalidFog) return std::unexpected(Error(ErrorCategory::Scene, 17,
            "Expected at most one enabled, valid distance fog component."));
        result.skyIntensity.reset();
        bool invalidSky = false;
        scene.ForEach<SkyRendererComponent>([&](Entity, const SkyRendererComponent& sky) {
            if(!sky.enabled) return;
            if(!sky.IsValid() || result.skyIntensity.has_value()) { invalidSky = true; return; }
            result.skyIntensity = sky.intensity;
        });
        if(invalidSky) return std::unexpected(Error(ErrorCategory::Scene, 16,
            "Expected at most one enabled, valid sky renderer."));
		result.directionalLight = {};
		result.directionalLight.intensity = 0;
		bool lightFound = false;
		std::optional<Error> lightError;
		scene.ForEach<TransformComponent, DirectionalLightComponent>(
			[&](Entity, TransformComponent& transform, DirectionalLightComponent& component) {
				if(lightError || !component.enabled) return;
				if(lightFound || !component.IsValid()) {
					lightError = Error(ErrorCategory::Scene, 14, "Expected at most one enabled, valid directional light."); return;
				}
				lightFound = true;
				result.directionalLight = component.light;
				float lengthSquared = 0;
				for(size_t c = 0; c < 3; ++c) {
					float value = 0;
					for(size_t r = 0; r < 3; ++r) value += component.light.direction[r] * transform.worldMatrix.At(r, c);
					result.directionalLight.direction[c] = value; lengthSquared += value * value;
				}
				if(!std::isfinite(lengthSquared) || lengthSquared < 1e-12f) {
					lightError = Error(ErrorCategory::Scene, 15, "Directional light world direction is invalid."); return;
				}
				for(float& value : result.directionalLight.direction) value /= std::sqrt(lengthSquared);
			});
		if(lightError) return std::unexpected(std::move(*lightError));
        bool invalidEnvironment = false;
        scene.ForEach<SkyAtmosphereComponent>([&](Entity, const auto& sky) {
            if(!sky.enabled) return;
            if(!sky.IsValid() || result.atmosphere.enabled) { invalidEnvironment = true; return; }
            result.atmosphere = sky;
        });
        // Sky Atmosphere takes precedence over the legacy background without changing saved entities.
        if(result.atmosphere.enabled) {
            result.skyIntensity = 1.0f;
            if(!result.atmosphere.driveSun && lightFound) result.atmosphere.sunDirectionOverride = result.directionalLight.direction;
            if(result.atmosphere.driveSun) {
                result.directionalLight.direction = result.atmosphere.SunDirection();
                result.directionalLight.color = result.atmosphere.SunTransmittance();
                result.directionalLight.intensity = result.atmosphere.sunIntensity;
            }
        }
        scene.ForEach<SkyLightComponent>([&](Entity, const auto& sky) {
            if(!sky.IsValid() || result.skyLight.has_value()) { invalidEnvironment = true; return; }
            result.skyLight = sky;
        });
        bool heightFogFound = false;
        scene.ForEach<TransformComponent, ExponentialHeightFogComponent>([&](Entity, const auto& transform, const auto& fog) {
            if(!fog.enabled) return;
            if(!fog.IsValid() || heightFogFound) { invalidEnvironment = true; return; }
            heightFogFound = true;
            // Height fog replaces legacy distance fog when both exist in an old level.
            result.fog = fog.GetSettings(transform.worldMatrix.At(3, 1));
            if(!result.fog.IsValid()) { invalidEnvironment = true; return; }
            if(result.atmosphere.enabled && fog.atmosphereContribution > 0) {
                auto sun = result.atmosphere.SunTransmittance();
                const float elevation = result.atmosphere.SunDirection()[1];
                const float daylight = std::clamp((elevation + .12f) / .3f, 0.0f, 1.0f);
                for(size_t i = 0; i < 3; ++i) result.fog.color[i] *=
                    fog.atmosphereContribution * (daylight * (.15f + sun[i]) + result.atmosphere.nightIntensity);
            }
        });
        if(invalidEnvironment) return std::unexpected(Error(ErrorCategory::Scene, 18,
            "Expected valid, unique Sky Atmosphere, Sky Light and Exponential Height Fog components."));

        const auto extractPrimitive = [&](Entity entity, const TransformComponent& transform,
            const PrimitiveRenderComponent& primitive, const AnimationPlayerComponent* player,
            const KeyframeAnimationComponent* keyframe, const SkeletalAnimationComponent* skeletal,
            const PersistentIdComponent* id) {
				if(primitive.enabled) {
                    const auto sourceObject = MakeRenderObjectId(entity.GetId());
                    if (reusePrimitiveStorage && trim.written < result.primitives.size()) {
                        auto& retained = result.primitives[trim.written];
                        retained.sourceObject = sourceObject;
                        retained.worldMatrix = transform.worldMatrix;
                        retained.tint = primitive.tint;
                        retained.nodeIndex = primitive.nodeIndex;
                        // 前フレームの選択、アセット解決、ポーズを再抽出結果へ持ち越さない。
                        // Component から毎回取得する文字列や配列は、下で直接更新して容量を再利用する。
                        retained.selected = false;
                        retained.selectedSubmesh.reset();
                        retained.meshBegin = 0;
                        retained.nodeBegin = 0;
                        retained.resolvedSubmeshes.reset();
                        retained.assetUnlit = false;
                        retained.assetAlphaBlend = false;
                        retained.assetAlphaCutoff = -1;
                        retained.assetProjection = {};
                        for (auto& reference : retained.assetTextureMaps.references) {
                            reference.clear();
                        }
                        retained.assetTextureMaps.channels = MaterialTextureMaps{}.channels;
                        retained.assetTextureMapsSlot = UINT32_MAX;
                        retained.assetTextureSlot = UINT32_MAX;
                        retained.graphProgram.reset();
                        retained.assetSurface = {};
                        retained.slotMaterialOverrides.clear();
                        retained.materialBegin = 0;
                        retained.animation.reset();
                        retained.dynamicMaterial.reset();
                    } else {
                        result.primitives.push_back({sourceObject, transform.worldMatrix, primitive.tint, primitive.nodeIndex});
                    }
                    auto& item = result.primitives[trim.written++];
					item.staticLighting = primitive.staticLighting;
                    if (primitive.shape == PrimitiveShape::Asset && primitive.nodeIndex != PrimitiveRenderComponent::kAllNodes &&
                        primitive.useModelNodePivot) {
                        const auto& offset = primitive.nodePivotOffset;
                        item.worldMatrix = Multiply(MakeTranslationMatrix({offset[0], offset[1], offset[2]}), item.worldMatrix);
                    }
                    // Export editor eligibility separately from the baked-lighting participation flag.
                    if (primitiveRuntimeSources) primitiveRuntimeSources->push_back(static_cast<uint8_t>(
                        player || keyframe || skeletal || !primitive.animatedMaterialSlots.empty() ||
                        primitive.dynamicMaterial || !primitive.dynamicSlots.empty()));
                    if(player && player->IsValid() && (!player->runtimeDriven || !player->samples.empty())) {
                        item.animation = PrimitiveRenderItem::AnimationSample{player->animationIndex, player->time, player->loop,
                            player->blendAnimationIndex, player->blendTime, player->blendLoop, player->blendWeight,
                            player->animationAsset, player->blendAnimationAsset, player->samples};
                        item.staticLighting = false;
                    }
                    if(keyframe && keyframe->IsValid() &&
                        (!keyframe->clipAsset.empty() || !keyframe->controllerAsset.empty())) {
                        // propertyで移動する物体を、保存時の静的照明対象へ固定しない。
                        item.staticLighting = false;
                    }
                    if(skeletal && skeletal->IsValid() && (skeletal->timelineDriven || !skeletal->samples.empty())) {
                        PrimitiveRenderItem::AnimationSample animation;
                        animation.layers = skeletal->samples;
                        item.animation = skeletal->samples.empty() ? std::nullopt : std::optional(std::move(animation));
                        item.staticLighting = false;
                    }
                    const auto writeAuthoring = [reusePrimitiveStorage](auto& target, const auto& source) {
                        if (!reusePrimitiveStorage || target != source) target = source;
                    };
                    writeAuthoring(item.meshAsset, primitive.meshAsset);
                    item.shape = primitive.shape;
                    item.nodeEnd = primitive.shape == PrimitiveShape::Asset && primitive.meshAsset.empty() ?
                        0 : PrimitiveRenderItem::kAllNodes;
                    writeAuthoring(item.baseColorTexture, primitive.baseColorTexture);
                    writeAuthoring(item.materialAsset, primitive.materialAsset);
                    writeAuthoring(item.submeshMaterials, primitive.submeshMaterials);
                    writeAuthoring(item.materialSlotName, primitive.materialSlotName);
                    item.material = primitive.material;
                    // Always copy numeric override values, even when ordinary float equality
                    // considers different representations (e.g. signed zero) equivalent.
                    item.namedMaterialOverrides = primitive.materialSlotOverrides;
                    // 保存値、アニメーション、スクリプトの順に合成し、スクリプトを優先する。
                    for (const auto& [slot, values] : primitive.animatedMaterialSlots) {
                        const auto found = std::ranges::find(item.namedMaterialOverrides, slot, &MaterialSlotValues::value_type::first);
                        if (found == item.namedMaterialOverrides.end()) {
                            item.namedMaterialOverrides.emplace_back(slot, values);
                        } else {
                            MergeMaterialValues(found->second, values);
                        }
                        item.staticLighting = false;
                    }
                    for (const auto& slot : primitive.dynamicSlots) {
                        if (const auto* values = primitive.GetDynamicMaterial(slot.token); values && *values != DynamicMaterialValues{}) {
                            auto found = std::ranges::find_if(item.namedMaterialOverrides,
                                [&](const auto& entry) { return entry.first == slot.target; });
                            if (found == item.namedMaterialOverrides.end()) {
                                item.namedMaterialOverrides.emplace_back(slot.target, *values);
                            } else {
                                MergeMaterialValues(found->second, *values);
                            }
                            item.staticLighting = false;
                        }
                    }
                    if (const auto* values = primitive.GetDynamicMaterial()) {
                        item.dynamicMaterial = *values;
                        item.staticLighting = false;
                    }
                    item.textureProjection = {primitive.worldTileSize, primitive.projectionSharpness, 0, 0};
                    item.uvTransform = {primitive.uvScale[0], primitive.uvScale[1], primitive.uvOffset[0], primitive.uvOffset[1]};
                    // ECS の世代番号に依存せず、現在の永続 ID から照合キーを作る。
                    item.lightingId = id ? id->value.high ^ (id->value.low * 1099511628211ull) : 0;
				}
        };
        if (hoistOptionalReads) {
            scene.ForEachWithOptionalRead<TransformComponent, PrimitiveRenderComponent>(
                Scene::OptionalReads<AnimationPlayerComponent, KeyframeAnimationComponent,
                    SkeletalAnimationComponent, PersistentIdComponent>{}, extractPrimitive);
        } else {
            scene.ForEach<TransformComponent, PrimitiveRenderComponent>(
                [&](Entity entity, const TransformComponent& transform, const PrimitiveRenderComponent& primitive) {
                    if (primitive.enabled) extractPrimitive(entity, transform, primitive,
                        entity.GetComponent<AnimationPlayerComponent>(), entity.GetComponent<KeyframeAnimationComponent>(),
                        entity.GetComponent<SkeletalAnimationComponent>(), entity.GetComponent<PersistentIdComponent>());
                });
        }

		if(!includePrimaryCamera) return {};
		return ExtractPrimaryCameraInto(scene, aspectRatio, result.camera, &result.screenEffects);
	}

namespace {
    Result<void> ExtractPrimaryCameraInto(Scene& scene, float aspectRatio,
        std::optional<RenderCamera>& primary, std::vector<ScreenEffect>* effects) {
		std::optional<Error> cameraError;
		scene.ForEach<TransformComponent, CameraComponent>(
			[&](Entity entity, TransformComponent& transform, CameraComponent& camera) {
				if(cameraError.has_value() || !camera.enabled || !camera.primary) {
					return;
				}
				if(primary.has_value()) {
					cameraError = Error(ErrorCategory::Scene, kMultiplePrimaryCameras, "Scene contains multiple enabled primary cameras.");
					return;
				}
				if(!std::isfinite(camera.verticalFieldOfViewRadians) ||
				   !std::isfinite(camera.nearClip) || !std::isfinite(camera.farClip) ||
				   camera.verticalFieldOfViewRadians <= 0.0f || camera.verticalFieldOfViewRadians >= kPi ||
				   camera.nearClip <= 0.0f || camera.farClip <= camera.nearClip) {
					cameraError = Error(ErrorCategory::Scene, kInvalidCameraProjection, "Primary camera projection settings are invalid.");
					return;
				}

				const auto viewMatrix = TryInverse(transform.worldMatrix);
				if(!viewMatrix.has_value()) {
					cameraError = Error(ErrorCategory::Scene, kNonInvertibleCameraTransform, "Primary camera world transform is not invertible.");
					return;
				}
				const Matrix4x4 projection = MakePerspectiveFovMatrix(
					camera.verticalFieldOfViewRadians, aspectRatio, camera.nearClip, camera.farClip);
				primary = RenderCamera {
					MakeRenderObjectId(entity.GetId()), *viewMatrix, projection, Multiply(*viewMatrix, projection)
				};
                const auto* effect = effects ? entity.GetComponent<CameraEffectComponent>() : nullptr;
                if (effect && effect->enabled && effect->IsValid()) {
                    ScreenEffect output;
                    const auto& text = effect->shader;
                    output.shaderPath = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
                    for(size_t channel = 0; channel < 4; ++channel) {
                        output.parameters[channel] = effect->parameters0[channel];
                        output.parameters[4 + channel] = effect->parameters1[channel];
                        output.parameters[8 + channel] = effect->parameters2[channel];
                        output.parameters[12 + channel] = effect->parameters3[channel];
                    }
                    effects->push_back(std::move(output));
                }
			});

		if(cameraError.has_value()) {
			return std::unexpected(std::move(*cameraError));
		}
		return {};
    }
} // namespace

    Result<std::optional<RenderCamera>> RenderSceneExtractor::ExtractPrimaryCamera(Scene& scene, const float aspectRatio) const {
        if (!std::isfinite(aspectRatio) || aspectRatio <= 0.f) {
            return std::unexpected(Error(ErrorCategory::Scene, kInvalidViewport, "Render viewport aspect ratio must be positive and finite."));
        }
        std::optional<RenderCamera> primary;
        auto status = ExtractPrimaryCameraInto(scene, aspectRatio, primary, nullptr);
        if (!status) {
            return std::unexpected(std::move(status.error()));
        }
        return primary;
    }

} // namespace NexusEngine
