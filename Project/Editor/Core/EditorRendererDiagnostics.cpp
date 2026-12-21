#include "EditorApplicationParts.h"
#include "Foundation/Logging/Logger.h"
#include "Graphics/Renderer/GraphicsSystem.h"
#include "Graphics/Shadow/ShadowSystem.h"
#include "Graphics/RayTracing/OpticalSystem.h"
#include "Runtime/Scene/Components/CameraComponent.h"
#include "Foundation/Utility/String/ConvertString.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace NexusEngine {
    ////////////////////////////////////////////////////////////////////////////////////////////

    std::optional<EditorRayBudgets> EditorRendererDiagnostics::CurrentRayBudgets(const EditorApplication& app) {
        if(!app.shadows_ || !app.optics_) return std::nullopt;
        const EditorRayBudgets budgets{app.optics_->GetSettings().reflectionSamples,
            app.shadows_->GetSettings().sampleCount, app.renderScene_.ddgi.raysPerProbe,
            app.renderScene_.globalIllumination.samplesPerPixel};
        return budgets.Valid() ? std::optional{budgets} : std::nullopt;
    }

    Result<void> EditorRendererDiagnostics::ApplyRayBudgets(EditorApplication& app, const EditorRayBudgets& budgets) {
        if(!budgets.Valid() || !app.shadows_ || !app.optics_)
            return std::unexpected(Error(ErrorCategory::Graphics, 70, "Invalid or unavailable ray budgets."));
        const auto oldOptics = app.optics_->GetSettings();
        auto optics = oldOptics;
        auto shadows = app.shadows_->GetSettings();
        optics.reflectionSamples = budgets.reflection;
        shadows.sampleCount = budgets.shadow;
        if(auto r = app.optics_->SetSettings(optics); !r) return r;
        if(auto r = app.shadows_->SetSettings(shadows); !r) {
            static_cast<void>(app.optics_->SetSettings(oldOptics));
            return r;
        }
        auto& ddgi = app.renderScene_.ddgi;
        if(ddgi.raysPerProbe != budgets.ddgi) {
            ddgi.raysPerProbe = budgets.ddgi;
            ++ddgi.revision; // Reallocate/reset through the normal DDGI path, never reuse differently sized history.
        }
        app.renderScene_.globalIllumination.samplesPerPixel = budgets.rtgi;
        return {};
    }

    void EditorRendererDiagnostics::DrawRenderingSettings(EditorApplication& app, const LocalizationService& text) {
        // 設定パネルのスクロール領域に描画する。シーン側の変更は次フレームの描画から反映される。
        const auto label = [&text](const char* key) {
            return text.Label(key, key);
        };
        auto& environment = app.renderScene_.environment;
        auto& ddgi = app.renderScene_.ddgi;
        auto& baked = app.renderScene_.bakedLighting;
        auto& gi = app.renderScene_.globalIllumination;
        if (app.workspace_) {
            ImGui::SeparatorText(text.Text("render.rayPreset.title").c_str());
            const auto stored = app.workspace_->EditorPreferences().rayQualityPreset;
            const auto live = CurrentRayBudgets(app);
            if(live) {
                auto shown = stored.WithManual(*live);
                const auto selected = shown.selected;
                const auto name = [&](EditorRayPreset v) {
                    switch(v) {
                        case EditorRayPreset::Highest: return text.Text("render.rayPreset.highest");
                        case EditorRayPreset::High: return text.Text("render.rayPreset.high");
                        case EditorRayPreset::Custom: return text.Text("render.rayPreset.custom");
                        default: return text.Text("render.rayPreset.unchanged");
                    }
                };
                const auto activate = [&](EditorRayQuality candidate) {
                    const auto requested = candidate.Selected();
                    if(!requested) return;
                    const auto apply = ApplyRayBudgets(app, *requested);
                    if(!apply) { app.workspace_->Report(apply); return; }
                    if(!app.workspace_->SaveRayQualityPreset(candidate)) {
                        static_cast<void>(ApplyRayBudgets(app, *live));
                        app.workspace_->Report(std::unexpected(Error(ErrorCategory::FileSystem, 150, text.Text("settings.saveFailed"))));
                    }
                };
                ImGui::BeginDisabled(!stored.highest.Valid());
                if(ImGui::BeginCombo(label("render.rayPreset.title").c_str(), name(selected).c_str())) {
                    for(auto option : {EditorRayPreset::Highest, EditorRayPreset::High, EditorRayPreset::Custom}) {
                        if(option == EditorRayPreset::Custom && !shown.custom.Valid()) continue;
                        const auto title = name(option);
                        if(ImGui::Selectable(title.c_str(), option == selected)) {
                            auto candidate = shown;
                            candidate.selected = option;
                            activate(candidate);
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
                const auto confirmTitle = label("render.rayPreset.captureTitle");
                if(ImGui::Button(label("render.rayPreset.capture").c_str()))
                    ImGui::OpenPopup(confirmTitle.c_str());
                if(ImGui::BeginPopupModal(confirmTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
                    ImGui::TextWrapped("%s", text.Text("render.rayPreset.captureWarning").c_str());
                    ImGui::Text(text.Text("render.rayPreset.configured").c_str(),
                                live->reflection, live->shadow, live->ddgi, live->rtgi);
                    if(ImGui::Button(label("render.rayPreset.captureConfirm").c_str())) {
                        auto candidate = shown;
                        candidate.highest = *live;
                        candidate.selected = EditorRayPreset::Highest;
                        activate(candidate);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if(ImGui::Button(label("render.rayPreset.captureCancel").c_str())) ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                const auto actual = CurrentRayBudgets(app).value_or(*live);
                ImGui::Text(text.Text("render.rayPreset.configured").c_str(),
                            actual.reflection, actual.shadow, actual.ddgi, actual.rtgi);
                const auto shadow = app.shadows_->GetSettings();
                const auto shadowTechnique = app.shadows_->GetStatistics().technique;
                const auto optics = app.optics_->GetSettings();
                const char* active = "render.rayPreset.yes";
                const char* inactive = "render.rayPreset.no";
                const auto state = [&](bool on) { return text.Text(on ? active : inactive); };
                ImGui::Text(text.Text("render.rayPreset.activity").c_str(),
                    state(optics.enabled && optics.metallicReflections).c_str(),
                    state(shadow.enabled && shadowTechnique == ShadowTechnique::RayTracing).c_str(),
                    state(ddgi.enabled && !ddgi.freeze && app.optics_->IsDDGIActive()).c_str(),
                    state(gi.enabled && app.materialRenderer_ && app.materialRenderer_->IsGlobalIlluminationActive()).c_str());
                if(ddgi.enabled) {
                    const auto effective = app.optics_->GetDDGIDrawData();
                    if(app.optics_->IsDDGIActive())
                        ImGui::Text(text.Text("render.rayPreset.ddgiLive").c_str(),
                                    effective.counts[3], app.optics_->GetDDGIFrameCount());
                    ImGui::TextWrapped("%s", text.Text("render.rayPreset.ddgiWarmup").c_str());
                }
                if(shadow.enabled && shadowTechnique == ShadowTechnique::RayTracing && !shadow.softShadow)
                    ImGui::TextUnformatted(text.Text("render.rayPreset.hardShadow").c_str());
                ImGui::TextWrapped("%s", text.Text("render.rayPreset.help").c_str());
            }
        }
        bool manualCommit = false;

        if (app.shadows_ && ImGui::CollapsingHeader(label("render.settings.shadows").c_str())) {
            const auto capabilities = app.shadows_->GetCapabilities();
            const auto statistics = app.shadows_->GetStatistics();
            ImGui::Text(text.Text("render.settings.ray_tracing_supported_s").c_str(), capabilities.SupportsRayTracing() ? text.Text("render.settings.yes").c_str() : text.Text("render.settings.no").c_str());
            const std::string tier =
                capabilities.rayTracing == RayTracingSupport::Tier1_1
                    ? text.Text("render.settings.1_1_or_higher")
                    : (capabilities.rayTracing == RayTracingSupport::Tier1_0 ? "1.0" : text.Text("render.settings.unsupported"));
            ImGui::Text(text.Text("render.settings.ray_tracing_tier_s").c_str(), tier.c_str());
            const std::string technique =
                statistics.technique == ShadowTechnique::RayTracing
                    ? text.Text(statistics.rayTracingWithNativeAlpha ? "render.settings.raytracing_native_alpha"
                        : (statistics.rayTracingWithMaskedShadowMap
                            ? "render.settings.raytracing_masked_map" : "render.settings.raytracing"))
                    : (statistics.technique == ShadowTechnique::ShadowMap ? text.Text("render.settings.shadowmap") : text.Text("render.settings.off"));
            ImGui::Text(text.Text("render.settings.current_shadow_technique_s").c_str(), technique.c_str());
            const char* reason = nullptr;
            switch (statistics.fallbackReason) {
                case ShadowFallbackReason::None: break;
                case ShadowFallbackReason::UnsupportedDevice: reason = "render.settings.shadow_fallback_gpu"; break;
                case ShadowFallbackReason::RayTracingFailure: reason = "render.settings.shadow_fallback_error"; break;
                case ShadowFallbackReason::AutoAlphaMaterials: reason = "render.settings.shadow_fallback_auto_alpha"; break;
                case ShadowFallbackReason::UnsupportedAlphaMaterials: reason = "render.settings.shadow_fallback_alpha"; break;
                case ShadowFallbackReason::NoOpaqueCasters: reason = "render.settings.shadow_fallback_opaque"; break;
            }
            if (reason) ImGui::TextWrapped("%s", text.Text(reason).c_str());
            ImGui::Text(text.Text("render.settings.blas_count_u_tlas_instances_u").c_str(), statistics.blasCount,
                        statistics.tlasInstanceCount);
            ImGui::Text(text.Text("render.settings.blas_builds_llu_tlas_builds_llu_updates_llu").c_str(),
                        static_cast<unsigned long long>(statistics.blasBuildCount),
                        static_cast<unsigned long long>(statistics.tlasBuildCount),
                        static_cast<unsigned long long>(statistics.tlasUpdateCount));
            auto settings = app.shadows_->GetSettings();
            bool changed = ImGui::Checkbox(label("render.settings.shadows_enabled").c_str(), &settings.enabled);
            int mode = static_cast<int>(settings.mode);
            const auto modeChoices = text.Text("render.settings.auto") + '\0' +
                text.Text("render.settings.raytracing") + '\0' +
                text.Text("render.settings.shadowmap") + '\0';
            if (ImGui::Combo(label("render.settings.shadow_mode").c_str(), &mode, modeChoices.c_str())) {
                settings.mode = static_cast<ShadowMode>(mode);
                changed = true;
            }
            changed |= ImGui::DragFloat(label("render.settings.ray_origin_bias").c_str(), &settings.rayOriginBias, 0.0001f, 0, 1, "%.4f");
            changed |= ImGui::DragFloat(label("render.settings.ray_tmin").c_str(), &settings.rayTMin, 0.0001f, 0, 1, "%.4f");
            changed |= ImGui::Checkbox(label("render.settings.soft_shadow").c_str(), &settings.softShadow);
            int samples = static_cast<int>(settings.sampleCount);
            if (ImGui::SliderInt(label("render.settings.sample_count").c_str(), &samples, 1, 64)) {
                settings.sampleCount = static_cast<uint32_t>(samples);
                changed = true;
            }
            manualCommit |= ImGui::IsItemDeactivatedAfterEdit();
            changed |= ImGui::DragFloat(label("render.settings.shadow_map_bias").c_str(), &settings.shadowMapBias, 0.0001f, 0, 0.1f, "%.4f");
            changed |= ImGui::DragFloat(label("render.settings.shadow_map_extent").c_str(), &settings.shadowMapExtent, 1, 1, 1000);
            changed |= ImGui::DragFloat(label("render.settings.ray_tmax").c_str(), &settings.rayTMax, 1, 1, 100000);
            int resolution = static_cast<int>(settings.shadowMapResolution);
            if (ImGui::SliderInt(label("render.settings.shadow_map_resolution").c_str(), &resolution, 128, 8192)) {
                settings.shadowMapResolution = static_cast<uint32_t>(resolution);
                changed = true;
            }
            if (changed) {
                auto result = app.shadows_->SetSettings(settings);
                if (!result) {
                    NEXUS_LOG_WARNING("Editor", result.error().GetMessageText());
                }
            }
        }

        if (ImGui::CollapsingHeader(label("render.settings.ddgi_dynamic_irradiance_field").c_str())) {
            ImGui::Checkbox(label("render.settings.freeze_ddgi").c_str(), &ddgi.freeze);
            ImGui::Text(text.Text("render.settings.probe_updates_u").c_str(), app.optics_ ? app.optics_->GetDDGIFrameCount() : 0);
            ImGui::TextUnformatted(app.optics_ && app.optics_->IsDDGIActive()
                                       ? text.Text("render.settings.ddgi_active").c_str()
                                       : text.Text("render.settings.ddgi_inactive").c_str());
            ImGui::DragFloat3(label("render.settings.ddgi_origin").c_str(), ddgi.origin.data(), .1f);
            ImGui::DragFloat3(label("render.settings.ddgi_spacing").c_str(), ddgi.spacing.data(), .05f, .05f, 100);
            int ddgiCounts[3]{static_cast<int>(ddgi.counts[0]), static_cast<int>(ddgi.counts[1]),
                              static_cast<int>(ddgi.counts[2])};
            if (ImGui::SliderInt3(label("render.settings.ddgi_counts").c_str(), ddgiCounts, 2, 16)) {
                auto edited = ddgi;
                for (size_t n = 0; n < 3; ++n) {
                    edited.counts[n] = static_cast<uint32_t>(ddgiCounts[n]);
                }
                if (edited.IsValid()) {
                    ddgi.counts = edited.counts;
                }
            }
            ImGui::TextUnformatted(text.Text("render.settings.maximum_2048_probes_256_rays_per_probe").c_str());
            int rayLevel = static_cast<int>(ddgi.raysPerProbe / 32) - 1;
            if (ImGui::SliderInt(label("render.settings.ddgi_rays_x32").c_str(), &rayLevel, 0, 7)) {
                ddgi.raysPerProbe = static_cast<uint32_t>(rayLevel + 1) * 32;
            }
            manualCommit |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SliderFloat(label("render.settings.ddgi_hysteresis").c_str(), &ddgi.hysteresis, 0, .995f);
            ImGui::SliderFloat(label("render.settings.ddgi_intensity").c_str(), &ddgi.intensity, 0, 10);
            ImGui::DragFloat(label("render.settings.ddgi_normal_bias").c_str(), &ddgi.normalBias, .001f, 0, 1);
            ImGui::DragFloat(label("render.settings.ddgi_view_bias").c_str(), &ddgi.viewBias, .001f, 0, 1);
            ImGui::DragFloat(label("render.settings.ddgi_ray_distance").c_str(), &ddgi.maxDistance, 1, 1, 1000);
            ImGui::Checkbox(label("render.settings.ddgi_relocation").c_str(), &ddgi.relocation);
            ImGui::Checkbox(label("render.settings.ddgi_multi_bounce_feedback").c_str(), &ddgi.feedback);
            ImGui::Checkbox(label("render.settings.ddgi_rotate_rays").c_str(), &ddgi.rotateRays);
            if (ImGui::Button(label("render.settings.reset_ddgi_history").c_str())) {
                ++ddgi.revision;
            }
        }

        if (ImGui::CollapsingHeader(label("render.settings.diffuse_rtgi").c_str())) {
            ImGui::Text(text.Text("render.settings.rtgi_output_last_frame_s").c_str(),
                        app.materialRenderer_ && app.materialRenderer_->IsGlobalIlluminationActive()
                            ? text.Text("render.settings.available").c_str()
                            : text.Text("render.settings.inactive_fallback").c_str());
            int giSamples = static_cast<int>(gi.samplesPerPixel), giBounces = static_cast<int>(gi.maxBounces);
            if (ImGui::SliderInt(label("render.settings.gi_samples_per_pixel").c_str(), &giSamples, 1, 64)) {
                gi.samplesPerPixel = static_cast<uint32_t>(giSamples);
            }
            manualCommit |= ImGui::IsItemDeactivatedAfterEdit();
            if (ImGui::SliderInt(label("render.settings.gi_diffuse_segments").c_str(), &giBounces, 1, 4)) {
                gi.maxBounces = static_cast<uint32_t>(giBounces);
            }
            ImGui::SliderFloat(label("render.settings.gi_intensity").c_str(), &gi.intensity, 0, 10);
        }

        if (ImGui::CollapsingHeader(label("render.settings.baked_gi_light_probes").c_str())) {
            ImGui::InputText(label("render.settings.baked_gi_cache").c_str(), app.bakedPath_.data(), app.bakedPath_.size());
            ImGui::TextWrapped("%s", app.materialRenderer_ ? app.materialRenderer_->GetBakedLightingStatus().c_str()
                                                       : text.Text("render.settings.renderer_unavailable").c_str());
            int bakeSamples = static_cast<int>(baked.samples), bakeBounces = static_cast<int>(baked.maxBounces);
            if (ImGui::SliderInt(label("render.settings.bake_samples").c_str(), &bakeSamples, 16, 4096)) {
                baked.samples = static_cast<uint32_t>(bakeSamples);
            }
            if (ImGui::SliderInt(label("render.settings.bake_bounces").c_str(), &bakeBounces, 1, 8)) {
                baked.maxBounces = static_cast<uint32_t>(bakeBounces);
            }
            int chart = baked.chartSize == 4 ? 0 : baked.chartSize == 8 ? 1 : 2;
            if (ImGui::Combo(label("render.settings.chart_resolution").c_str(), &chart,
                             "4\0"
                             "8\0"
                             "16\0")) {
                baked.chartSize = 4U << chart;
            }
            int probeCounts[3]{static_cast<int>(baked.probeCounts[0]), static_cast<int>(baked.probeCounts[1]),
                               static_cast<int>(baked.probeCounts[2])};
            if (ImGui::SliderInt3(label("render.settings.probe_counts").c_str(), probeCounts, 2, 16)) {
                for (size_t n = 0; n < 3; ++n) {
                    baked.probeCounts[n] = static_cast<uint32_t>(probeCounts[n]);
                }
            }
            ImGui::SliderFloat(label("render.settings.baked_gi_intensity").c_str(), &baked.intensity, 0, 10);
            ImGui::Checkbox(label("render.settings.automatic_probe_bounds").c_str(), &baked.automaticBounds);
            if (!baked.automaticBounds) {
                ImGui::DragFloat3(label("render.settings.probe_minimum").c_str(), baked.probeMin.data(), .1f);
                ImGui::DragFloat3(label("render.settings.probe_maximum").c_str(), baked.probeMax.data(), .1f);
            }
            if (ImGui::Button(label("render.settings.bake_and_save_cpu").c_str()) && app.materialRenderer_) {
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
            if (ImGui::Button(label("render.settings.reload_baked_gi").c_str())) {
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
            ImGui::TextUnformatted(text.Text("render.settings.cpu_bake_pauses_editing").c_str());
        }

        if (app.optics_ && ImGui::CollapsingHeader(label("render.settings.ray_traced_optics").c_str())) {
            auto settings = app.optics_->GetSettings();
            bool changed = ImGui::Checkbox(label("render.settings.reflection_transmission").c_str(), &settings.enabled);
            changed |= ImGui::Checkbox(label("render.settings.pbr_metallic_reflections").c_str(), &settings.metallicReflections);
            changed |= ImGui::Checkbox(label("render.settings.reflection_denoising").c_str(), &settings.reflectionDenoising);
            const auto timings = app.optics_->GetGpuTimings();
            if (timings.valid) {
                ImGui::Text(text.Text("render.settings.gpu_ms_as_2f_ddgi_2f_reflections_2f_filter_2f").c_str(),
                            timings.milliseconds[0], timings.milliseconds[1], timings.milliseconds[2],
                            timings.milliseconds[3]);
            }
            int reflectionSamples = static_cast<int>(settings.reflectionSamples);
            if (ImGui::SliderInt(label("render.settings.metal_reflection_samples").c_str(), &reflectionSamples, 1, 64)) {
                settings.reflectionSamples = static_cast<uint32_t>(reflectionSamples);
                changed = true;
            }
            manualCommit |= ImGui::IsItemDeactivatedAfterEdit();
            int bounces = static_cast<int>(settings.maxBounces);
            if (ImGui::SliderInt(label("render.settings.max_optical_bounces").c_str(), &bounces, 1, 12)) {
                settings.maxBounces = static_cast<uint32_t>(bounces);
                changed = true;
            }
            changed |= ImGui::DragFloat(label("render.settings.optical_ray_bias").c_str(), &settings.rayBias, 0.0001f, 0.00001f, 0.1f, "%.5f");
            changed |= ImGui::DragFloat(label("render.settings.optical_ray_distance").c_str(), &settings.rayDistance, 1, 1, 100000);
            if (changed) {
                auto result = app.optics_->SetSettings(settings);
                if (!result) {
                    NEXUS_LOG_WARNING("Optics", result.error().GetMessageText());
                }
            }
        }

        if (ImGui::CollapsingHeader(label("render.settings.environment_pbr").c_str())) {
            float ambientIntensity = app.renderScene_.ambientIrradiance[0] / 0.5f;
            ImGui::InputText(label("render.settings.hdr_image_path").c_str(), app.environmentPath_.data(), app.environmentPath_.size());
            if (ImGui::Button(label("render.settings.load_reload_hdr").c_str())) {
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
            ImGui::Checkbox(label("render.settings.ibl_enabled").c_str(), &environment.enabled);
            ImGui::DragFloat(label("render.settings.ibl_intensity").c_str(), &environment.intensity, 0.01f, 0, 100);
            ImGui::SliderAngle(label("render.settings.environment_rotation").c_str(), &environment.rotation, -180, 180);
            ImGui::Checkbox(label("render.settings.legacy_half_lambert").c_str(), &environment.legacyHalfLambert);
            int lightingDebug = static_cast<int>(environment.debugMode);
            const auto lightingDebugChoices = text.Text("render.settings.final_lighting") + '\0' +
                text.Text("render.settings.direct_lighting_only") + '\0' +
                text.Text("render.settings.indirect_lighting_only") + '\0' +
                text.Text("render.settings.diffuse_ibl_only") + '\0' +
                text.Text("render.settings.specular_ibl_only") + '\0' +
                text.Text("render.settings.base_color") + '\0' +
                text.Text("render.settings.metallic") + '\0' +
                text.Text("render.settings.roughness") + '\0' +
                text.Text("render.settings.surface_normal") + '\0' +
                text.Text("render.settings.ao") + '\0' +
                text.Text("render.settings.emissive") + '\0' +
                text.Text("render.settings.diffuse_gi_only") + '\0';
            if (ImGui::Combo(
                    label("render.settings.lighting_view").c_str(), &lightingDebug, lightingDebugChoices.c_str())) {
                environment.debugMode = static_cast<LightingDebugMode>(lightingDebug);
            }
            if (ImGui::SliderFloat(label("render.settings.fallback_sky_intensity").c_str(), &ambientIntensity, 0.0f, 10.0f)) {
                app.renderScene_.ambientIrradiance = {0.5f * ambientIntensity, 0.6f * ambientIntensity,
                                                  0.8f * ambientIntensity};
            }
        }

        if (app.graphicsSystem_ && ImGui::CollapsingHeader(label("render.settings.post_processing").c_str())) {
            auto settings = app.graphicsSystem_->GetPostProcessSettings();
            int mapper = static_cast<int>(settings.GetEffectiveToneMapper());
            const auto mapperChoices = text.Text("render.settings.linear_clamp") + '\0' +
                text.Text("render.settings.aces_fitted") + '\0' +
                text.Text("render.settings.pbr_neutral") + '\0';
            bool changed = ImGui::Combo(label("render.settings.tone_mapping").c_str(), &mapper, mapperChoices.c_str());
            if (changed) {
                settings.toneMapper = static_cast<ToneMapper>(mapper);
                settings.filmicEnabled = true;
            }
            changed |= ImGui::Checkbox(label("render.settings.anti_aliasing_fxaa").c_str(), &settings.antiAliasingEnabled);
            changed |= ImGui::SliderFloat(label("render.settings.exposure_ev").c_str(), &settings.exposureEV, -10, 10);
            changed |= ImGui::Checkbox(label("render.settings.bloom").c_str(), &settings.bloomEnabled);
            changed |= ImGui::SliderFloat(label("render.settings.bloom_intensity").c_str(), &settings.bloomIntensity, 0, 2);
            changed |= ImGui::DragFloat(label("render.settings.bloom_threshold_linear").c_str(), &settings.bloomThreshold, 0.05f, 0, 100);
            changed |= ImGui::SliderFloat(label("render.settings.bloom_soft_knee").c_str(), &settings.bloomSoftKnee, 0, 1);
            changed |= ImGui::DragFloat3(label("render.settings.white_balance_rgb").c_str(), settings.whiteBalance.data(), 0.01f, 0.01f, 16);
            changed |= ImGui::SliderFloat(label("render.settings.saturation").c_str(), &settings.saturation, 0, 4);
            changed |= ImGui::SliderFloat(label("render.settings.contrast").c_str(), &settings.contrast, 0.01f, 4);
            changed |= ImGui::SliderFloat(label("render.settings.grading_gamma").c_str(), &settings.gamma, 0.01f, 4);
            changed |= ImGui::DragFloat3(label("render.settings.gain").c_str(), settings.gain.data(), 0.01f, 0, 16);
            changed |= ImGui::DragFloat3(label("render.settings.offset").c_str(), settings.offset.data(), 0.001f, -16, 16);
            if (ImGui::Button(label("render.settings.reset_post_processing").c_str())) {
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

        if (app.materialRenderer_ && ImGui::CollapsingHeader(label("render.settings.render_visibility").c_str())) {
            auto& settings = app.materialRenderer_->GetVisibilitySettings();
            ImGui::Checkbox(label("render.settings.object_frustum").c_str(), &settings.frustum);
            ImGui::DragFloat(label("render.settings.max_cull_distance").c_str(), &settings.maxDistance, 1.f, 0.f, 100000.f, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox(label("render.settings.show_culling_bounds").c_str(), &settings.showBounds);
            if (settings.showBounds) ImGui::TextWrapped("%s", text.Text("render.settings.culling_bounds_legend").c_str());
            const auto& stats = app.materialRenderer_->GetVisibilityStatistics();
            const auto value = [](uint64_t count) { return static_cast<unsigned long long>(count); };
            const float culledPercent = stats.candidates ? static_cast<float>(
                100.0 * double(stats.frustumRejected + stats.distanceRejected) / double(stats.candidates)) : 0.f;
            ImGui::Text(text.Text("render.settings.culling_objects").c_str(), value(stats.candidates), value(stats.visible), value(stats.submitted), culledPercent);
            ImGui::Text(text.Text("render.settings.culling_reasons").c_str(), value(stats.frustumRejected), value(stats.distanceRejected), value(stats.withoutBounds));
            ImGui::Text(text.Text("render.settings.culling_draws").c_str(), value(stats.drawCommands), value(stats.meshDispatches), value(stats.submittedTriangles));
            if (app.shadows_) {
                const auto shadow = app.shadows_->GetStatistics();
                const auto report = [&](const char* labelKey, const ShadowVisibilityStatistics& p) {
                    ImGui::Text(text.Text("render.settings.culling_shadow_draws").c_str(), text.Text(labelKey).c_str(),
                        value(p.meshCandidates), value(p.meshesRejected), value(p.drawCommands), value(p.submittedTriangles));
                };
                report("render.settings.culling_receivers", shadow.receivers);
                report("render.settings.culling_casters", shadow.casters);
            }
        }

        if (app.materialRenderer_ && ImGui::CollapsingHeader(label("render.settings.mesh_shader").c_str())) {
            const bool available = app.materialRenderer_->AreMeshShadersAvailable();
            ImGui::TextUnformatted(available ? text.Text("render.settings.mesh_shader_tier_1_pipeline_ready").c_str()
                                             : text.Text("render.settings.mesh_shader_unavailable_traditional_rendering").c_str());
            ImGui::BeginDisabled(!available);
            auto &settings = app.materialRenderer_->GetMeshletSettings();
            ImGui::Checkbox(label("render.settings.use_mesh_shader").c_str(), &settings.enabled);
            ImGui::Checkbox(label("render.settings.enable_meshlet_culling").c_str(), &settings.enableCulling);
            int mode = static_cast<int>(settings.visualization);
            const auto modeChoices = text.Text("render.settings.normal") + '\0' +
                text.Text("render.settings.meshlet_color") + '\0' +
                text.Text("render.settings.culling_result") + '\0' +
                text.Text("render.settings.meshlet_cull_game_camera") + '\0';
            if (ImGui::Combo(label("render.settings.debug_visualization").c_str(), &mode, modeChoices.c_str())) {
                settings.visualization = static_cast<MeshletVisualization>(mode);
            }
            if (available && settings.enabled && UsesGameCameraForMeshletDebug(settings.visualization)) {
                const char* status = !app.renderScene_.meshletDebugGameViewProjection
                    ? "render.settings.meshlet_game_camera_missing"
                    : settings.visualization == MeshletVisualization::CullingResult
                        ? "render.settings.meshlet_game_camera_result" : "render.settings.meshlet_game_camera_hide";
                ImGui::TextWrapped("%s", text.Text(status).c_str());
                ImGui::TextWrapped("%s", text.Text("render.settings.meshlet_game_camera_scope").c_str());
            }
            ImGui::EndDisabled();
        }
        // Slider changes affect rendering immediately, but drag frames never do synchronous project file I/O.
        if(app.workspace_ && manualCommit) {
            if(const auto live = CurrentRayBudgets(app)) {
                const auto previous = app.workspace_->EditorPreferences().rayQualityPreset;
                const auto manual = previous.WithManual(*live);
                if(manual != previous && !app.workspace_->SaveRayQualityPreset(manual)) {
                    if(const auto saved = previous.Selected()) static_cast<void>(ApplyRayBudgets(app, *saved));
                    app.workspace_->Report(std::unexpected(Error(ErrorCategory::FileSystem, 150, text.Text("settings.saveFailed"))));
                }
            }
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
