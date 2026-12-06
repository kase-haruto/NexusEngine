#include "EditorApplicationParts.h"
#include "Foundation/Logging/Logger.h"
#include "Runtime/Scene/Components/DirectionalLightComponent.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Graphics/Shadow/ShadowSystem.h"
#include "Graphics/RayTracing/OpticalSystem.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "Graphics/Color/ColorSpace.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorRendererDiagnostics::Draw(EditorApplication& app) {
        // フレームが開始していない場合は終了
        if (!app.guiContext_.IsFrameActive()) {
            return;
        }
        if (app.graphicsSystem_) {
            if (ImGui::Begin("Post Processing")) {
                auto settings = app.graphicsSystem_->GetPostProcessSettings();
                int mapper = static_cast<int>(settings.GetEffectiveToneMapper());
                bool changed = ImGui::Combo("Tone Mapping", &mapper, "Linear Clamp\0ACES Fitted\0PBR Neutral\0");
                if (changed) {
                    settings.toneMapper = static_cast<ToneMapper>(mapper);
                    settings.filmicEnabled = true;
                }
                changed |= ImGui::Checkbox("Anti-aliasing (FXAA)", &settings.antiAliasingEnabled);
                changed |= ImGui::SliderFloat("Exposure (EV)", &settings.exposureEV, -10, 10);
                changed |= ImGui::Checkbox("Bloom", &settings.bloomEnabled);
                changed |= ImGui::SliderFloat("Bloom Intensity", &settings.bloomIntensity, 0, 2);
                changed |= ImGui::DragFloat("Bloom Threshold (linear)", &settings.bloomThreshold, 0.05f, 0, 100);
                changed |= ImGui::SliderFloat("Bloom Soft Knee", &settings.bloomSoftKnee, 0, 1);
                changed |= ImGui::DragFloat3("White Balance RGB", settings.whiteBalance.data(), 0.01f, 0.01f, 16);
                changed |= ImGui::SliderFloat("Saturation", &settings.saturation, 0, 4);
                changed |= ImGui::SliderFloat("Contrast", &settings.contrast, 0.01f, 4);
                changed |= ImGui::SliderFloat("Grading Gamma", &settings.gamma, 0.01f, 4);
                changed |= ImGui::DragFloat3("Gain", settings.gain.data(), 0.01f, 0, 16);
                changed |= ImGui::DragFloat3("Offset", settings.offset.data(), 0.001f, -16, 16);
                if (ImGui::Button("Reset Post Processing")) {
                    settings = {};
                    changed = true;
                }
                if (changed) {
                    auto result = app.graphicsSystem_->SetPostProcessSettings(settings);
                    if (!result) {
                        NEXUS_LOG_ERROR("Editor", result.error().GetMessageText());
                    }
                }
            }
            ImGui::End();
        }
        // UI は設定を操作するだけ。AS/MS や Resource を Editor から生成しない。
        if (app.materialRenderer_) {
            if (ImGui::Begin("Mesh Shader")) {
                const bool available = app.materialRenderer_->AreMeshShadersAvailable();
                ImGui::TextUnformatted(available ? "Mesh Shader Tier 1 / Pipeline ready"
                                                 : "Mesh Shader unavailable / Traditional rendering");
                ImGui::BeginDisabled(!available);
                auto &settings = app.materialRenderer_->GetMeshletSettings();
                ImGui::Checkbox("Use Mesh Shader", &settings.enabled);
                ImGui::Checkbox("Enable Meshlet Culling", &settings.enableCulling);
                int mode = static_cast<int>(settings.visualization);
                if (ImGui::Combo("Debug Visualization", &mode, "Normal\0Meshlet Color\0Culling Result\0")) {
                    settings.visualization = static_cast<MeshletVisualization>(mode);
                }
                ImGui::TextWrapped("Culling Result renders all candidates: green = visible, red = outside. Outside "
                                   "geometry may still be clipped by the rasterizer.");
                ImGui::EndDisabled();
            }
            ImGui::End();
        }
        if (app.optics_ && ImGui::Begin("Ray Traced Optics")) {
            ImGui::TextUnformatted("Optical mirrors / glass and ordinary PBR metallic reflections");
            ImGui::TextUnformatted(
                "PBRTestLevel: front row gold, back row dielectric; roughness increases left to right.");
            auto settings = app.optics_->GetSettings();
            bool changed = ImGui::Checkbox("Reflection / Transmission", &settings.enabled);
            changed |= ImGui::Checkbox("PBR Metallic Reflections", &settings.metallicReflections);
            changed |= ImGui::Checkbox("Reflection Denoising", &settings.reflectionDenoising);
            const auto timings = app.optics_->GetGpuTimings();
            if (timings.valid) {
                ImGui::Text("GPU (ms): AS %.2f / DDGI %.2f / Reflections %.2f / Filter %.2f",
                            timings.milliseconds[0], timings.milliseconds[1], timings.milliseconds[2],
                            timings.milliseconds[3]);
            }
            int reflectionSamples = static_cast<int>(settings.reflectionSamples);
            if (ImGui::SliderInt("Metal Reflection Samples", &reflectionSamples, 1, 64)) {
                settings.reflectionSamples = static_cast<uint32_t>(reflectionSamples);
                changed = true;
            }
            ImGui::TextUnformatted(
                "Polished: one stable ray. Rough: prefiltered IBL. Local blend: roughness 0.2-0.5.");
            int bounces = static_cast<int>(settings.maxBounces);
            if (ImGui::SliderInt("Max Optical Bounces", &bounces, 1, 12)) {
                settings.maxBounces = static_cast<uint32_t>(bounces);
                changed = true;
            }
            changed |= ImGui::DragFloat("Optical Ray Bias", &settings.rayBias, 0.0001f, 0.00001f, 0.1f, "%.5f");
            if (changed) {
                auto result = app.optics_->SetSettings(settings);
                if (!result) {
                    NEXUS_LOG_WARNING("Optics", result.error().GetMessageText());
                }
            }
            if (app.materialRenderer_) {
                const auto materials = app.materialRenderer_->GetOpticalMaterials();
                for (uint32_t slot = 0; slot < materials.size(); ++slot) {
                    ImGui::PushID(static_cast<int>(slot));
                    ImGui::SeparatorText(slot < app.modelAsset_->materials.size()
                                             ? app.modelAsset_->materials[slot].name.c_str()
                                             : "Material");
                    auto material = materials[slot].optics;
                    bool edited = ImGui::SliderFloat("Reflectivity", &material.reflectivity, 0, 1);
                    edited |= ImGui::SliderFloat("Transmission", &material.transmission, 0, 1);
                    edited |= ImGui::SliderFloat("IOR", &material.indexOfRefraction, 1, 2.5f);
                    edited |= ImGui::DragFloat3("RGB Absorption", material.absorption.data(), 0.01f, 0, 3);
                    if (edited) {
                        auto result = app.materialRenderer_->SetOpticalMaterial(slot, material);
                        if (!result) {
                            NEXUS_LOG_WARNING("Optics", result.error().GetMessageText());
                        }
                    }
                    ImGui::PopID();
                }
            }
        }
        if (app.optics_) {
            ImGui::End();
        }

        if (app.shadows_ != nullptr) {
            if (ImGui::Begin("Shadows")) {
                const auto capabilities = app.shadows_->GetCapabilities();
                const auto statistics = app.shadows_->GetStatistics();
                ImGui::Text("Ray Tracing Supported: %s", capabilities.SupportsRayTracing() ? "Yes" : "No");
                const char *tier =
                    capabilities.rayTracing == RayTracingSupport::Tier1_1
                        ? "1.1 or higher"
                        : (capabilities.rayTracing == RayTracingSupport::Tier1_0 ? "1.0" : "Unsupported");
                ImGui::Text("Ray Tracing Tier: %s", tier);
                const char *technique =
                    statistics.technique == ShadowTechnique::RayTracing
                        ? "RayTracing"
                        : (statistics.technique == ShadowTechnique::ShadowMap ? "ShadowMap" : "Off");
                ImGui::Text("Current Shadow Technique: %s", technique);
                ImGui::Text("BLAS Count: %u / TLAS Instances: %u", statistics.blasCount,
                            statistics.tlasInstanceCount);
                ImGui::Text("BLAS Builds: %llu / TLAS Builds: %llu / Updates: %llu",
                            static_cast<unsigned long long>(statistics.blasBuildCount),
                            static_cast<unsigned long long>(statistics.tlasBuildCount),
                            static_cast<unsigned long long>(statistics.tlasUpdateCount));
                auto settings = app.shadows_->GetSettings();
                bool changed = ImGui::Checkbox("Shadows Enabled", &settings.enabled);
                int mode = static_cast<int>(settings.mode);
                if (ImGui::Combo("Shadow Mode", &mode, "Auto\0RayTracing\0ShadowMap\0")) {
                    settings.mode = static_cast<ShadowMode>(mode);
                    changed = true;
                }
                changed |= ImGui::DragFloat("Ray Origin Bias", &settings.rayOriginBias, 0.0001f, 0, 1, "%.4f");
                changed |= ImGui::DragFloat("Ray TMin", &settings.rayTMin, 0.0001f, 0, 1, "%.4f");
                changed |= ImGui::Checkbox("Soft Shadow", &settings.softShadow);
                int samples = static_cast<int>(settings.sampleCount);
                if (ImGui::SliderInt("Sample Count", &samples, 1, 64)) {
                    settings.sampleCount = static_cast<uint32_t>(samples);
                    changed = true;
                }
                changed |= ImGui::DragFloat("Shadow Map Bias", &settings.shadowMapBias, 0.0001f, 0, 0.1f, "%.4f");
                changed |= ImGui::DragFloat("Shadow Map Extent", &settings.shadowMapExtent, 1, 1, 1000);
                if (changed) {
                    auto result = app.shadows_->SetSettings(settings);
                    if (!result) {
                        NEXUS_LOG_WARNING("Editor", result.error().GetMessageText());
                    }
                }
                float ambientIntensity = app.renderScene_.ambientIrradiance[0] / 0.5f;
                auto &environment = app.renderScene_.environment;
                ImGui::SeparatorText("Environment / PBR");
                ImGui::InputText("HDR image path", app.environmentPath_.data(), app.environmentPath_.size());
                if (ImGui::Button("Load / Reload HDR")) {
                    if (app.environmentPath_[0] == '\0') {
                        environment.imagePath.clear();
                        ++environment.revision;
                    } else {
                        auto image = ResolveProjectPath(
                            app.paths_.projectRoot,
                            std::filesystem::path(reinterpret_cast<const char8_t *>(app.environmentPath_.data())));
                        if (image) {
                            environment.imagePath = *image;
                            ++environment.revision;
                        } else {
                            NEXUS_LOG_ERROR("Environment", image.error().GetMessageText());
                        }
                    }
                }
                ImGui::Checkbox("IBL Enabled", &environment.enabled);
                ImGui::DragFloat("IBL Intensity", &environment.intensity, 0.01f, 0, 100);
                ImGui::SliderAngle("Environment Rotation", &environment.rotation, -180, 180);
                ImGui::Checkbox("Legacy Half-Lambert", &environment.legacyHalfLambert);
                auto &gi = app.renderScene_.globalIllumination;
                auto &baked = app.renderScene_.bakedLighting;
                auto &ddgi = app.renderScene_.ddgi;
                ImGui::SeparatorText("DDGI / Dynamic Irradiance Field");
                ImGui::TextUnformatted("GI mode: Edit > Preferences > Rendering");
                ImGui::Checkbox("Freeze DDGI", &ddgi.freeze);
                ImGui::Text("Probe updates: %u", app.optics_ ? app.optics_->GetDDGIFrameCount() : 0);
                ImGui::TextUnformatted(app.optics_ && app.optics_->IsDDGIActive()
                                           ? "DDGI Active"
                                           : "DDGI Inactive / requires DXR and valid geometry");
                ImGui::DragFloat3("DDGI Origin", ddgi.origin.data(), .1f);
                ImGui::DragFloat3("DDGI Spacing", ddgi.spacing.data(), .05f, .05f, 100);
                int ddgiCounts[3]{static_cast<int>(ddgi.counts[0]), static_cast<int>(ddgi.counts[1]),
                                  static_cast<int>(ddgi.counts[2])};
                if (ImGui::SliderInt3("DDGI Counts", ddgiCounts, 2, 16)) {
                    auto edited = ddgi;
                    for (size_t n = 0; n < 3; ++n) {
                        edited.counts[n] = static_cast<uint32_t>(ddgiCounts[n]);
                    }
                    if (edited.IsValid()) {
                        ddgi.counts = edited.counts;
                    }
                }
                ImGui::TextUnformatted("Maximum: 2048 probes / 256 rays per probe");
                int rayLevel = static_cast<int>(ddgi.raysPerProbe / 32) - 1;
                if (ImGui::SliderInt("DDGI Rays x32", &rayLevel, 0, 7)) {
                    ddgi.raysPerProbe = static_cast<uint32_t>(rayLevel + 1) * 32;
                }
                ImGui::SliderFloat("DDGI Hysteresis", &ddgi.hysteresis, 0, .995f);
                ImGui::SliderFloat("DDGI Intensity", &ddgi.intensity, 0, 10);
                ImGui::DragFloat("DDGI Normal Bias", &ddgi.normalBias, .001f, 0, 1);
                ImGui::DragFloat("DDGI View Bias", &ddgi.viewBias, .001f, 0, 1);
                ImGui::DragFloat("DDGI Ray Distance", &ddgi.maxDistance, 1, 1, 1000);
                ImGui::Checkbox("DDGI Relocation", &ddgi.relocation);
                ImGui::Checkbox("DDGI Multi-bounce Feedback", &ddgi.feedback);
                ImGui::Checkbox("DDGI Rotate Rays", &ddgi.rotateRays);
                if (ImGui::Button("Reset DDGI History")) {
                    ++ddgi.revision;
                }
                ImGui::TextUnformatted(
                    "DDGI requires DXR. Fixed rays + history reduce flicker; lighting changes need convergence.");
                ImGui::TextUnformatted(
                    "Priority: DDGI > Baked GI > RTGI. Diffuse GI Only displays the selected result.");
                ImGui::SeparatorText("Baked GI / Light Probes");
                ImGui::Text("Baked GI Enabled: %s", baked.enabled ? "Yes" : "No");
                ImGui::InputText("Baked GI Cache", app.bakedPath_.data(), app.bakedPath_.size());
                ImGui::TextWrapped("%s", app.materialRenderer_ ? app.materialRenderer_->GetBakedLightingStatus().c_str()
                                                           : "Renderer unavailable");
                ImGui::TextUnformatted(
                    "Missing cache uses ambient. Bake explicitly after static scene/light changes.");
                int bakeSamples = static_cast<int>(baked.samples), bakeBounces = static_cast<int>(baked.maxBounces);
                if (ImGui::SliderInt("Bake Samples", &bakeSamples, 16, 4096)) {
                    baked.samples = static_cast<uint32_t>(bakeSamples);
                }
                if (ImGui::SliderInt("Bake Bounces", &bakeBounces, 1, 8)) {
                    baked.maxBounces = static_cast<uint32_t>(bakeBounces);
                }
                int chart = baked.chartSize == 4 ? 0 : baked.chartSize == 8 ? 1 : 2;
                if (ImGui::Combo("Chart Resolution", &chart,
                                 "4\0"
                                 "8\0"
                                 "16\0")) {
                    baked.chartSize = 4U << chart;
                }
                int probeCounts[3]{static_cast<int>(baked.probeCounts[0]), static_cast<int>(baked.probeCounts[1]),
                                   static_cast<int>(baked.probeCounts[2])};
                if (ImGui::SliderInt3("Probe Counts", probeCounts, 2, 16)) {
                    for (size_t n = 0; n < 3; ++n) {
                        baked.probeCounts[n] = static_cast<uint32_t>(probeCounts[n]);
                    }
                }
                ImGui::SliderFloat("Baked GI Intensity", &baked.intensity, 0, 10);
                ImGui::Checkbox("Automatic Probe Bounds", &baked.automaticBounds);
                if (!baked.automaticBounds) {
                    ImGui::DragFloat3("Probe Minimum", baked.probeMin.data(), .1f);
                    ImGui::DragFloat3("Probe Maximum", baked.probeMax.data(), .1f);
                }
                if (ImGui::Button("Bake and Save (CPU)") && app.materialRenderer_) {
                    auto cache = ResolveProjectPath(
                        app.paths_.projectRoot,
                        std::filesystem::path(reinterpret_cast<const char8_t *>(app.bakedPath_.data())));
                    // 編集時の明示操作のみCPUベイクする。描画ループからは呼び出さない。
                    if (cache) {
                        baked.cachePath = *cache;
                    }
                    auto status = cache ? app.materialRenderer_->BakeLighting(baked)
                                        : Result<void>{std::unexpected(cache.error())};
                    if (status) {
                        ++baked.revision;
                    } else {
                        NEXUS_LOG_ERROR("BakedGI", status.error().GetMessageText());
                    }
                }
                ImGui::SameLine();
                if (ImGui::Button("Reload Baked GI")) {
                    auto cache = ResolveProjectPath(
                        app.paths_.projectRoot,
                        std::filesystem::path(reinterpret_cast<const char8_t *>(app.bakedPath_.data())));
                    if (cache) {
                        baked.cachePath = *cache;
                        ++baked.revision;
                    } else {
                        NEXUS_LOG_ERROR("BakedGI", cache.error().GetMessageText());
                    }
                }
                ImGui::TextUnformatted("CPU bake pauses editing. Runtime samples saved lighting without GI rays.");
                ImGui::BeginDisabled(baked.enabled || ddgi.enabled);
                ImGui::Text("Diffuse RTGI Enabled: %s", gi.enabled ? "Yes" : "No");
                ImGui::Text("RTGI output (last frame): %s",
                            app.materialRenderer_ && app.materialRenderer_->IsGlobalIlluminationActive()
                                ? "Available"
                                : "Inactive / fallback");
                int giSamples = static_cast<int>(gi.samplesPerPixel), giBounces = static_cast<int>(gi.maxBounces);
                if (ImGui::SliderInt("GI Samples Per Pixel", &giSamples, 1, 64)) {
                    gi.samplesPerPixel = static_cast<uint32_t>(giSamples);
                }
                if (ImGui::SliderInt("GI Diffuse Segments", &giBounces, 1, 4)) {
                    gi.maxBounces = static_cast<uint32_t>(giBounces);
                }
                ImGui::SliderFloat("GI Intensity", &gi.intensity, 0, 10);
                ImGui::TextUnformatted(
                    "Diffuse RTGI replaces ambient / diffuse IBL. DXR static geometry required.");
                ImGui::EndDisabled();
                int lightingDebug = static_cast<int>(environment.debugMode);
                if (ImGui::Combo(
                        "Lighting View", &lightingDebug,
                        "Final Lighting\0Direct Lighting Only\0Indirect Lighting Only\0Diffuse IBL Only\0Specular "
                        "IBL Only\0Base Color\0Metallic\0Roughness\0Normal\0AO\0Emissive\0Diffuse GI Only\0")) {
                    environment.debugMode = static_cast<LightingDebugMode>(lightingDebug);
                }
                if (ImGui::SliderFloat("Fallback Sky Intensity", &ambientIntensity, 0.0f, 10.0f)) {
                    app.renderScene_.ambientIrradiance = {0.5f * ambientIntensity, 0.6f * ambientIntensity,
                                                      0.8f * ambientIntensity};
                }
                if (auto *level = app.session_.GetLevel(); level && level->GetScene()) {
                    level->GetScene()->ForEach<DirectionalLightComponent>(
                        [&](Entity entity, DirectionalLightComponent &component) {
                            ImGui::PushID(static_cast<int>(entity.GetId().index));
                            auto edited = component;
                            bool changed = ImGui::Checkbox("Light Enabled", &edited.enabled);
                            changed |= ImGui::DragFloat3("Light Direction", edited.light.direction.data(), 0.01f);
                            auto displayColor = ColorSpace::LinearToSrgb(edited.light.color);
                            if (ImGui::ColorEdit3("Light Color (sRGB)", displayColor.data())) {
                                edited.light.color = ColorSpace::SrgbToLinear(displayColor);
                                changed = true;
                            }
                            changed |= ImGui::DragFloat("Angular Radius (rad)", &edited.light.angularRadius, 0.001f,
                                                        0, 1.5f);
                            changed |=
                                ImGui::DragFloat("Light Intensity", &edited.light.intensity, 0.05f, 0, 100000);
                            if (changed && edited.IsValid()) {
                                component = edited;
                            }
                            ImGui::PopID();
                        });
                }
            }
            ImGui::End();
        }
    }

    ////////////////////////////////////////////////////////////////////////////////////////////
    void EditorRendererDiagnostics::CheckPrimaryCameras(EditorApplication& app, Level& preview) {
        // 編集用カメラでは描画を継続しつつ、ゲーム用カメラの競合を知らせる。
        int primaryCameras = 0;
        preview.GetScene()->ForEach<CameraComponent>([&](Entity, CameraComponent& camera) {
            if(camera.enabled && camera.primary) ++primaryCameras;
        });
        if(primaryCameras > 1) app.session_.Diagnostics().Set("camera.primary", "Multiple enabled primary cameras. Choose one game camera.");
        else app.session_.Diagnostics().Resolve("camera.primary");
    }
} // namespace NexusEngine
