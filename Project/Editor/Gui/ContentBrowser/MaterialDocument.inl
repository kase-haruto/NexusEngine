void DrawMaterialDocument(const EditorContext& context, ContentBrowserServices& service,
    const std::filesystem::path& file, MaterialEditorLayout* layout = nullptr) {
    const bool editorPanel = layout != nullptr;
    const bool instance = file.extension() == ".nxmatinstance";
    if (!instance && file.extension() != ".nxmat") {
        return;
    }
    const auto owner = service.RootFor(file);
    if (!owner) {
        return;
    }
    const auto& source = service.roots[*owner];
    const bool readOnly = source.readOnly || source.id != "Content";
    std::filesystem::path project, engine;
    for (const auto& root : service.roots) {
        if (root.id == "Content") {
            project = root.catalog->Root();
        } else if (root.id == "Engine") {
            engine = root.catalog->Root();
        }
    }
    const auto relative = (source.engine ? "engine://" : "") +
        AssetCatalog::Utf8(file.lexically_relative(source.catalog->Root()));
    const auto captureDefaults = [&](MaterialInspectorDocument& document) {
        const auto resolved = LoadMaterialAsset(project, engine, relative);
        if (resolved) {
            document.savedPreview = *resolved;
        } else {
            document.error = resolved.error().GetMessageText();
        }
        // Overrideの無効化後に同じ編集値が見えないよう、入力欄の既定値は親またはTemplateから解決する。
        auto defaults = document.saved;
        defaults.erase("parameters");
        defaults.erase("graph");
        if (const auto inherited = EvaluateMaterialDraft(project, engine, relative, defaults.dump())) {
            document.effective = *inherited;
        }
    };
    auto& document = service.materialDocuments[file];
    const auto reload = [&] {
        document = std::make_shared<MaterialInspectorDocument>();
        try {
            if (std::filesystem::file_size(file) > 65536) {
                document->error = "Material documents are limited to 64 KiB.";
                return;
            }
            std::ifstream input(NativeFilePath(file), std::ios::binary);
            document->original.assign(std::istreambuf_iterator<char>(input), {});
            document->versioned = Json::parse(document->original);
            if (!document->versioned.is_object() || document->versioned.at("version") != 1) {
                document->versioned = nullptr;
                document->error = "Unsupported material schema.";
                return;
            }
            document->saved = document->versioned;
            captureDefaults(*document);
        } catch (const std::exception& error) {
            document->versioned = nullptr;
            document->error = error.what();
        }
    };
    if (!document) {
        reload();
    }
    ImGui::PushID("MaterialDocument");
    const bool editable = !readOnly && !context.session.IsPlaying();
    const auto save = [&] {
        const auto& asset = document->versioned;
        const auto next = asset.dump(2) + "\n";
        const auto before = document->original;
        const auto changed = service.materialSaved;
        const auto revision = service.fileRevision;
        const auto write = [project, engine, file, changed, revision](const std::string& data, const std::string& previous) {
            auto result = SaveMaterialAsset(project, engine, file, data, &previous);
            if (result) {
                ++*revision;
                if (changed) {
                    changed();
                }
            }
            return result;
        };
        const auto result = write(next, before);
        if (result) {
            // 材質の編集履歴は文書自身が保持する。保存でSceneやPrefabのDirtyを進めない。
            service.ApplyMaterialDraft(file, std::nullopt);
            document->original = next;
            document->saved = asset;
            document->error.clear();
            captureDefaults(*document);
        } else {
            document->error = result.error().GetMessageText();
        }
    };
    const bool dirty = document->versioned != document->saved;
    bool apply = false;
    bool compile = false;
    const auto restore = [&](auto& from, auto& to) {
        if (editable && !from.empty()) {
            to.push_back(std::move(document->versioned));
            document->versioned = std::move(from.back());
            from.pop_back();
            document->graphEditor.reset();
            document->selection.clear();
            document->editing = false;
        }
    };
    const auto requestReload = [&] {
        if (dirty) {
            ImGui::OpenPopup("Discard Material Edits");
        } else {
            reload();
        }
    };
    bool reloadRequested = false;
    if (editorPanel) {
        const auto name = AssetCatalog::Utf8(file.filename()) + (dirty ? " *" : "");
        EditorInlineIcon("asset_material");
        ImGui::TextUnformatted(name.c_str());
        if (readOnly && !context.session.IsPlaying() && ImGui::Button("Duplicate to Project")) {
            // 新規ファイルだけを作成する。元のIDやsidecarは複製せずProjectの登録処理に委ねる。
            const auto target = UniqueMaterialCopy(project / file.filename(), file.extension().wstring());
            const auto copied = SaveMaterialAsset(project, engine, target, document->versioned.dump(2) + "\n");
            if (copied) {
                ++*service.fileRevision;
                service.materialEditorFile = target;
                service.revealAsset = target;
            } else {
                document->error = copied.error().GetMessageText();
            }
        }
        const bool hasGraph = !instance && document->versioned.contains("graph");
        const bool shortcuts = IsMaterialEditorFocused() && !ImGui::GetIO().WantTextInput &&
            !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
        const bool validEdit = editable && dirty && document->versioned.is_object();
        ImGui::BeginDisabled(!validEdit);
        const bool savePressed = MaterialToolbarButton("save", "Save") || service.saveAndClose == file;
        if (service.saveAndClose == file) {
            service.saveAndClose.clear();
        }
        if (validEdit && (savePressed || (shortcuts && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)))) {
            save();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || document->undo.empty());
        const bool undo = EditorIconButton("edit.undo", "Undo");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || document->redo.empty());
        const bool redo = EditorIconButton("edit.redo", "Redo");
        ImGui::EndDisabled();
        if (undo || (shortcuts && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z))) {
            restore(document->undo, document->redo);
        }
        if (redo || (shortcuts && (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y) ||
            ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)))) {
            restore(document->redo, document->undo);
        }
        const auto placeTool = [](float width) {
            if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <=
                ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) {
                ImGui::SameLine();
            }
        };
        if (hasGraph) {
            placeTool(ImGui::CalcTextSize("Compile").x + ImGui::GetFrameHeight() * 2);
            ImGui::BeginDisabled(!editable || document->graphCompile.valid());
            compile = MaterialToolbarButton("asset_shader", "Compile");
            ImGui::EndDisabled();
        }
        placeTool(ImGui::GetFrameHeight() * 2);
        if (EditorIconButton("settings", "Material actions")) {
            ImGui::OpenPopup("Material actions");
        }
        if (ImGui::BeginPopup("Material actions")) {
            apply = ImGui::MenuItem("Apply draft", nullptr, false, validEdit);
            reloadRequested = ImGui::MenuItem("Reload material");
            if (hasGraph) {
                ImGui::MenuItem("Auto Compile", nullptr, &document->autoCompile, editable);
            }
            ImGui::EndPopup();
        }
        placeTool(ImGui::GetFrameHeight() * 2);
        DrawMaterialLayoutMenu(*layout, service.settings);
    } else {
        reloadRequested = ImGui::Button(context.text.Text("material.reload").c_str());
    }
    if (reloadRequested) {
        requestReload();
    }
    if (ImGui::BeginPopupModal("Discard Material Edits", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Reload the saved material and discard pending edits?");
        if (ImGui::Button("Reload")) {
            service.ApplyMaterialDraft(file, std::nullopt);
            reload();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    auto& asset = document->versioned;
    const auto beforeEdit = editable ? asset : Json{};
    bool refreshPreview = false;
    const auto drawPreview = [&] {
        ImGui::SeparatorText("Preview");
        const auto image = context.viewport && !service.materialPreviewRequest.empty() &&
            service.materialPreviewRendered == service.materialPreviewRequest ?
            context.viewport->CameraPreviewImage() : std::nullopt;
        const auto texture = image && image->IsValid() ? static_cast<ImTextureID>(image->nativeId) : ImTextureID{};
        const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
        const auto focusPreview = [&] {
            FocusPreviewOrbit(service.materialPreviewDistance, service.materialPreviewPan, 1.f);
            service.materialPreviewCameraPosition = {};
            service.materialPreviewCameraRotation = {};
        };
        if (DrawPreviewOrbitSurface(texture, {width, width * 9.f / 16.f},
            service.materialPreviewShape == 3 && service.materialPreviewModel.empty() ? "Select a model" :
                service.previewFailure.empty() ? context.text.Text("viewport.previewPending") : "Preview unavailable",
            service.materialPreviewYaw, service.materialPreviewPitch,
            service.materialPreviewDistance, service.materialPreviewPan, .4f, 3.f)) {
            focusPreview();
        }
        constexpr const char* shapes[]{"Sphere", "Cube", "Plane", "Model", "Cylinder"};
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::Combo("##PreviewShape", &service.materialPreviewShape, shapes, IM_ARRAYSIZE(shapes));
        if (service.materialPreviewShape == 3 && service.materialPreviewModel.empty()) {
            ImGui::TextWrapped("Select a model to preview.");
        } else if (!service.previewFailure.empty()) {
            ImGui::TextWrapped("%s", service.previewFailure.c_str());
            if (ImGui::Button("Retry preview")) {
                service.retryPreview = true;
            }
        }
        if (service.materialPreviewShape == 3 && context.assets) {
            PropertyDescriptor descriptor;
            descriptor.kind = PropertyKind::MeshAsset;
            PropertyValue model = service.materialPreviewModel;
            ImGui::PushID("MaterialPreviewModel");
            context.assets->Draw({.label = "Preview Model"}, model, descriptor, context.text, {}, -1);
            ImGui::PopID();
            service.materialPreviewModel = std::get<std::string>(std::move(model));
        }
        constexpr const char* modes[]{"Lit", "Base Color", "Roughness", "Metallic", "World Normal", "Emissive", "Ambient Occlusion", "UV Checker"};
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::Combo("##PreviewChannel", &service.materialPreviewChannel, modes, IM_ARRAYSIZE(modes));
        if (EditorIconButton("window.reset", "Focus Model (F)")) {
            focusPreview();
        }
        ImGui::SameLine();
        if (EditorIconButton("settings", "Preview Options")) {
            ImGui::OpenPopup("Preview Options");
        }
        if (ImGui::BeginPopup("Preview Options")) {
            ImGui::SliderFloat("Model Scale", &service.materialPreviewScale, .01f, 50.f, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::BeginDisabled(!editable);
            ImGui::Checkbox("Auto Apply", &document->autoApply);
            ImGui::EndDisabled();
            ImGui::Checkbox("Live Preview", &document->livePreview);
            ImGui::Checkbox("Compare Saved", &document->compareSaved);
            ImGui::BeginDisabled(document->livePreview || service.materialPreviewRequest.empty());
            refreshPreview = ImGui::Button("Refresh Preview");
            ImGui::EndDisabled();
            if (ImGui::Button("Reset Camera Angle")) {
                focusPreview();
                service.materialPreviewYaw = 0.f;
                service.materialPreviewPitch = 0.f;
            }
            float zoom = 1.f / service.materialPreviewDistance;
            if (ImGui::SliderFloat("Zoom", &zoom, .6f, 1.6f, "%.2fx")) {
                service.materialPreviewDistance = 1.f / zoom;
            }
            ImGui::SliderFloat3("Camera Position", service.materialPreviewCameraPosition.data(), -50, 50);
            ImGui::SliderFloat3("Camera Rotation", service.materialPreviewCameraRotation.data(), -3.14159f, 3.14159f, "%.2f rad");
            ImGui::SliderFloat3("Object Position", service.materialPreviewPosition.data(), -50, 50);
            ImGui::SliderFloat3("Object Rotation", service.materialPreviewRotation.data(), -3.14159f, 3.14159f, "%.2f rad");
            ImGui::SliderFloat3("Light Direction", service.materialPreviewLight.data(), -1, 1);
            ImGui::SliderFloat("Light Intensity", &service.materialPreviewLightIntensity, 0, 12);
            ImGui::SliderFloat("Exposure", &service.materialPreviewExposure, -10, 10, "%.2f EV");
            ImGui::SliderFloat("Ambient Light", &service.materialPreviewAmbient, 0, 4);
            ImGui::Checkbox("Play Time", &service.materialPreviewPlaying);
            ImGui::SliderFloat("Time", &service.materialPreviewTime, 0, 300, "%.2f s");
            ImGui::SliderFloat("Playback Speed", &service.materialPreviewSpeed, .1f, 4);
            ImGui::EndPopup();
        }
        if (document->compareSaved) {
            ImGui::TextDisabled("Saved (left) / Draft (right)");
        }
        if (document->previewNode) {
            ImGui::Text("Node %d", document->previewNode);
            ImGui::SameLine();
            if (ImGui::SmallButton("Show Material")) document->previewNode = 0;
        }
    };
    const auto drawSettings = [&] {
        if (asset.is_object()) {
            const auto& effective = document->effective;
            ImGui::BeginDisabled(!editable);
            const bool hadParameters = asset.contains("parameters");
            if (!asset.contains("parameters") || !asset["parameters"].is_object()) {
                asset["parameters"] = Json::object();
            }
            auto& values = asset["parameters"];
            if (instance) {
                if (const auto parent = asset.find("parent"); parent != asset.end() && parent->is_string()) {
                    ImGui::TextWrapped("%s", parent->get_ref<const std::string&>().c_str());
                }
            } else {
                const auto field = asset.find("template");
                const auto shader = field != asset.end() && field->is_string() ? field->get<std::string>() : std::string{};
                if (editorPanel) {
                    ImGui::TextWrapped("%s", context.text.Text("material.template").c_str());
                    ImGui::SetNextItemWidth(-FLT_MIN);
                }
                const auto templateLabel = editorPanel ? "##Template" : context.text.Text("material.template");
                if (ImGui::BeginCombo(templateLabel.c_str(), shader.c_str())) {
                    for (const char* choice : {"StandardPBR", "Blockout", "Unlit", "Emissive", "Transparent"}) {
                        if (ImGui::Selectable(choice, shader == choice)) {
                            asset["template"] = choice;
                        }
                    }
                    ImGui::EndCombo();
                }
                if (editable && MaterialToolbarButton("save_all", "Save as Template")) {
                    try {
                        const auto candidate = UniqueMaterialCopy(file, L".nxmattemplate");
                        const Json materialTemplate{{"version", 1}, {"name", AssetCatalog::Utf8(file.stem())},
                            {"category", "Material"}, {"description", ""}, {"material", asset}};
                        const auto contents = materialTemplate.dump(2) + "\n";
                        if (contents.size() > 65536) throw std::runtime_error("Material Template exceeds 64 KiB.");
                        const auto saved = WriteFileAtomically(candidate, contents);
                        if (!saved) throw std::runtime_error(saved.error().GetMessageText());
                        source.catalog->Refresh();
                        service.revealAsset = candidate;
                        document->error.clear();
                    } catch (const std::exception& error) {
                        document->error = error.what();
                    }
                }
            }
            const auto overrideValue = [&](const char* key, const auto& inherited) {
                bool overridden = values.contains(key);
                if (instance) {
                    if (ImGui::Checkbox(context.text.Text("material.override").c_str(), &overridden)) {
                        if (overridden) {
                            values[key] = inherited;
                        } else {
                            values.erase(key);
                        }
                    }
                    ImGui::SameLine();
                }
                return !instance || overridden;
            };
            const auto* publicValues = instance ? &effective.publicValues :
                document->savedPreview ? &document->savedPreview->publicValues : nullptr;
            if (publicValues && !publicValues->empty() && ImGui::CollapsingHeader("Graph Parameter Values", ImGuiTreeNodeFlags_DefaultOpen)) {
                auto graphValues = values.value("graphValues", Json::object());
                if (!graphValues.is_object()) {
                    graphValues = Json::object();
                }
                bool changed = false;
                std::string group;
                for (const auto& parameter : *publicValues) {
                    if (instance ? !parameter.exposeToInstance : !parameter.exposeToParameters) {
                        continue;
                    }
                    if (group != parameter.group) {
                        group = parameter.group;
                        ImGui::SeparatorText(group.c_str());
                    }
                    const auto caption = parameter.unit.empty() ? parameter.label : parameter.label + " (" + parameter.unit + ")";
                    const float low = parameter.minimum.value_or(0.f), high = parameter.maximum.value_or(0.f);
                    ImGui::PushID(parameter.id.c_str());
                    bool overridden = graphValues.contains(parameter.id);
                    if (ImGui::Checkbox("Override", &overridden)) {
                        if (overridden) {
                            std::visit([&](const auto& value) { graphValues[parameter.id] = value; }, parameter.value);
                        } else {
                            graphValues.erase(parameter.id);
                        }
                        changed = true;
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(!overridden);
                    std::visit([&](auto value) {
                        using Value = decltype(value);
                        const auto authored = graphValues.find(parameter.id);
                        if constexpr (std::is_same_v<Value, float>) {
                            if (authored != graphValues.end() && authored->is_number()) {
                                value = authored->get<float>();
                            }
                            if (ImGui::DragFloat(caption.c_str(), &value, .01f, low, high)) {
                                graphValues[parameter.id] = value;
                                changed = true;
                            }
                        } else if constexpr (std::is_same_v<Value, bool>) {
                            if (authored != graphValues.end() && authored->is_boolean()) value = authored->get<bool>();
                            if (ImGui::Checkbox(caption.c_str(), &value)) {
                                graphValues[parameter.id] = value;
                                changed = true;
                            }
                        } else if constexpr (std::is_same_v<Value, std::string>) {
                            if (authored != graphValues.end() && authored->is_string()) {
                                value = authored->get<std::string>();
                            }
                            if (ImGui::InputText(caption.c_str(), &value)) {
                                graphValues[parameter.id] = std::move(value);
                                changed = true;
                            }
                        } else {
                            if (authored != graphValues.end() && authored->is_array() && authored->size() == value.size() &&
                                std::ranges::all_of(*authored, [](const auto& item) { return item.is_number(); })) {
                                value = authored->get<Value>();
                            }
                            const bool edited = parameter.type == "Color" ? ImGui::ColorEdit4(caption.c_str(), value.data()) :
                                ImGui::DragScalarN(caption.c_str(), ImGuiDataType_Float, value.data(), static_cast<int>(value.size()), .01f, &low, &high);
                            if (edited) {
                                graphValues[parameter.id] = value;
                                changed = true;
                            }
                        }
                    }, parameter.value);
                    if (!parameter.description.empty()) {
                        ImGui::SetItemTooltip("%s", parameter.description.c_str());
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                if (changed) {
                    if (graphValues.empty()) {
                        values.erase("graphValues");
                    } else {
                        values["graphValues"] = std::move(graphValues);
                    }
                }
            }
            const auto scalar = [&](const char* key, const char* label, float inherited, float low, float high) {
                ImGui::PushID(key);
                const bool editable = overrideValue(key, inherited);
                ImGui::BeginDisabled(!editable);
                float value = inherited;
                if (const auto field = values.find(key); field != values.end() && field->is_number()) {
                    value = field->get<float>();
                }
                const auto caption = MaterialFieldLabel(context.text.Text(label), "Value", editorPanel);
                if (ImGui::DragFloat(caption.c_str(), &value, .01f, low, high, "%.3f",
                                     ImGuiSliderFlags_AlwaysClamp)) {
                    values[key] = value;
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            };
            const char* inheritedMode = effective.alphaBlend ? "Blend" : (effective.alphaCutoff >= 0 ? "Mask" : "Opaque");
            const auto modeField = values.find("alphaMode");
            auto alphaMode = modeField != values.end() && modeField->is_string() ? modeField->get<std::string>() : inheritedMode;
            ImGui::PushID("alphaMode");
            ImGui::BeginDisabled(!overrideValue("alphaMode", inheritedMode));
            if (ImGui::BeginCombo(context.text.Text("material.alphaMode").c_str(), alphaMode.c_str())) {
                for (const char* choice : {"Opaque", "Mask", "Blend"}) {
                    if (ImGui::Selectable(choice, alphaMode == choice)) {
                        values["alphaMode"] = choice;
                        alphaMode = choice;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
            if (alphaMode == "Mask") {
                scalar("alphaCutoff", "material.alphaCutoff", effective.alphaCutoff >= 0 ? effective.alphaCutoff : 0.5f, 0, 1);
            }
            scalar("metallic", "material.metallic", effective.surface.metallic, 0, 1);
            scalar("roughness", "material.roughness", effective.surface.roughness, 0, 1);
            scalar("normalScale", "material.normalScale", effective.surface.normalScale, 0, 16);
            scalar("occlusionStrength", "material.occlusion", effective.surface.occlusionStrength, 0, 1);
            constexpr std::array projectionModes{"MeshUV", "WorldAligned", "ObjectAligned"};
            constexpr std::array projectionNames{"Mesh UV", "World Aligned", "Object Aligned"};
            const float tile = values.contains("worldTileSize") && values["worldTileSize"].is_number() ?
                values["worldTileSize"].get<float>() : effective.worldTileSize;
            const std::string defaultProjection = tile <= 0.f ? projectionModes[0] :
                projectionModes[effective.objectAligned ? 2 : 1];
            const auto mode = values.find("projectionMode");
            auto selectedProjection = mode != values.end() && mode->is_string() ? mode->get<std::string>() : defaultProjection;
            ImGui::PushID("projectionMode");
            ImGui::BeginDisabled(!overrideValue("projectionMode", defaultProjection));
            if (ImGui::BeginCombo("Projection", selectedProjection.c_str())) {
                for (size_t index = 0; index < projectionModes.size(); ++index) {
                    if (ImGui::Selectable(projectionNames[index], selectedProjection == projectionModes[index])) {
                        selectedProjection = projectionModes[index];
                        values["projectionMode"] = selectedProjection;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::PopID();
            if (selectedProjection != projectionModes[0]) {
                scalar("worldTileSize", "material.worldTileSize", effective.worldTileSize > 0.f ?
                    effective.worldTileSize : 1.f, .001f, 10000);
                scalar("projectionSharpness", "material.projectionSharpness", effective.projectionSharpness, 1, 32);
            }
            ImGui::PushID("baseColor");
            auto color = effective.surface.baseColor;
            const bool colorEditable = overrideValue("baseColor", color);
            if (const auto field = values.find("baseColor"); field != values.end() && field->is_array() &&
                field->size() == color.size() && std::ranges::all_of(*field, [](const auto& channel) {
                    return channel.is_number();
                })) {
                color = field->get<std::array<float, 4>>();
            }
            ImGui::BeginDisabled(!colorEditable);
            const auto colorLabel = MaterialFieldLabel(context.text.Text("material.baseColor"), "Color", editorPanel);
            if (ImGui::ColorEdit4(colorLabel.c_str(), color.data(), editorPanel ? ImGuiColorEditFlags_NoInputs : 0)) {
                values["baseColor"] = color;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
            if (!editorPanel || ImGui::CollapsingHeader("Textures")) {
                const auto texturePicker = [&](const char* key, const std::string& inherited, const std::string& label) {
                    ImGui::PushID(key);
                    const bool textureEditable = overrideValue(key, inherited);
                    ImGui::BeginDisabled(!textureEditable);
                    if (context.assets) {
                        std::string reference = inherited;
                        if (const auto field = values.find(key); field != values.end() && field->is_string()) {
                            reference = field->get<std::string>();
                        }
                        PropertyValue value = reference;
                        PropertyDescriptor descriptor;
                        descriptor.kind = PropertyKind::TextureAsset;
                        context.assets->Draw({.label = label}, value, descriptor, context.text, {}, -1);
                        if (const auto& edited = std::get<std::string>(value); edited != reference) {
                            values[key] = edited;
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                };
                ImGui::PushID("TextureSet");
                const auto set = values.find("textureSet");
                std::string setReference = set != values.end() && set->is_string() ? set->get<std::string>() : "";
                if (SearchBar("SetReference", setReference, "PBR Texture Set reference (.nxpbrset)")) {
                    values["textureSet"] = setReference;
                }
                ImGui::PopID();
                texturePicker("baseColorTexture", effective.baseColorTexture, context.text.Text("property.baseColorTexture"));
                constexpr std::array labels{"Metallic / Roughness", "Normal", "Emissive", "Ambient Occlusion"};
                for (size_t index = 0; index < kMaterialTextureKeys.size(); ++index) {
                    texturePicker(kMaterialTextureKeys[index], effective.textureMaps.references[index], labels[index]);
                }
                constexpr std::array channelKeys{"metallicChannel", "roughnessChannel", "occlusionChannel"};
                constexpr std::array channelLabels{"Metallic Channel", "Roughness Channel", "Occlusion Channel"};
                for (uint32_t index = 0; index < channelKeys.size(); ++index) {
                    const char* key = channelKeys[index];
                    const int inherited = (effective.textureMaps.channels >> (index * 2)) & 3;
                    ImGui::PushID(key);
                    ImGui::BeginDisabled(!overrideValue(key, inherited));
                    const auto field = values.find(key);
                    int channel = field != values.end() && field->is_number_integer() ? field->get<int>() : inherited;
                    if (ImGui::Combo(channelLabels[index], &channel, "R\0G\0B\0A\0")) {
                        values[key] = channel;
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
            }
            if (!hadParameters && values.empty()) {
                asset.erase("parameters");
            }
            if (!editorPanel && ImGui::Button(context.text.Text("cb.saveAsset").c_str())) {
                save();
            }
            ImGui::EndDisabled();
        }
    };
    const auto createGraphCopy = [&] {
        auto copy = asset;
        if (!copy.contains("graph")) {
            copy["graph"] = MakeParameterGraph();
        }
        const auto stem = file.stem().wstring() + L"_Graph";
        for (int suffix = 1; suffix < 10000; ++suffix) {
            const auto target = file.parent_path() / (stem + std::to_wstring(suffix) + L".nxmat");
            if (std::filesystem::exists(target)) {
                continue;
            }
            const auto written = SaveMaterialAsset(project, engine, target, copy.dump(2) + "\n");
            if (!written) {
                document->error = written.error().GetMessageText();
                break;
            }
            const auto identity = source.catalog->StableReference(target);
            if (!identity) {
                document->error = identity.error().GetMessageText();
                break;
            }
            source.catalog->Refresh();
            service.revealAsset = target;
            service.materialEditorFile = target;
            break;
        }
    };
    const auto drawSide = [&](bool left) {
        if (left) {
            drawPreview();
            if (ImGui::CollapsingHeader(instance ? "Instance Settings" : "Material Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::PushItemWidth(-std::min(125.f, ImGui::GetContentRegionAvail().x * .48f));
                drawSettings();
                ImGui::PopItemWidth();
            }
        } else if (ImGui::BeginTabBar("MaterialDetails")) {
            for (int tab = 0; tab < 3; ++tab) {
                constexpr const char* tabs[]{"Details", "Parameters", "Functions"};
                const bool compact = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 16.f;
                const auto* label = tab == 1 ? (compact ? "Params###Parameters" : "Parameters###Parameters") : tabs[tab];
                if (ImGui::BeginTabItem(label)) {
                    ImGui::PushItemWidth(-std::min(125.f, ImGui::GetContentRegionAvail().x * .48f));
                    ImGui::BeginDisabled(!editable);
                    if (tab == 0) {
                        DrawMaterialNodeDetails(*document);
                    } else {
                        DrawMaterialLibrary(*document, tab == 2, tab == 1);
                    }
                    ImGui::EndDisabled();
                    ImGui::PopItemWidth();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
    };
    if (editorPanel) {
        const auto available = ImGui::GetContentRegionAvail();
        const float height = std::max(1.f, available.y - ImGui::GetFrameHeightWithSpacing());
        const float gutter = 6.f * ImGui::GetStyle().FontScaleDpi;
        const float sideMin = ImGui::GetFontSize() * 10.5f;
        const float graphMin = ImGui::GetFontSize() * 16.f;
        const bool showLeft = !layout->maximized && layout->preview && available.x >= sideMin + graphMin + gutter;
        const bool showRight = !instance && !layout->maximized && layout->details &&
            available.x >= (showLeft ? 2 : 1) * (sideMin + gutter) + graphMin;
        const float sideBudget = available.x - graphMin - gutter * (static_cast<int>(showLeft) + static_cast<int>(showRight));
        const float left = showLeft ? std::clamp(available.x * (showRight ? layout->left : layout->focusLeft),
            sideMin, sideBudget - (showRight ? sideMin : 0)) : 0.f;
        const float right = showRight ? std::clamp(available.x * layout->right, sideMin, sideBudget - left) : 0.f;
        if (showLeft) {
            if (ImGui::BeginChild("MaterialPreviewSettings", {left, height}, ImGuiChildFlags_Borders)) {
                drawSide(true);
            }
            ImGui::EndChild();
            auto& fraction = showRight ? layout->left : layout->focusLeft;
            DrawMaterialSplitter("Preview Divider", gutter, height, available.x, 1.f, left,
                sideMin, sideBudget - right, fraction);
        }
        const float graphWidth = std::max(1.f, available.x - left - right -
            gutter * (static_cast<int>(showLeft) + static_cast<int>(showRight)));
        if (ImGui::BeginChild("MaterialGraphPane", {graphWidth, height}, ImGuiChildFlags_Borders,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::TextUnformatted(instance ? "Material Instance" : "Material Graph");
            const auto popupButton = [](const char* icon, const char* label) {
                if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + ImGui::GetFrameHeight() <=
                    ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) {
                    ImGui::SameLine();
                }
                if (EditorIconButton(icon, label)) {
                    ImGui::OpenPopup(label);
                }
            };
            if (!showLeft) {
                popupButton("details.Camera", "Preview and settings");
                ImGui::SetNextWindowSize({sideMin * 1.5f, height}, ImGuiCond_Appearing);
                if (ImGui::BeginPopup("Preview and settings")) {
                    drawSide(true);
                    ImGui::EndPopup();
                }
            }
            if (!instance && !showRight) {
                popupButton("view_details", "Details and graph library");
                ImGui::SetNextWindowSize({sideMin * 1.6f, height}, ImGuiCond_Appearing);
                if (ImGui::BeginPopup("Details and graph library")) {
                    drawSide(false);
                    ImGui::EndPopup();
                }
            }
            if (!instance && editable && asset.is_object()) {
                popupButton("settings", "Graph options");
                if (ImGui::BeginPopup("Graph options")) {
                    if (ImGui::MenuItem("Create Graph Copy")) {
                        createGraphCopy();
                    }
                    if (asset.contains("graph")) {
                        auto parameters = asset.value("parameters", Json::object());
                        bool usesTexture = parameters.value("graphColorIncludesTexture", false);
                        if (ImGui::MenuItem("Base Color Includes Texture", nullptr, &usesTexture)) {
                            parameters["graphColorIncludesTexture"] = usesTexture;
                            asset["parameters"] = std::move(parameters);
                        }
                        if (ImGui::MenuItem("Remove Material Graph")) {
                            asset.erase("graph");
                            document->graphEditor.reset();
                            document->graphFallbackPositions.clear();
                            document->graphOutputPosition = {320.f, 50.f};
                            document->frameGraph = true;
                            document->selection.clear();
                            document->previewNode = 0;
                        }
                    }
                    ImGui::EndPopup();
                }
                DrawMaterialGraph(*document, project, engine, file, *source.catalog, service, context.assets,
                    context.text, source.engine, compile, layout->graphClipboard);
            } else if (instance) {
                ImGui::TextDisabled("Graph inherited from the parent material.");
                if (const auto parent = asset.find("parent"); parent != asset.end() && parent->is_string()) {
                    ImGui::TextWrapped("%s", parent->get_ref<const std::string&>().c_str());
                }
            } else {
                document->compileStatus.clear();
                ImGui::TextDisabled("Graph editing is unavailable.");
            }
        }
        ImGui::EndChild();
        if (showRight) {
            DrawMaterialSplitter("Details Divider", gutter, height, available.x, -1.f, right,
                sideMin, sideBudget - left, layout->right);
            if (ImGui::BeginChild("MaterialDetailsPane", {right, height}, ImGuiChildFlags_Borders)) {
                drawSide(false);
            }
            ImGui::EndChild();
        }
    } else {
        drawSettings();
    }
    if (editable) {
        const bool active = ImGui::IsAnyItemActive() ||
            (document->graphMoving && ImGui::IsMouseDown(ImGuiMouseButton_Left));
        if (beforeEdit != asset) {
            // ドラッグ操作の開始時点を保持し、フレームごとの履歴追加を避ける。
            if (!document->editing) {
                if (document->undo.size() >= 64) {
                    document->undo.erase(document->undo.begin());
                }
                document->undo.push_back(beforeEdit);
            }
            document->redo.clear();
        }
        document->editing = active && (document->editing || beforeEdit != asset);
    }
    if (editorPanel) {
        DrawMaterialStatus(*document, readOnly, layout->message);

        if (service.materialPreviewPlaying) {
            service.materialPreviewTime = std::fmod(service.materialPreviewTime +
                std::clamp(ImGui::GetIO().DeltaTime, 0.f, .1f) * service.materialPreviewSpeed, 300.f);
        }
        service.materialPreviewDraft.reset();
        service.materialPreviewBaseline.reset();
        if (!service.materialPreviewRequest.empty() && asset.is_object()) {
            const auto draft = asset.dump();
            const auto now = std::chrono::steady_clock::now();
            bool dependencyChanged = false;
            if (now >= document->nextExternalPreviewPoll) {
                document->nextExternalPreviewPoll = now + std::chrono::seconds(1);
                if (document->previewDraft && document->previewDraft->graphProgram) {
                    for (const auto& [path, previous] : document->previewDraft->graphProgram->externalSources) {
                        std::error_code error;
                        dependencyChanged |= std::filesystem::last_write_time(path, error) != previous;
                    }
                }
                if (dependencyChanged) document->requestedGraph.clear();
            }
            if ((document->livePreview || refreshPreview || apply || (editable && document->autoApply)) &&
                (draft != document->previewBytes || dependencyChanged || refreshPreview)) {
                document->previewBytes = draft;
                const auto evaluated = EvaluateMaterialDraft(project, engine, service.materialPreviewRequest, draft);
                if (evaluated) {
                    document->previewDraft = *evaluated;
                    document->previewError.clear();
                } else {
                    // 無効なドラフトを編集中も直前の有効なプレビューを保持する。
                    document->previewError = evaluated.error().GetMessageText();
                }
            }
            if (editable && (apply || document->autoApply)) {
                if (asset == document->saved) {
                    service.ApplyMaterialDraft(file, std::nullopt);
                } else if (document->previewBytes == draft && document->previewError.empty() && document->previewDraft) {
                    service.ApplyMaterialDraft(file, draft);
                }
            }
            service.materialPreviewDraft = document->previewDraft ? document->previewDraft : document->savedPreview;
            service.materialPreviewBaseline = document->compareSaved ? document->savedPreview : std::nullopt;
            if (document->previewNode && asset.contains("graph") && asset.at("graph").is_object()) {
                if (dependencyChanged || refreshPreview || document->evaluatedPreviewNode != document->previewNode ||
                    document->nodePreviewBytes != draft) {
                    auto preview = asset;
                    auto& previewGraph = preview["graph"];
                    constexpr int previewOutput = 1000000;
                    auto& previewNodes = previewGraph["nodes"];
                    const auto occupied = std::ranges::any_of(previewNodes, [](const Json& node) {
                        return node.value("id", 0) == previewOutput;
                    });
                    document->evaluatedPreviewNode = document->previewNode;
                    document->nodePreviewBytes = draft;
                    document->nodePreview.reset();
                    if (!occupied && previewNodes.size() < 64) {
                        previewNodes.push_back({{"id", previewOutput}, {"type", "PreviewValue"}, {"a", document->previewNode}});
                        previewGraph["outputs"] = {{"baseColor", previewOutput}};
                        preview["template"] = "Unlit";
                        auto& parameters = preview["parameters"];
                        parameters["alphaMode"] = "Opaque";
                        for (const char* key : {"textureSet", "baseColorTexture", "emissiveTexture", "emissive"}) {
                            parameters.erase(key);
                        }
                        if (auto evaluated = EvaluateMaterialDraft(project, engine, service.materialPreviewRequest, preview.dump())) {
                            document->nodePreview = std::move(*evaluated);
                        } else {
                            document->previewError = evaluated.error().GetMessageText();
                        }
                    }
                }
                if (document->nodePreview) {
                    service.materialPreviewDraft = document->nodePreview;
                    service.materialPreviewBaseline.reset();
                }
            }
        }
    }
    if (!editorPanel && !document->error.empty()) {
        ImGui::TextWrapped("%s", document->error.c_str());
    }
    ImGui::PopID();
}
