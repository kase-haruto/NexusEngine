constexpr std::array materialOutputKeys{"baseColor", "metallic", "roughness", "emissive", "attributes",
    "uvOffset", "opacity", "normal", "ambientOcclusion", "opacityMask"};
constexpr std::array materialOutputLabels{"Base Color", "Metallic", "Roughness", "Emissive", "Attributes",
    "UV Offset", "Opacity", "World Normal", "Ambient Occlusion", "Opacity Mask"};
constexpr std::array materialNodeKinds{"Scalar", "Float2", "Float3", "Float4", "Color", "Boolean",
    "StaticSwitch", "Parameter", "Function", "MakeAttributes", "BlendAttributes", "BreakAttributes",
    "PublicParameter", "CustomHlsl"};
constexpr std::array materialOperandKeys{"a", "b", "weight", "d"};

const char* MaterialNodeCategory(std::string_view type) {
    if (type == "Scalar" || type == "Float" || type == "Float2" || type == "Float3" ||
        type == "Float4" || type == "Boolean" || type == "Color") {
        return "Constants";
    }
    if (type == "Parameter" || type == "PublicParameter" || type == "StaticSwitch") {
        return "Parameters";
    }
    if (type.find("Texture") != type.npos || type == "Sampler" || type == "WorldAlignedNormal") {
        return "Textures";
    }
    if (type.ends_with("Attributes") || type == "Function" || type == "CustomHlsl") {
        return "Functions";
    }
    return "Operations";
}

void RegisterMaterialTheme(NodeTheme& theme) {
    theme.categories = {{"Constants", theme.green}, {"Operations", theme.green}, {"Textures", theme.purple},
        {"Parameters", theme.gold}, {"Functions", theme.blue}, {"Output", theme.red}};
    for (const auto* name : {"Scalar", "Float", "float"}) {
        theme.types[name] = {theme.green};
    }
    for (const auto* name : {"Color", "Float2", "Float3", "Float4", "float2", "float3", "float4"}) {
        theme.types[name] = {theme.gold};
    }
    for (const auto* name : {"TextureObject", "Texture2D", "Sampler"}) {
        theme.types[name] = {theme.purple};
    }
    for (const auto* name : {"Attributes", "MakeAttributes", "BlendAttributes"}) {
        theme.types[name] = {theme.cyan};
    }
    theme.types["Boolean"] = {theme.red};
}

int MaterialPinWidth(std::string_view value) {
    if (value == "Color") {
        return 4;
    }
    if (value.size() == 6 && (value.starts_with("Float") || value.starts_with("float"))) {
        return value.back() - '0';
    }
    return 1;
}

// 外部関数の戻り型が未確定な場合は従来どおりコンパイラーで解決する。
bool AcceptMaterialPin(std::string_view output, std::string_view type, std::string_view key, std::string_view input) {
    const auto resource = [](std::string_view value) {
        return value == "TextureObject" || value == "Texture2D" ? 1 : value == "Sampler" ? 2 :
            value.ends_with("Attributes") ? 3 : 0;
    };
    const bool unknown = output == "Function" || output == "Reroute" || output == "FunctionInput";
    const bool allowBoolean = type == "Reroute" || type == "PreviewValue" || (type == "Branch" && key == "weight");
    // スカラーは暗黙に拡張できる。固定幅ピンでは明示変換が必要な候補を除外する。
    int required = 0;
    if (type.empty() || type == "MakeAttributes" || type == "TextureSample" || type == "CustomHlsl" ||
        type == "WorldAlignedTexture" || type == "WorldAlignedNormal") {
        required = MaterialPinWidth(input);
    } else if (type == "Combine" || (key == "weight" && (type == "Branch" || type == "BlendAttributes"))) {
        required = 1;
    } else if (type == "TilingOffset" || type == "SimpleNoise" || type == "GradientNoise" || type == "Voronoi") {
        required = 2;
    } else if (type == "Dot" || type == "Cross" || type == "Distance" || type == "Length" || type == "Normalize") {
        required = 3;
    }
    const int actual = MaterialPinWidth(output);
    return unknown || (resource(output) == resource(input) && (output != "Boolean" || allowBoolean) &&
        (!required || actual == 1 || required == actual || (type == "CustomHlsl" && actual > required)));
}
std::string MaterialOutputType(const Json& node, const Json& graph) {
    const auto& type = node.at("type").get_ref<const std::string&>();
    if (type == "PublicParameter") {
        const auto parameters = graph.find("parameters");
        const auto id = node.value("parameter", std::string{});
        if (parameters != graph.end() && parameters->is_object()) {
            const auto parameter = parameters->find(id);
            if (parameter != parameters->end() && parameter->is_object()) {
                return parameter->value("type", std::string{});
            }
        }
    }
    if (type == "Parameter" || type == "BreakAttributes") {
        const auto property = node.value("property", std::string{});
        return property == "baseColor" ? "Color" :
            property == "normal" || property == "emissive" ? "Float3" : "Float";
    }
    if (type == "CustomHlsl") {
        // Legacy inline expressions always return float4, regardless of unused metadata.
        if (!node.contains("customInputs") && !node.contains("body") && !node.contains("source")) return "float4";
        return CustomHlslString(node, "outputType", "float4");
    }
    if (type == "TextureSample" || type == "WorldAlignedTexture") {
        return "Color";
    }
    if (type == "WorldAlignedNormal" || type == "WorldNormal" || type == "ViewDirection" ||
        type.ends_with("Position") || type == "Cross" || type == "Normalize") {
        return "Float3";
    }
    if (type == "TextureCoordinate" || type == "TilingOffset") {
        return "Float2";
    }
    if (type == "Combine" || type == "VertexColor") {
        return "Float4";
    }
    if (type == "Swizzle") {
        const auto width = node.value("components", std::string("xyz")).size();
        return width == 1 ? "Float" : "Float" + std::to_string(width);
    }
    if (type == "Time" || type == "Split" || type == "Voronoi" || type == "Length" || type == "Dot" || type == "Distance" || type.ends_with("Noise")) {
        return "Float";
    }
    return type;
}

int ReadMaterialLink(const Json& container, const char* key) {
    const auto value = container.find(key);
    return value != container.end() && value->is_number_integer() ? value->get<int>() : 0;
}

/** 配置やプリセットをコピーするときは、参照の場所だけを辿って値フィールドを保護する。 */
void RewriteMaterialNodeLinks(Json& node, const std::function<int(int)>& remap) {
    const auto rewrite = [&](Json& value) {
        if (!value.is_number_integer()) {
            return true;
        }
        if (const int target = remap(value.get<int>())) {
            value = target;
            return true;
        }
        return false;
    };
    for (const auto* key : materialOperandKeys) {
        if (const auto entry = node.find(key); entry != node.end() && !rewrite(*entry)) {
            node.erase(entry);
        }
    }
    for (const auto* key : {"fields", "arguments"}) {
        if (const auto entries = node.find(key); entries != node.end() && entries->is_object()) {
            for (auto entry = entries->begin(); entry != entries->end();) {
                if (rewrite(*entry)) {
                    ++entry;
                } else {
                    entry = entries->erase(entry);
                }
            }
        }
    }
    RewriteCustomHlslLinks(node, remap);
}


/** 座標を持たない旧アセットを、実際のノード寸法と接続順で配置する。 */
void ArrangeLegacyMaterialNodes(MaterialInspectorDocument& document, NodeEditor& editor,
    std::vector<NodeEditor::Layout>& layouts, const std::set<int>& missing,
    const std::map<int, Json*>& index, float zoom) {
    std::map<int, int> depths;
    std::set<int> visiting;
    const auto depthOf = [&](auto&& self, int id) -> int {
        if (const auto known = depths.find(id); known != depths.end()) {
            return known->second;
        }
        if (!index.contains(id) || !visiting.insert(id).second) {
            // 循環などの旧データも開けるようにし、プログラムの検証はコンパイラーに委ねる。
            return 0;
        }
        int depth = 0;
        auto references = *index.at(id);
        RewriteMaterialNodeLinks(references, [&](int source) {
            if (index.contains(source)) {
                depth = std::max(depth, self(self, source) + 1);
            }
            return source;
        });
        visiting.erase(id);
        return depths.emplace(id, depth).first->second;
    };
    std::map<int, std::vector<NodeEditor::Layout*>> columns;
    float top = 32.f;
    const bool entirelyUnplaced = missing.size() == index.size();
    for (auto& layout : layouts) {
        if (missing.contains(layout.id)) {
            columns[depthOf(depthOf, layout.id)].push_back(&layout);
        } else if (!entirelyUnplaced) {
            // 配置済みのグラフがある場合、追加の行を下に作り、保存された位置と衝突させない。
            top = std::max(top, layout.position[1] + editor.NodeDimensions(layout.id)[1] / zoom + 40.f);
        }
    }
    float left = 30.f;
    for (const auto& entry : columns) {
        const auto& column = entry.second;
        float y = top;
        float width = 0.f;
        for (auto* layout : column) {
            const auto size = editor.NodeDimensions(layout->id);
            layout->position = {left, y};
            document.graphFallbackPositions[layout->id] = layout->position;
            editor.SetNodePosition(layout->id, {left * zoom, y * zoom});
            y += std::max(50.f, size[1] / zoom) + 32.f;
            width = std::max(width, size[0] / zoom);
        }
        left += std::max(100.f, width) + 55.f;
    }
    if (entirelyUnplaced) {
        document.graphOutputPosition = {left, top};
        layouts.front().position = document.graphOutputPosition;
        editor.SetNodePosition(0, {left * zoom, top * zoom});
    }
}

Json MakeMaterialNode(const char* kind, int id, std::array<float, 2> position) {
    const std::string_view type(kind);
    Json node{{"id", id}, {"type", kind}, {"position", position}};
    if (type == "CustomHlsl") {
        node["expression"] = "a";
        node["fallback"] = 0.f;
        node["outputType"] = "float4";
        node["customInputs"] = CustomHlslInputDraft(node);
    } else if (type == "Scalar") {
        node["value"] = 1.f;
    } else if (type.starts_with("Float")) {
        node["value"] = std::vector<float>(static_cast<size_t>(type.back() - '0'), 0.f);
    } else if (type == "Color") {
        node["value"] = {1.f, 1.f, 1.f, 1.f};
    } else if (type == "Boolean") {
        node["value"] = false;
    } else if (type == "MakeAttributes") {
        node["fields"] = Json::object();
    } else if (type == "Parameter" || type == "BreakAttributes") {
        node["property"] = materialOutputKeys.front();
    }
    return node;
}

Result<std::string> MaterialTextureDropReference(ContentBrowserServices& service,
    const std::filesystem::path& file) {
    auto extension = AssetCatalog::Utf8(file.extension());
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    constexpr std::array supported{".png", ".jpg", ".jpeg", ".bmp", ".tif", ".tiff"};
    if (std::ranges::find(supported, extension) == supported.end())
        return std::unexpected(Error(ErrorCategory::Resource, 130, "Drop a PNG, JPEG, BMP, or TIFF texture."));
    const auto owner = service.RootFor(file);
    if (owner) {
        const auto& root = service.roots[*owner];
        if ((root.id == "Content" && !root.readOnly) || (root.id == "Engine" && root.engine)) {
            const auto relative = AssetCatalog::Utf8(file.lexically_relative(root.catalog->Root()));
            const auto checked = ResolveFileWithinRoot(root.catalog->Root(), relative);
            std::error_code error;
            if (checked && std::filesystem::is_regular_file(*checked, error) && !error &&
                root.catalog->Types().Classify(*checked, false).id == "Texture") {
                if (!root.engine) return root.catalog->StableReference(*checked);
                const auto identity = ReadAssetIdentity(root.catalog->Root(), *checked);
                return "engine://" + (identity.empty() ? relative : identity);
            }
        }
    }
    return std::unexpected(Error(ErrorCategory::Resource, 130, "Drop one texture from Project Assets or Engine Content."));
}

// Resolve only visible node references on a short interval, and revalidate on click.
void DrawMaterialHlslSourceOpen(MaterialInspectorDocument& document, const LocalizationService& locale,
    const std::filesystem::path& project, const std::filesystem::path& engine, bool engineScope,
    int nodeId, bool ray, const std::string& reference) {
    auto& status = document.hlslSources[{nodeId, ray}];
    const auto check = [&] {
        status.reference = reference;
        status.resolved.reset();
        status.error.clear();
        if (!reference.empty()) {
            const auto resolved = ResolveMaterialHlslSource(project, engine, reference, engineScope);
            if (resolved) {
                status.resolved = *resolved;
            } else {
                status.error = resolved.error().GetMessageText();
            }
        }
        status.nextCheck = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    };
    if (status.reference != reference || std::chrono::steady_clock::now() >= status.nextCheck) {
        check();
    }
    const auto label = locale.Label(ray ? "material.openRayHlsl" : "material.openHlsl",
        ray ? "OpenRayHlsl" : "OpenHlsl");
    ImGui::BeginDisabled(!status.resolved);
    const bool opened = IconTextButton("code_editor", label.c_str());
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (status.resolved) {
            const auto path = AssetCatalog::Utf8(*status.resolved);
            ImGui::SetTooltip("%s\n%s", locale.Text("material.openHlslHint").c_str(), path.c_str());
        } else if (reference.empty()) {
            ImGui::SetTooltip("%s", locale.Text("material.hlslUnset").c_str());
        } else {
            ImGui::SetTooltip("%s\n%s", locale.Text("material.hlslUnavailable").c_str(), status.error.c_str());
        }
    }
    if (opened) {
        // No document/graph edits. A moved or deleted file must never launch an outdated path.
        check();
        if (status.resolved) {
            const auto result = SourceCodeEditor::OpenFile(*status.resolved);
            if (!result) {
                document.graphActionMessage = locale.Text("material.hlslOpenFailed") + ": " +
                    result.error().GetMessageText();
            }
        } else {
            document.graphActionMessage = locale.Text("material.hlslUnavailable") + ": " + status.error;
        }
    }
}


void DrawCustomHlslInputs(MaterialInspectorDocument& document, const LocalizationService& locale, int id,
    const Json& node, std::map<int, Json>& edits, const std::map<int, std::string>& outputTypes) {
    auto draft = CustomHlslInputDraft(node);
    if (!ImGui::TreeNodeEx(locale.Label("material.custom.inputs", "CustomInputs").c_str(),
            ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_NoTreePushOnOpen)) return;
    // ImNodes attributes live in the parent canvas window; a default wrapping
    // width or spanning header would inflate the node to that entire window.
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 20.f);
    if (!CustomHlslInputIdsValid(draft)) {
        ImGui::TextWrapped("%s", locale.Text("material.custom.invalidInputs").c_str());
        ImGui::PopTextWrapPos();
        return;
    }
    ImGui::TextWrapped("%s", locale.Text("material.custom.numericOnly").c_str());
    if (!node.contains("customInputs")) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", locale.Text("material.custom.legacy").c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
    bool changed = false;
    std::optional<size_t> remove, moveUp, moveDown;
    constexpr const char* types[]{"float", "float2", "float3", "float4"};
    for (size_t i = 0; i < draft.size(); ++i) {
        auto& entry = draft[i];
        ImGui::PushID(CustomHlslInputId(entry));
        auto name = CustomHlslString(entry, "name", "");
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%zu.", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.5f);
        if (ImGui::InputText("##InputName", &name)) {
            const bool unique = std::ranges::none_of(draft, [&](const auto& other) {
                return &other != &entry && CustomHlslString(other, "name", "") == name;
            });
            if (unique && IsCustomHlslInputName(name)) {
                entry["name"] = std::move(name);
                changed = true;
                document.graphActionMessage.clear();
            } else {
                document.graphActionMessage = locale.Text("material.custom.badName");
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", locale.Text("material.custom.nameHint").c_str());
        ImGui::SameLine();
        const auto type = CustomHlslString(entry, "type", "float4");
        const auto found = std::ranges::find(types, type);
        int option = found == std::end(types) ? 3 : static_cast<int>(found - std::begin(types));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
        if (ImGui::Combo("##InputType", &option, types, IM_ARRAYSIZE(types))) {
            entry["type"] = types[option];
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            const auto linked = outputTypes.find(ReadMaterialLink(entry, "node"));
            const auto destination = CustomHlslString(entry, "type", "float4");
            if (linked != outputTypes.end() && MaterialPinWidth(linked->second) != MaterialPinWidth(destination)) {
                ImGui::SetTooltip("%s -> %s\n%s", linked->second.c_str(), destination.c_str(),
                    locale.Text("material.custom.conversion").c_str());
            } else ImGui::SetTooltip("%s", locale.Text("material.custom.numericOnly").c_str());
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::SmallButton("^##Up")) moveUp = i;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", locale.Text("material.custom.moveUp").c_str());
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == draft.size());
        if (ImGui::SmallButton("v##Down")) moveDown = i;
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", locale.Text("material.custom.moveDown").c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("X##Remove")) remove = i;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", locale.Text("material.custom.removeHint").c_str());
        ImGui::PopID();
    }
    if (remove) {
        draft.erase(draft.begin() + *remove);
        changed = true;
    } else if (moveUp) {
        std::swap(draft[*moveUp], draft[*moveUp - 1]);
        changed = true;
    } else if (moveDown) {
        std::swap(draft[*moveDown], draft[*moveDown + 1]);
        changed = true;
    }
    ImGui::BeginDisabled(draft.size() >= MaxCustomHlslInputs);
    if (ImGui::Button(locale.Label("material.custom.addInput", "AddCustomInput").c_str())) {
        const int port = NextCustomHlslInputId(draft);
        if (port) {
            std::string name = "input" + std::to_string(port);
            for (int suffix = 2; std::ranges::any_of(draft, [&](const auto& p) {
                    return CustomHlslString(p, "name", "") == name;
                }); ++suffix) name = "input" + std::to_string(port) + "_" + std::to_string(suffix);
            draft.push_back({{"id", port}, {"name", name}, {"type", "float4"}});
            changed = true;
        }
    }
    ImGui::EndDisabled();
    if (changed) edits.insert_or_assign(id, std::move(draft));
}

void DrawMaterialGraph(MaterialInspectorDocument& document,
    const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::filesystem::path& file, AssetCatalog& catalog, ContentBrowserServices& service, AssetPropertyWidget* assets,
    const LocalizationService& locale, bool engineScope, bool compile, std::string& clipboard) {
    document.compileStatus.clear();
    document.graphMoving = false;
    auto& asset = document.versioned;
    constexpr std::array attributeFields{"baseColor", "metallic", "roughness", "emissive",
        "normal", "ambientOcclusion", "opacity"};
    // 既存のピン番号を維持し、追加フィールドだけ空いている番号を使う。
    constexpr std::array attributePins{1, 2, 4, 5, 7, 8, 9};
    if (!asset.contains("graph")) {
        const bool empty = ImGui::Button("Add Empty Graph");
        ImGui::SameLine();
        const bool convert = ImGui::Button("Convert Parameters to Graph");
        if (!empty && !convert) {
            return;
        }
        asset["graph"] = convert ? MakeParameterGraph() :
            Json{{"nodes", Json::array()}, {"outputs", Json::object()}};
    }
    auto& graph = asset["graph"];
    if (!graph.is_object() || !graph.contains("nodes") || !graph["nodes"].is_array() ||
        !graph.contains("outputs") || !graph["outputs"].is_object()) {
        ImGui::TextDisabled("Invalid material graph.");
        return;
    }
    // Graphの世代はノード配置を含めず、編集後の旧DXC結果をUIへ表示しない。
    auto program = graph;
    for (auto& node : program["nodes"]) {
        if (node.is_object()) {
            node.erase("position");
        }
    }
    const auto values = asset.value("parameters", Json::object()).value("graphValues", Json::object());
    const auto snapshot = Json{{"graph", std::move(program)}, {"parameters", {{"graphValues", values}}}}.dump();
    const auto& currentMaterial = document.previewDraft ? document.previewDraft : document.savedPreview;
    const auto graphInputs = currentMaterial && currentMaterial->graphProgram ?
        currentMaterial->graphProgram->inputs : document.effective.surface;
    if (!document.inlinePreviewNodes.empty()) {
        const auto signature = snapshot + Json::array({graphInputs.baseColor, graphInputs.roughness,
            graphInputs.metallic, graphInputs.emissive}).dump();
        if (signature != document.inlinePreviewSignature) {
            document.inlinePreviewSignature = signature;
            document.inlinePreviewCache.clear();
        }
    }
    bool evaluateInlinePreview = true;
    if (document.graphCompile.valid() &&
        document.graphCompile.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = document.graphCompile.get();
        if (result.graph == snapshot) {
            document.compiledGraph = std::move(result.graph);
            document.generatedHlsl = std::move(result.hlsl);
            document.compileSucceeded = result.code.has_value();
            document.compileError = result.code ? std::string{} : result.code.error().GetMessageText();
        }
    }
    if (!document.graphCompile.valid() && (compile || (document.autoCompile && snapshot != document.requestedGraph))) {
        document.requestedGraph = snapshot;
        document.graphCompile = std::async(std::launch::async, [snapshot, project, engine] {
            auto source = GenerateMaterialGraphHlsl(snapshot, project, engine);
            if (!source) {
                return MaterialInspectorDocument::GraphCompileResult{snapshot, {}, std::unexpected(source.error())};
            }
            const auto directory = engine.parent_path() / "Shaders/Primitive";
            auto compiled = ShaderCompiler{}.Compile({.sourcePath = directory / L"MaterialGraph.hlsl",
                .targetProfile = L"lib_6_6", .includeDirectories = {directory}, .sourceText = *source});
            return MaterialInspectorDocument::GraphCompileResult{snapshot, std::move(*source), std::move(compiled)};
        });
    }
// 診断が現在のプログラムに対応する場合だけ結果を表示する。
document.compileStatus = document.graphCompile.valid() ? "Compiling" :
    document.compiledGraph != snapshot ? "Ready" :
    document.compileSucceeded ? "Compiled" : "Compile failed";
    document.diagnosticNode.reset();
    if (document.compileStatus == "Compile failed") {
        constexpr std::string_view marker = "node ";
        const auto error = std::string_view(document.compileError);
        if (const auto offset = error.find(marker); offset != error.npos) {
            const auto idText = error.substr(offset + marker.size());
            int id = 0;
            if (std::from_chars(idText.data(), idText.data() + idText.size(), id).ec == std::errc{} &&
                id > 0 && std::ranges::any_of(graph["nodes"], [id](const auto& candidate) {
                    return candidate.is_object() && candidate.contains("id") && candidate.at("id") == id;
                })) {
                document.diagnosticNode = id;
            }
        }
    }
    auto& nodes = graph["nodes"];
    auto& outputs = graph["outputs"];
    std::map<int, Json*> index;
    int next = 1;
    for (auto& node : nodes) {
        if (!node.is_object() || !node.contains("id") || !node["id"].is_number_integer() ||
            !node.contains("type") || !node["type"].is_string()) {
            ImGui::TextDisabled("Invalid material graph node.");
            return;
        }
        const int id = node["id"].get<int>();
        if (id < 1 || id > 1000000 || !index.emplace(id, &node).second) {
            ImGui::TextDisabled("Invalid material graph node ID.");
            return;
        }
        next = std::max(next, id + 1);
    }
    std::erase_if(document.inlinePreviewNodes, [&](int id) { return !index.contains(id); });
    std::erase_if(document.inlinePreviewCache, [&](const auto& entry) { return !index.contains(entry.first); });
    std::erase_if(document.hlslSources, [&](const auto& entry) {
        const auto node = index.find(entry.first.first);
        return node == index.end() || node->second->value("type", std::string{}) != "CustomHlsl";
    });
    const bool createEditor = !document.graphEditor;
    if (createEditor) {
        document.customHlslPins = {};
        document.dragPin = 0;
        document.graphEditor = std::make_unique<NodeEditor>();
        RegisterMaterialTheme(document.graphEditor->Theme());
    }
    auto& editor = *document.graphEditor;
    NodeEditorSession session(editor);
    if (createEditor) {
        editor.SetPanning(document.graphPanning);
    }
    const auto operations = MaterialGraphOperations();
    // カタログ候補と実ノードの入力定義を共有し、追加時にも同じ型制約を使う。
    const auto describeInputs = [&](int id, std::string_view type, const auto& add) {
        const auto operation = std::ranges::find(operations, type, &MaterialGraphOperation::name);
        const bool textureSample = type == "TextureSample" || type == "WorldAlignedTexture" || type == "WorldAlignedNormal";
        if (type == "TextureObject" || type == "Sampler" || textureSample) {
            if (textureSample) {
                add(id * 16 + 1, "a", "TextureObject", "Texture");
                add(id * 16 + 2, "b", type == "TextureSample" ? "Float2" : "Float", type == "TextureSample" ? "UV" : "Tile Size");
                add(id * 16 + 4, "weight", "Sampler", "Sampler");
            }
        } else if (type == "MakeAttributes") {
            for (size_t field = 0; field < attributePins.size(); ++field) {
                const std::string_view fieldType = field == 0 ? "Color" :
                    field == 3 || field == 4 ? "Float3" : "Float";
                add(id * 16 + attributePins[field], attributeFields[field], fieldType, attributeFields[field]);
            }
        } else if (operation != operations.end() || type == "Function" || type == "StaticSwitch" ||
            type == "BlendAttributes" || type == "CustomHlsl") {
            if (operation == operations.end() || operation->pinCount >= 1) {
                add(id * 16 + 1, "a", type == "BlendAttributes" ? "Attributes" : "", type == "StaticSwitch" ? "True" : "A");
            }
            if (operation == operations.end() || operation->pinCount >= 2) {
                add(id * 16 + 2, "b", type == "BlendAttributes" ? "Attributes" : "", type == "StaticSwitch" ? "False" : "B");
            }
            if ((operation != operations.end() && operation->pinCount >= 3) || type == "BlendAttributes") {
                add(id * 16 + 4, "weight", type == "Branch" ? "Boolean" :
                    type == "TilingOffset" ? "Float2" : "Float", type == "Combine" ? "Z" : type == "TilingOffset" ? "Offset" : "Weight");
            }
            if (operation != operations.end() && operation->pinCount >= 4) {
                add(id * 16 + 6, "d", "Float", "W");
            }
        } else if (type == "BreakAttributes") {
            add(id * 16 + 1, "a", "Attributes", "Attributes");
        }
    };
    const auto nav = editor.Navigation(document.graphZoom, !editor.SelectedNodes().empty(), locale);
    int focusNode = 0;
    const bool fitPressed = nav.frameAll;
    const bool firstFrame = std::exchange(document.frameGraph, false);
    const bool frameGraph = firstFrame || fitPressed;
    if (EditorIconButton("search", locale.Label("material.custom.findNode", "FindNode").c_str())) {
        ImGui::OpenPopup("Find Material Node");
    }
    if (ImGui::BeginPopup("Find Material Node")) {
        std::vector<PaletteEntry> entries;
        for (const auto& [id, node] : index) {
            const auto type = node->at("type").get<std::string>();
            entries.push_back({id, type + " #" + std::to_string(id), MaterialNodeCategory(type), std::to_string(id)});
        }
        const int choice = editor.Palette(entries, &locale);
        if (choice > 0 && index.contains(choice)) focusNode = choice;
        ImGui::EndPopup();
    }
    // ノードの出力色と接続状態は、グラフの参照関係から算出する。
    std::map<int, std::string> outputTypesById;
    std::set<int> connectedOutputs;
    for (const auto& [id, node] : index) {
        outputTypesById[id] = MaterialOutputType(*node, graph);
        auto references = *node;
        RewriteMaterialNodeLinks(references, [&](int source) {
            connectedOutputs.insert(source);
            return source;
        });
    }
    for (const auto* key : materialOutputKeys) {
        connectedOutputs.insert(ReadMaterialLink(outputs, key));
    }
    // 成分ごとの演算は最も幅の広い入力を継承する。検証前の循環や欠損リンクも描画できるようにする。
    std::set<int> resolved;
    const auto resolveDisplayType = [&](auto&& self, int id) -> std::string {
        auto& result = outputTypesById.at(id);
        if (!resolved.insert(id).second || editor.Theme().types.contains(result)) {
            return result;
        }
        if (result != "StaticSwitch" && !MaterialGraphDefault(result, 0)) {
            return result;
        }
        const auto& node = *index.at(id);
        const bool reroute = result == "Reroute";
        result = "Float";
        for (const auto* key : materialOperandKeys) {
            const auto source = ReadMaterialLink(node, key);
            if (!index.contains(source)) {
                continue;
            }
            const auto input = self(self, source);
            if (reroute || MaterialPinWidth(input) > MaterialPinWidth(result)) {
                result = input;
            }
        }
        return result;
    };
    for (const auto& entry : index) {
        resolveDisplayType(resolveDisplayType, entry.first);
    }
    struct InputPin {
        Json* data;
        const char* key;
        std::string type;
        int owner;
    };
    std::map<int, Json> pendingCustomInputs;
    std::set<std::pair<int, int>> activeCustomPins;
    for (const auto& [id, node] : index) {
        if (node->at("type") != "CustomHlsl" || !node->contains("customInputs")) continue;
        const auto& ports = node->at("customInputs");
        if (!CustomHlslInputIdsValid(ports)) continue;
        for (const auto& port : ports) activeCustomPins.emplace(id, CustomHlslInputId(port));
    }
    document.customHlslPins.Prune(activeCustomPins);
    const auto isOutput = [&](int pin) { return pin > 0 && pin < kCustomHlslFirstCanvasPin && pin % 16 == 0 && index.contains(pin / 16); };
    std::map<int, InputPin> inputs;
    std::optional<Json> constant;
    int constantPin = 0;
    const auto addInput = [&](NodeDef& def, int pin, Json& data, const char* key, std::string_view type, const char* label) {
        const int source = ReadMaterialLink(data, key);
        const auto display = type.empty() && outputTypesById.contains(source) ? outputTypesById.at(source) : std::string(type);
        def.pins.push_back({pin, label, display, PinDirection::Input, index.contains(source)});
        inputs.emplace(pin, InputPin{&data, key, std::string(type), def.id});
        if (!def.id || source || data.contains(key) || def.title == "CustomHlsl") {
            return;
        }
        const auto slot = static_cast<unsigned>(def.pins.size() - 1);
        const auto initial = MaterialGraphDefault(def.title, slot);
        if (!initial) {
            return;
        }
        auto& descriptor = def.pins.back();
        if (descriptor.type.empty()) {
            descriptor.type = initial->width == 1 ? "Float" : "Float" + std::to_string(initial->width);
        }
        descriptor.drawDefault = [&, initial, pin, slot] {
            auto values = document.editingPin == pin ? document.operandDraft : initial->values;
            const bool full = nodes.size() >= 64 || next > 1000000;
            ImGui::BeginDisabled(full);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.f * initial->width);
            if (ImGui::DragScalarN("##Operand", ImGuiDataType_Float, values.data(), initial->width, .01f, nullptr, nullptr, "%.2f")) {
                document.editingPin = pin;
                document.operandDraft = values;
            }
            ImGui::SetItemTooltip("Edit to connect a constant");
            // 既存形式の a/b/weight/d はリンクID。値を直接書かず、確定時に定数を一つ接続する。
            if (ImGui::IsItemDeactivatedAfterEdit() && document.editingPin == pin && !full) {
                document.editingPin = 0;
                if (values != initial->values) {
                    const auto pos = editor.NodePosition(inputs.at(pin).owner);
                    const auto kind = initial->width == 1 ? "Scalar" : initial->width == 2 ? "Float2" : "Float3";
                    constant = MakeMaterialNode(kind, next, {pos[0] / document.graphZoom - 220.f,
                        pos[1] / document.graphZoom + 110.f * slot});
                    (*constant)["value"] = initial->width == 1 ? Json(values[0]) :
                        Json(std::vector<float>(values.begin(), values.begin() + initial->width));
                    constantPin = pin;
                }
            }
            ImGui::EndDisabled();
        };
    };
    if (ImGui::BeginChild("MaterialGraphCanvas", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        const float zoom = document.graphZoom;
        const auto origin = ImGui::GetCursorScreenPos();
        std::vector<NodeEditor::Layout> layouts;
        std::set<int> missingPositions;
        layouts.reserve(index.size() + 1);
        layouts.push_back({0, document.graphOutputPosition});
        for (const auto& [id, node] : index) {
            auto position = std::array<float, 2>{30.f, static_cast<float>(id % 64) * 58.f};
            bool placed = false;
            if (const auto value = node->find("position"); value != node->end() && value->is_array() &&
                value->size() == 2 && (*value)[0].is_number() && (*value)[1].is_number()) {
                const auto saved = value->get<std::array<float, 2>>();
                if (std::isfinite(saved[0]) && std::isfinite(saved[1])) {
                    position = saved;
                    placed = true;
                }
            }
            if (!placed) {
                if (const auto fallback = document.graphFallbackPositions.find(id);
                    fallback != document.graphFallbackPositions.end()) {
                    position = fallback->second;
                } else {
                    missingPositions.insert(id);
                }
            }
            layouts.push_back({id, position});
        }
        // ImNodes は表示座標を持ち、ドキュメントは倍率に依存しない座標を持つ。
        NodeEditorCanvas canvas(editor, zoom);
        for (const auto& layout : layouts) {
            editor.SetNodePosition(layout.id, {layout.position[0] * zoom, layout.position[1] * zoom});
        }
        const auto canvasSize = ImGui::GetWindowSize();
        for (const auto& [id, node] : index) {
            const auto& type = node->at("type").get_ref<const std::string&>();
            const auto operation = std::ranges::find(operations, std::string_view(type), &MaterialGraphOperation::name);
            NodeDef def{id, type, MaterialNodeCategory(type)};
            def.error = document.diagnosticNode == id;
            def.diagnostic = document.compileError;
            def.bodyId = id * 16 + 3;
            if (type == "CustomHlsl") {
                if (node->contains("customInputs")) {
                    auto& ports = node->at("customInputs");
                    if (CustomHlslInputIdsValid(ports)) {
                        for (auto& port : ports) {
                            const int pin = document.customHlslPins.Pin(id, CustomHlslInputId(port));
                            const auto pinType = CustomHlslString(port, "type", "float4");
                            const auto label = CustomHlslString(port, "name", "Input");
                            if (pin) addInput(def, pin, port, "node", pinType, label.c_str());
                        }
                    }
                } else {
                    const auto legacy = CustomHlslInputDraft(*node);
                    for (size_t slot = 0; slot < legacy.size(); ++slot) {
                        const auto pinType = CustomHlslString(legacy[slot], "type", "float4");
                        const auto label = CustomHlslString(legacy[slot], "name", slot ? "b" : "a");
                        addInput(def, id * 16 + static_cast<int>(slot + 1), *node, slot ? "b" : "a", pinType, label.c_str());
                    }
                }
            } else {
                describeInputs(id, type, [&](int pin, const char* key, std::string_view inputType, const char* label) {
                    auto& data = type == "MakeAttributes" && node->contains("fields") ? node->at("fields") : *node;
                    addInput(def, pin, data, key, inputType, label);
                });
            }
            const bool textureSample = MaterialGraphSampleType(type);
            if (type == "TextureObject" || type == "Sampler" || textureSample) {
                def.body = [&] {
                    ImGui::PushID(id);
                    if (!textureSample && DroppedMaterialTexture(graph, *node, true).empty()) {
                        auto parameter = node->value("parameter", std::string{});
                        ImGui::SetNextItemWidth(165);
                        if (ImGui::InputText("Public Parameter ID", &parameter)) {
                            if (parameter.empty()) {
                                node->erase("parameter");
                            } else {
                                (*node)["parameter"] = std::move(parameter);
                            }
                        }
                    }
                    const auto map = node->value("map", std::string("BaseColor"));
                    ImGui::SetNextItemWidth(165);
                    if (ImGui::BeginCombo("##Map", map.c_str())) {
                        for (const char* name : {"BaseColor", "Normal", "MetallicRoughness", "Emissive", "Occlusion"}) {
                            if (ImGui::Selectable(name, map == name)) (*node)["map"] = name;
                        }
                        ImGui::EndCombo();
                    }
                    const bool linkedTexture = textureSample && node->contains("a");
                    std::string localTexture = DroppedMaterialTexture(graph, *node);
                    if (type != "Sampler") {
                        ImGui::BeginDisabled(linkedTexture);
                        ImGui::Button(localTexture.empty() ? "Drop Texture Here" : "Replace Texture", {165.f, 0.f});
                        if (!linkedTexture && ImGui::BeginDragDropTarget()) {
                            const auto assign = [&](const ImGuiPayload& payload, bool multi) {
                                const auto paths = multi ? ContentDragPayload::Decode(payload.Data, static_cast<size_t>(payload.DataSize)) :
                                    ContentDragPayload::Legacy(payload.Data, static_cast<size_t>(payload.DataSize));
                                if (!paths || paths->size() != 1) {
                                    document.graphActionMessage = "Drop exactly one texture.";
                                    return;
                                }
                                const auto ref = MaterialTextureDropReference(service, paths->front());
                                if (!ref) {
                                    document.graphActionMessage = ref.error().GetMessageText();
                                    return;
                                }
                                if (!BindDroppedMaterialTexture(graph, *node, *ref)) {
                                    document.graphActionMessage = "The graph cannot accept another texture binding.";
                                    return;
                                }
                                localTexture = *ref;
                                if (type == "TextureObject" || (type == "TextureSample" &&
                                    !node->contains("b") && !node->contains("weight"))) {
                                    if (document.inlinePreviewNodes.size() < 8) document.inlinePreviewNodes.insert(id);
                                }
                                document.graphActionMessage.clear();
                            };
                            if (const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH"))
                                assign(*payload, false);
                            else if (const auto* files = ImGui::AcceptDragDropPayload("NEXUS_CONTENT_ITEMS"))
                                assign(*files, true);
                            ImGui::EndDragDropTarget();
                        }
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                            if (linkedTexture) ImGui::SetTooltip("Disconnect the Texture wire or drop onto its Texture Object.");
                            else if (!localTexture.empty()) ImGui::SetTooltip("%s", localTexture.c_str());
                        }
                        if (!linkedTexture && !DroppedMaterialTexture(graph, *node, true).empty() && ImGui::SmallButton("Clear Texture")) {
                            ClearDroppedMaterialTexture(graph, *node);
                            localTexture.clear();
                        }
                    }
                    if (assets && (type == "WorldAlignedTexture" || type == "WorldAlignedNormal") && !localTexture.empty()) {
                        ImGui::TextDisabled("Input texture");
                        assets->DrawPreview(localTexture, true, -1, ImGui::GetFontSize() * 4.f);
                    }
                    ImGui::PopID();
                };
            } else if (operation != operations.end() || type == "Function" || type == "StaticSwitch" ||
                type == "BlendAttributes" || type == "CustomHlsl") {
                if (type == "Swizzle" || type == "Split") {
                    def.body = [&] {
                        ImGui::PushID(id);
                        auto channels = node->value("components", std::string(type == "Split" ? "x" : "xyz"));
                        ImGui::SetNextItemWidth(100);
                        if (ImGui::InputText("Components", &channels)) (*node)["components"] = std::move(channels);
                        ImGui::PopID();
                    };
                }
                if (type == "CustomHlsl") {
                    def.body = [&] {
                        ImGui::PushID(id);
                        if (zoom < .65f) {
                            ImGui::TextDisabled("%s", locale.Text("material.custom.zoomToEdit").c_str());
                            ImGui::PopID();
                            return;
                        }
                        const float em = ImGui::GetFontSize();
                        const float fieldWidth = 11.f * em;
                        const float typeWidth = 7.f * em;
                        bool external = node->contains("source");
                        bool bodyMode = node->contains("body") || external;
                        if (ImGui::Checkbox("Function Body", &bodyMode)) {
                            if (bodyMode) {
                                (*node)["body"] = "return (" + CustomHlslString(*node, "expression", "a") + ");";
                            } else {
                                node->erase("body");
                                node->erase("source");
                                node->erase("raySource");
                                node->erase("rayBody");
                                if (!node->contains("expression")) {
                                    (*node)["expression"] = "a";
                                }
                                external = false;
                            }
                        }
                        const auto text = [&](const char* label, const char* key, std::string defaultValue) {
                            auto value = node->value(key, std::move(defaultValue));
                            ImGui::SetNextItemWidth(fieldWidth);
                            if (ImGui::InputText(label, &value)) {
                                (*node)[key] = std::move(value);
                            }
                        };
                        if (!bodyMode) {
                            text("Expression", "expression", "a");
                        } else {
                            if (ImGui::Checkbox("External HLSL", &external)) {
                                if (external) {
                                    (*node)["source"] = "";
                                } else {
                                    node->erase("source");
                                    if (!node->contains("body")) {
                                        (*node)["body"] = "return a;";
                                    }
                                }
                            }
                            if (external) {
                                text("Content Reference", "source", "");
                                DrawMaterialHlslSourceOpen(document, locale, project, engine, engineScope, id, false,
                                    node->value("source", std::string{}));
                            } else {
                                auto body = node->value("body", std::string("return a;"));
                                if (ImGui::InputTextMultiline("##Body", &body, ImVec2(16.f * em, 4.5f * em))) {
                                    (*node)["body"] = std::move(body);
                                }
                            }
                            text("Function Name", "functionName", "Evaluate");

                            constexpr const char* types[]{"float", "float2", "float3", "float4"};
                            const auto typeField = [&](const char* label, const char* key) {
                                const auto value = node->value(key, std::string("float4"));
                                const auto found = std::ranges::find(types, value);
                                int option = found == std::end(types) ? 3 : static_cast<int>(found - std::begin(types));
                                ImGui::SetNextItemWidth(typeWidth);
                                if (ImGui::Combo(label, &option, types, IM_ARRAYSIZE(types))) {
                                    (*node)[key] = types[option];
                                }
                            };

                            typeField("Output Type", "outputType");
                            auto raySource = node->value("raySource", std::string{});
                            ImGui::SetNextItemWidth(fieldWidth);
                            if (ImGui::InputText("DXR HLSL Reference", &raySource)) {
                                if (raySource.empty()) {
                                    node->erase("raySource");
                                } else {
                                    (*node)["raySource"] = raySource;
                                }
                            }
                            DrawMaterialHlslSourceOpen(document, locale, project, engine, engineScope, id, true,
                                raySource);
                            if (raySource.empty()) {
                                auto rayBody = node->value("rayBody", std::string{});
                                if (ImGui::InputTextMultiline("DXR Body", &rayBody, ImVec2(13.f * em, 3.5f * em))) {
                                    if (rayBody.empty()) {
                                        node->erase("rayBody");
                                    } else {
                                        (*node)["rayBody"] = std::move(rayBody);
                                    }
                                }
                            }
                        }
                        if (!bodyMode && node->contains("customInputs")) {
                            constexpr const char* types[]{"float", "float2", "float3", "float4"};
                            const auto value = CustomHlslString(*node, "outputType", "float4");
                            const auto found = std::ranges::find(types, value);
                            int option = found == std::end(types) ? 3 : static_cast<int>(found - std::begin(types));
                            ImGui::SetNextItemWidth(typeWidth);
                            if (ImGui::Combo("Output Type", &option, types, IM_ARRAYSIZE(types))) (*node)["outputType"] = types[option];
                        }
                        DrawCustomHlslInputs(document, locale, id, *node, pendingCustomInputs, outputTypesById);
                        if (auto fallback = node->find("fallback"); fallback != node->end() && fallback->is_array() && fallback->size() == 4 &&
                            std::ranges::all_of(*fallback, [](const auto& value) { return value.is_number(); })) {
                            auto fallbackColor = fallback->get<std::array<float, 4>>();
                            ImGui::SetNextItemWidth(14.f * em);
                            if (ImGui::DragFloat4("Fallback", fallbackColor.data(), .01f)) {
                                (*node)["fallback"] = fallbackColor;
                            }
                        } else {
                            float fallbackValue = node->value("fallback", 0.f);
                            ImGui::SetNextItemWidth(typeWidth);
                            if (ImGui::DragFloat("Fallback", &fallbackValue, .01f)) {
                                (*node)["fallback"] = fallbackValue;
                            }
                            if (ImGui::SmallButton("Use float4 fallback")) {
                                (*node)["fallback"] = Json::array({fallbackValue, fallbackValue, fallbackValue, fallbackValue});
                            }
                        }
                        ImGui::PopID();
                    };
                }
                if (type == "StaticSwitch") {
                    def.body = [&] {
                        ImGui::PushID(id);
                        const auto name = node->value("parameter", std::string{});
                        ImGui::SetNextItemWidth(140);
                        if (ImGui::BeginCombo("##SwitchParameter", name.empty() ? "Constant" : name.c_str())) {
                            if (ImGui::Selectable("Constant", name.empty())) node->erase("parameter");
                            if (const auto definitions = graph.find("parameters"); definitions != graph.end() && definitions->is_object()) {
                                for (const auto& [key, definition] : definitions->items()) {
                                    if (definition.contains("default") && definition.at("default").is_boolean() &&
                                        ImGui::Selectable(definition.value("label", key).c_str(), key == name)) {
                                        (*node)["parameter"] = key;
                                    }
                                }
                            }
                            ImGui::EndCombo();
                        }
                        if (!node->contains("parameter")) {
                            bool condition = node->value("condition", false);
                            if (ImGui::Checkbox("Use True", &condition)) (*node)["condition"] = condition;
                        }
                        ImGui::PopID();
                    };
                }
                if (type == "Function") {
                    def.body = [&] {
                        ImGui::PushID(id);
                        auto name = node->value("function", std::string{});
                        ImGui::SetNextItemWidth(240);
                        if (ImGui::InputText("Function Reference", &name)) {
                            (*node)["function"] = name;
                        }
                        ImGui::SetNextItemWidth(140);
                        if (ImGui::BeginCombo("##function", name.c_str())) {
                            const auto functions = graph.find("functions");
                            if (functions != graph.end() && functions->is_object()) {
                                for (const auto& [function, definition] : functions->items()) {
                                    if (ImGui::Selectable(function.c_str(), function == name)) {
                                        (*node)["function"] = function;
                                    }
                                }
                            }
                            ImGui::EndCombo();
                        }
                        auto output = node->value("output", std::string{});
                        ImGui::SetNextItemWidth(140);
                        if (ImGui::InputText("Output", &output)) {
                            if (output.empty()) node->erase("output");
                            else (*node)["output"] = output;
                        }
                        ImGui::PopID();
                    };
                }
            } else if (type != "MakeAttributes") {
                def.body = [&] {
                    ImGui::PushID(id);
                    ImGui::SetNextItemWidth(98);
                    if (type == "Scalar" || type == "Float") {
                        const auto field = node->find("value");
                        float value = field != node->end() && field->is_number() ? field->get<float>() : 0.f;
                        if (ImGui::DragFloat("##value", &value, .01f)) {
                            (*node)["value"] = value;
                        }
                    } else if (type == "Boolean") {
                        const auto field = node->find("value");
                        bool value = field != node->end() && field->is_boolean() && field->get<bool>();
                        if (ImGui::Checkbox("##value", &value)) {
                            (*node)["value"] = value;
                        }
                    } else if (type == "Float2" || type == "Float3" || type == "Float4") {
                        const int count = type.back() - '0';
                        std::array<float, 4> value{};
                        const auto entry = node->find("value");
                        if (entry != node->end() && entry->is_array() && entry->size() == static_cast<size_t>(count) &&
                            std::ranges::all_of(*entry, [](const auto& channel) { return channel.is_number(); })) {
                            for (int i = 0; i < count; ++i) {
                                value[i] = (*entry)[i].get<float>();
                            }
                        }
                        if (ImGui::DragScalarN("##value", ImGuiDataType_Float, value.data(), count, .01f)) {
                            (*node)["value"] = std::vector<float>(value.begin(), value.begin() + count);
                        }
                    } else if (type == "Color") {
                        std::array<float, 4> color{1, 1, 1, 1};
                        const auto field = node->find("value");
                        if (field != node->end() && field->is_array() && field->size() == color.size() &&
                            std::ranges::all_of(*field, [](const auto& item) {
                                return item.is_number();
                            })) {
                            color = field->get<std::array<float, 4>>();
                        }
                        if (ImGui::ColorButton("##value", {color[0], color[1], color[2], color[3]},
                            ImGuiColorEditFlags_AlphaPreviewHalf, {ImGui::GetFontSize() * 5.f, ImGui::GetFrameHeight()})) {
                            ImGui::OpenPopup("Color");
                        }
                        if (ImGui::BeginPopup("Color")) {
                            if (ImGui::ColorPicker4("##picker", color.data(), ImGuiColorEditFlags_AlphaBar)) {
                                (*node)["value"] = color;
                            }
                            ImGui::EndPopup();
                        }
                    }
                    if (type == "PublicParameter") {
                        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.f);
                        const auto selected = node->value("parameter", std::string{});
                        if (ImGui::BeginCombo("##publicParameter", selected.c_str())) {
                            const auto definitions = graph.find("parameters");
                            if (definitions != graph.end() && definitions->is_object()) {
                                for (const auto& [key, definition] : definitions->items()) {
                                    const auto label = definition.is_object() ? definition.value("label", key) : key;
                                    if (ImGui::Selectable((label + "##" + key).c_str(), selected == key)) {
                                        (*node)["parameter"] = key;
                                    }
                                }
                            }
                            ImGui::EndCombo();
                        }
                    }
                    if (type == "Parameter" || type == "BreakAttributes") {
                        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.f);
                        const auto property = node->find("property");
                        const std::string name = property != node->end() && property->is_string() ?
                            property->get<std::string>() : "";
                        if (ImGui::BeginCombo("##parameter", name.c_str())) {
                            const size_t count = type == "BreakAttributes" ? attributeFields.size() : 4u;
                            for (size_t field = 0; field < count; ++field) {
                                const auto* attribute = attributeFields[field];
                                if (ImGui::Selectable(attribute, name == attribute)) {
                                    (*node)["property"] = attribute;
                                }
                            }
                            ImGui::EndCombo();
                        }
                    }
                    ImGui::PopID();
                };
            }
            constexpr std::array swatchTypes{"Color", "Scalar", "Float", "Float2", "Float3", "Float4",
                "Boolean", "PublicParameter", "TextureCoordinate", "SimpleNoise", "GradientNoise", "Voronoi",
                "TilingOffset", "Multiply", "Add", "Subtract", "Lerp"};
            const bool textureThumbnail = type == "TextureObject" ||
                (type == "TextureSample" && !node->contains("b") && !node->contains("weight"));
            if (textureThumbnail || std::ranges::find(swatchTypes, type) != swatchTypes.end()) {
                def.body = [&, body = std::move(def.body), textureThumbnail] {
                    if (body) body();
                    ImGui::PushID(id);
                    const bool open = document.inlinePreviewNodes.contains(id);
                    if (ImGui::SmallButton(open ? "Hide Preview" : "Preview")) {
                        if (open) {
                            document.inlinePreviewNodes.erase(id);
                            document.inlinePreviewCache.erase(id);
                        } else if (document.inlinePreviewNodes.size() < 8) {
                            document.inlinePreviewNodes.insert(id);
                        } else {
                            document.graphActionMessage = "Close an inline preview before opening another (maximum 8).";
                        }
                    }
                    if (document.inlinePreviewNodes.contains(id)) {
                        const float side = ImGui::GetFontSize() * 5.f;
                        if (textureThumbnail) {
                            const Json* source = node;
                            if (const int linked = ReadMaterialLink(*node, "a")) {
                                const auto found = index.find(linked);
                                source = found != index.end() && found->second->at("type") == "TextureObject" ? found->second : nullptr;
                            }
                            std::string ref;
                            if (source) {
                                ref = DroppedMaterialTexture(graph, *source);
                                if (ref.empty() && currentMaterial) {
                                    const auto key = source->value("map", std::string("BaseColor"));
                                    if (key == "BaseColor") ref = currentMaterial->baseColorTexture;
                                    else {
                                        constexpr std::array maps{"MetallicRoughness", "Normal", "Emissive", "Occlusion"};
                                        const auto found = std::ranges::find(maps, key);
                                        if (found != maps.end()) ref = currentMaterial->textureMaps.references[static_cast<size_t>(found - maps.begin())];
                                    }
                                }
                            }
                            if (assets && !ref.empty()) assets->DrawPreview(ref, true, -1, side);
                            else ImGui::TextDisabled("No simple texture to preview.");
                        } else {
                            constexpr unsigned resolution = 16;
                            if (!document.inlinePreviewCache.contains(id) && evaluateInlinePreview) {
                                evaluateInlinePreview = false; // Limit CPU work when a graph edit invalidates multiple thumbnails.
                                auto pixels = PreviewMaterialGraphNode(snapshot, id, resolution, graphInputs);
                                auto& cache = document.inlinePreviewCache[id];
                                if (pixels) cache.pixels = std::move(*pixels);
                                else cache.error = pixels.error().GetMessageText();
                            }
                            const auto found = document.inlinePreviewCache.find(id);
                            if (found == document.inlinePreviewCache.end()) ImGui::TextDisabled("Preview pending");
                            else if (!found->second.error.empty()) {
                                ImGui::TextDisabled("No inline preview");
                                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", found->second.error.c_str());
                            } else {
                                const auto at = ImGui::GetCursorScreenPos();
                                ImGui::Dummy({side, side});
                                const float pixel = side / static_cast<float>(resolution);
                                auto* draw = ImGui::GetWindowDrawList();
                                for (unsigned y = 0; y < resolution; ++y) {
                                    for (unsigned x = 0; x < resolution; ++x) {
                                        const auto& rgb = found->second.pixels[y * resolution + x];
                                        const auto ldr = [](float linear) { return linear <= .0031308f ?
                                            12.92f * linear : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f; };
                                        const auto color = ImGui::ColorConvertFloat4ToU32({ldr(rgb[0]), ldr(rgb[1]), ldr(rgb[2]), 1.f});
                                        const float dx = static_cast<float>(x) * pixel, dy = static_cast<float>(y) * pixel;
                                        draw->AddRectFilled({at.x + dx, at.y + dy},
                                            {at.x + dx + pixel, at.y + dy + pixel}, color);
                                    }
                                }
                            }
                        }
                    }
                    ImGui::PopID();
                };
            }
            const auto label = type == "MakeAttributes" || type == "BlendAttributes" ? "Attributes" :
                type == "TextureObject" ? "Texture2D" : type == "Sampler" ? "Sampler" : "Value";
            def.pins.push_back({id * 16, label, outputTypesById.at(id), PinDirection::Output, connectedOutputs.contains(id)});
            editor.DrawNode(def);
        }
        NodeDef outputDef{0, "Material Output", "Output"};
        outputDef.error = document.compileStatus == "Compile failed" && !document.diagnosticNode;
        outputDef.diagnostic = document.compileError;
        constexpr std::array outputTypes{"Color", "Float", "Float", "Float3", "Attributes",
            "Float2", "Float", "Float3", "Float", "Float"};
        for (size_t i = 0; i < materialOutputKeys.size(); ++i) {
            addInput(outputDef, static_cast<int>(i + 1), outputs, materialOutputKeys[i], outputTypes[i], materialOutputLabels[i]);
            // 固定値を持つ未接続ピンで既存Materialパラメータを編集する。接続すると同じ欄を隠す。
            const auto* key = materialOutputKeys[i];
            if (i < 3 && !outputs.contains("attributes") && !outputs.contains(key)) {
                outputDef.pins.back().drawDefault = [&, i, key] {
                    const auto material = asset.find("parameters");
                    const bool hasParameters = material != asset.end() && material->is_object();
                    ImGui::PushID(key);
                    if (i == 0) {
                        auto color = document.effective.surface.baseColor;
                        if (hasParameters) {
                            if (const auto field = material->find(key); field != material->end() && field->is_array() &&
                                field->size() == color.size() && std::ranges::all_of(*field, [](const auto& value) {
                                    return value.is_number();
                                })) {
                                color = field->get<std::array<float, 4>>();
                            }
                        }
                        if (ImGui::ColorEdit4("##Default", color.data(), ImGuiColorEditFlags_NoInputs)) {
                            asset["parameters"][key] = color;
                        }
                    } else {
                        float number = i == 1 ? document.effective.surface.metallic : document.effective.surface.roughness;
                        if (hasParameters) {
                            if (const auto field = material->find(key); field != material->end() && field->is_number()) {
                                number = field->get<float>();
                            }
                        }
                        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.5f);
                        if (ImGui::DragFloat("##Default", &number, .01f, 0.f, 1.f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                            asset["parameters"][key] = number;
                        }
                    }
                    ImGui::PopID();
                };
            }
        }
        editor.DrawNode(outputDef);
        for (const auto& [pin, target] : inputs) {
            const int source = ReadMaterialLink(*target.data, target.key);
            if (outputTypesById.contains(source)) {
                const auto& type = outputTypesById.at(source);
                editor.DrawWire({pin, source * 16, pin, editor.Theme().types.contains(type) ? type : std::string(target.type)});
            }
        }
        if (canvasSize.x >= 300.f && canvasSize.y >= 200.f) {
            editor.MiniMap();
        }
        canvas.Close();
        if (!missingPositions.empty()) {
            ArrangeLegacyMaterialNodes(document, editor, layouts, missingPositions, index, zoom);
        }
        // The output node position is an editor-only default, not saved asset
        // geometry. Resolve initial overlap with authored nodes without moving
        // any of those nodes (especially wide Custom HLSL bodies).
        if (firstFrame && !layouts.empty()) {
            auto& output = layouts.front();
            const auto size = editor.NodeDimensions(0);
            const float x = output.position[0], y = output.position[1];
            const float right = x + size[0] / zoom, bottom = y + size[1] / zoom;
            float farRight = x;
            bool overlap = false;
            constexpr float gap = 50.f;
            for (const auto& layout : layouts) {
                if (layout.id == 0) continue;
                const auto dimensions = editor.NodeDimensions(layout.id);
                const float nodeRight = layout.position[0] + dimensions[0] / zoom;
                const float nodeBottom = layout.position[1] + dimensions[1] / zoom;
                farRight = (std::max)(farRight, nodeRight);
                overlap |= x < nodeRight + gap && right + gap > layout.position[0] &&
                    y < nodeBottom + gap && bottom + gap > layout.position[1];
            }
            if (overlap) {
                output.position[0] = farRight + gap;
                document.graphOutputPosition = output.position;
                editor.SetNodePosition(0, {output.position[0] * zoom, output.position[1] * zoom});
            }
        }
        if (focusNode) {
            const auto selected = std::ranges::find(layouts, focusNode, &NodeEditor::Layout::id);
            if (selected != layouts.end()) {
                editor.ClearSelection();
                editor.SelectNode(focusNode);
                document.graphZoom = editor.FrameAll({*selected}, {canvasSize.x, canvasSize.y}, document.graphZoom);
            }
        } else if (nav.frameSelection) {
            std::vector<NodeEditor::Layout> selection;
            for (const auto& layout : layouts) if (editor.NodeSelected(layout.id)) selection.push_back(layout);
            if (!selection.empty()) document.graphZoom = editor.FrameAll(selection, {canvasSize.x, canvasSize.y}, zoom);
        } else if (frameGraph) {
            document.graphZoom = editor.FrameAll(layouts, {canvasSize.x, canvasSize.y}, document.graphZoom);
            if (firstFrame && !fitPressed && document.graphZoom > 1.25f) {
                // 余白のあるウィンドウで少数のノードを開いても、既定の文字サイズを大きく崩さない。
                document.graphZoom = editor.ZoomAt(document.graphZoom, 1.25f, {canvasSize.x * .5f, canvasSize.y * .5f});
            }
        }
        if (!focusNode && !frameGraph && !nav.frameSelection && nav.requestedZoom != zoom)
            document.graphZoom = editor.ZoomAt(zoom, nav.requestedZoom, {canvasSize.x * .5f, canvasSize.y * .5f});
        const auto validate = [&](int targetNode, const InputPin& input, int source) -> const char* {
            // 既知のリソースとAttributeはここで検査する。外部Functionの型解決は既存コンパイラーに委ねる。
            const auto& output = outputTypesById.at(source);
            const auto type = targetNode ? index.at(targetNode)->at("type").get<std::string>() : "";
            if (!AcceptMaterialPin(output, type, input.key, input.type)) {
                return "Incompatible pin types.";
            }
            // 接続元の上流から接続先へ到達できる場合は循環になる。現在の接続は維持する。
            std::set<int> visited;
            const auto wouldCycle = [&](auto&& visit, int id) -> bool {
                if (id == targetNode && targetNode != 0) {
                    return true;
                }
                if (!index.contains(id) || !visited.insert(id).second) {
                    return false;
                }
                auto references = *index.at(id);
                bool cycle = false;
                RewriteMaterialNodeLinks(references, [&](int upstream) {
                    cycle = cycle || visit(visit, upstream);
                    return upstream;
                });
                return cycle;
            };
            if (wouldCycle(wouldCycle, source)) {
                return "This connection would form a cycle.";
            }
            return nullptr;
        };
        editor.ConnectionFeedback([&](int output, int input) {
            return isOutput(output) && inputs.contains(input) &&
                !validate(inputs.at(input).owner, inputs.at(input), output / 16);
        });
        const auto setLink = [&](int pin, int source) {
            const auto target = inputs.find(pin);
            if (target == inputs.end()) {
                return;
            }
            const auto& input = target->second;
            const int targetNode = input.owner;
            Json* data = input.data;
            const bool attribute = targetNode && index.at(targetNode)->at("type") == "MakeAttributes";
            if (!source) {
                if (!attribute || index.at(targetNode)->contains("fields")) {
                    data->erase(input.key);
                }
                return;
            }
            if (!index.contains(source) || source == targetNode) {
                return;
            }
            if (const auto* reason = validate(targetNode, input, source)) {
                document.graphActionMessage = reason;
                return;
            }
            document.graphActionMessage.clear();
            if (attribute && !index.at(targetNode)->contains("fields")) {
                data = &(*index.at(targetNode))["fields"];
                *data = Json::object();
            }
            (*data)[input.key] = source;
        };
        int from = 0, to = 0;
        if (editor.LinkDestroyed(to)) {
            setLink(to, 0);
        }
        if (editor.LinkCreated(from, to) && isOutput(from) && inputs.contains(to) && from / 16 != inputs.at(to).owner) {
            setLink(to, from / 16);
        }
        // 移動だけを永続化する。ズームの丸め誤差は文書の編集履歴へ送らない。
        for (const auto& layout : layouts) {
            const auto position = editor.NodePosition(layout.id);
            const std::array<float, 2> logical{position[0] / zoom, position[1] / zoom};
            constexpr float positionTolerance = .001f;
            if (std::abs(logical[0] - layout.position[0]) > positionTolerance ||
                std::abs(logical[1] - layout.position[1]) > positionTolerance) {
                if (layout.id == 0) {
                    document.graphOutputPosition = logical;
                } else {
                    document.graphMoving = true;
                    (*index.at(layout.id))["position"] = logical;
                }
            }
        }
        if (!document.pendingSelection.empty()) {
            editor.ClearSelection();
            for (const int id : document.pendingSelection) {
                if (index.contains(id)) {
                    editor.SelectNode(id);
                }
            }
            document.pendingSelection.clear();
        }

        NodeEditor::ContextHit hit{};
        int dropped = 0;
        if (editor.ContextClick({origin.x, origin.y}, zoom, hit) || editor.DroppedPin(dropped)) {
            if (dropped) {
                const auto pos = ImGui::GetMousePos();
                const auto offset = editor.Panning();
                hit = {NodeEditor::ContextTarget::Canvas, 0, {(pos.x-origin.x-offset[0])/zoom, (pos.y-origin.y-offset[1])/zoom}};
            }
            document.graphContext = hit;
            document.dragPin = dropped;
            if (hit.target == NodeEditor::ContextTarget::Node && !editor.NodeSelected(hit.id)) {
                editor.ClearSelection();
                editor.SelectNode(hit.id);
            }
            // メニューから戻った直後も、ノードのショートカットを受け取るウィンドウを維持する。
            ImGui::SetWindowFocus();
            ImGui::OpenPopup("Material Canvas Context");
        }
        const auto selected = editor.SelectedNodes();
        const auto deletable = [&](int id) {
            return id != 0 && std::ranges::find(selected, id) != selected.end();
        };
        const bool hasNodes = std::ranges::any_of(selected, deletable);
        document.selection = selected;
        const auto copyNodes = [&] {
            Json clip = Json::array();
            for (const auto id : selected) {
                if (const auto entry = index.find(id); entry != index.end()) {
                    auto copy = *entry->second;
                    const auto position = editor.NodePosition(id);
                    copy["position"] = std::array{position[0] / zoom, position[1] / zoom};
                    if (const auto texture = DroppedMaterialTexture(graph, copy, true); !texture.empty())
                        copy["_clipboardTexture"] = texture;
                    clip.push_back(std::move(copy));
                }
            }
            return clip;
        };
        const auto canAdd = [&](size_t count) {
            return count && nodes.size() + count <= 64 && next + static_cast<int>(count) - 1 <= 1000000;
        };
        const auto pasteNodes = [&](Json clip, std::optional<std::array<float, 2>> location, bool keepInputs) {
            if (!canAdd(clip.size())) {
                return;
            }
            const auto first = clip.front().at("position").get<std::array<float, 2>>();
            const auto destination = location.value_or(std::array{first[0] + 28.f, first[1] + 28.f});
            std::map<int, int> remap;
            int newId = next;
            for (const auto& node : clip) {
                remap.emplace(node.at("id").get<int>(), newId++);
            }
            for (auto& node : clip) {
                const auto position = node.at("position").get<std::array<float, 2>>();
                const int id = remap.at(node.at("id").get<int>());
                node["id"] = id;
                node["position"] = std::array{destination[0] + position[0] - first[0],
                    destination[1] + position[1] - first[1]};
                RewriteMaterialNodeLinks(node, [&](int source) {
                    const auto resolved = remap.find(source);
                    return resolved != remap.end() ? resolved->second : keepInputs ? source : 0;
                });
                const auto texture = node.value("_clipboardTexture", std::string{});
                node.erase("_clipboardTexture");
                if (!texture.empty()) {
                    node.erase("parameter");
                    if (!BindDroppedMaterialTexture(graph, node, texture))
                        document.graphActionMessage = "A copied texture could not be bound in this graph.";
                }
                nodes.push_back(std::move(node));
                document.pendingSelection.push_back(id);
            }
        };
        const auto disconnect = [&](int pin) {
            if (isOutput(pin)) {
                for (const auto& [destination, input] : inputs) {
                    if (ReadMaterialLink(*input.data, input.key) == pin / 16) {
                        setLink(destination, 0);
                    }
                }
            } else {
                setLink(pin, 0);
            }
        };
        const auto mouse = ImGui::GetMousePos();
        const auto pan = editor.Panning();
        const std::array mousePosition{(mouse.x - origin.x - pan[0]) / zoom, (mouse.y - origin.y - pan[1]) / zoom};
        // このキャンバスにフォーカスがある場合だけノード編集キーを所有する。
        NodeActions actions;
        actions.Shortcuts(ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows), hasNodes, !clipboard.empty());
        auto& [copy, paste, duplicate, remove] = actions;
        bool extract = false;
        std::optional<Json> create;
        auto destination = mousePosition;
        if (ImGui::BeginPopup("Material Canvas Context")) {
            const auto& target = document.graphContext;
            destination = target.position;
            switch (target.target) {
            case NodeEditor::ContextTarget::Canvas:
                if (canAdd(1)) {
                    std::vector<PaletteEntry> entries;
                    std::vector<Json> candidates;
                    const int drag = document.dragPin;
                    const auto add = [&](const char* name) {
                        auto candidate = MakeMaterialNode(name, next, destination);
                        if (isOutput(drag)) {
                            const auto source = outputTypesById.find(drag / 16);
                            bool matched = false;
                            if (candidate.contains("customInputs")) {
                                for (auto& port : candidate["customInputs"]) {
                                    if (source != outputTypesById.end() && AcceptMaterialPin(source->second, name, "node", port.at("type").get<std::string>())) {
                                        port["node"] = drag / 16;
                                        matched = true;
                                        break;
                                    }
                                }
                            } else {
                                describeInputs(next, name, [&](int, const char* key, std::string_view input, const char*) {
                                    if (!matched && source != outputTypesById.end() && AcceptMaterialPin(source->second, name, key, input)) {
                                        auto& data = candidate.contains("fields") ? candidate.at("fields") : candidate;
                                        data[key] = drag / 16;
                                        matched = true;
                                    }
                                });
                            }
                            if (!matched) {
                                return;
                            }
                        } else if (drag) {
                            const auto pin = inputs.find(drag);
                            const auto kind = pin != inputs.end() && pin->second.owner && index.contains(pin->second.owner) ? index.at(pin->second.owner)->value("type", "") : "";
                            if (pin == inputs.end() || !AcceptMaterialPin(MaterialOutputType(candidate, graph), kind,
                                pin->second.key, pin->second.type)) {
                                return;
                            }
                        }
                        const std::string_view type(name);
                        const auto aliases = type == "Scalar" ? "float number" : type == "Multiply" ? "mul * math" :
                            type == "Add" ? "sum + math" : type == "TextureSample" ? "sample image" : "";
                        entries.push_back({static_cast<int>(candidates.size()), name, MaterialNodeCategory(name), aliases});
                        candidates.push_back(std::move(candidate));
                    };
                    for (const auto* type : materialNodeKinds) {
                        add(type);
                    }
                    for (const auto& op : operations) {
                        add(op.name.data());
                    }
                    const int choice = editor.Palette(entries, &locale);
                    if (choice >= 0) {
                        create = std::move(candidates[choice]);
                    }
                } else {
                    ImGui::TextDisabled("Graph node limit reached.");
                }
                ImGui::Separator();
                paste |= ImGui::MenuItem("Paste", "Ctrl+V", false, !clipboard.empty() && canAdd(1));
                if (ImGui::MenuItem("Fit Graph")) {
                    document.graphZoom = editor.FrameAll(layouts, {canvasSize.x, canvasSize.y}, zoom);
                }
                break;
            case NodeEditor::ContextTarget::Node:
                if (target.id != 0) {
                    if (ImGui::MenuItem(document.previewNode == target.id ? "Stop Node Preview" : "Preview Node")) {
                        document.previewNode = document.previewNode == target.id ? 0 : target.id;
                    }
                    actions.Menu(hasNodes, !clipboard.empty() && canAdd(1), canAdd(selected.size()));
                    extract = ImGui::MenuItem("Extract Material Function", nullptr, false, hasNodes);
                } else if (ImGui::MenuItem("Fit Graph")) {
                    document.graphZoom = editor.FrameAll(layouts, {canvasSize.x, canvasSize.y}, zoom);
                }
                break;
            case NodeEditor::ContextTarget::Pin: {
                const auto input = inputs.find(target.id);
                const bool connected = isOutput(target.id) ? connectedOutputs.contains(target.id / 16) :
                    input != inputs.end() && ReadMaterialLink(*input->second.data, input->second.key) != 0;
                if (ImGui::MenuItem("Break Connections", nullptr, false, connected)) {
                    disconnect(target.id);
                }
                break;
            }
            case NodeEditor::ContextTarget::Link:
                if (ImGui::MenuItem("Break Connection")) {
                    disconnect(target.id);
                }
                break;
            }
            editor.GroupMenu(selected, &locale);
            ImGui::EndPopup();
        }
        if (copy) {
            clipboard = copyNodes().dump();
        }
        if (constant) {
            // ピン描画中の配列再確保を避け、接続とノード追加を同じ Undo 単位にまとめる。
            const auto& target = inputs.at(constantPin);
            (*target.data)[target.key] = next;
            nodes.push_back(std::move(*constant));
            document.pendingSelection = {next};
        } else if (paste || duplicate || create || extract || remove) {
            // ここから配列要素のアドレスが変わる。以降は入力ピンやindexを参照しない。
            if (paste) {
                const auto copied = Json::parse(clipboard, nullptr, false);
                if (copied.is_array()) {
                    pasteNodes(copied, destination, false);
                }
            } else if (duplicate) {
                pasteNodes(copyNodes(), std::nullopt, true);
            } else if (create) {
                // 配列の再確保前に既存の入力を書き換える。追加候補からは循環しない。
                if (inputs.contains(document.dragPin)) {
                    const auto& pin = inputs.at(document.dragPin);
                    const int owner = pin.owner;
                    if (owner && index.at(owner)->at("type") == "MakeAttributes") {
                        (*index.at(owner))["fields"][pin.key] = next;
                    } else {
                        (*pin.data)[pin.key] = next;
                    }
                }
                nodes.push_back(std::move(*create));
                document.pendingSelection = {next};
            } else if (extract) {
                try {
                    const int first = *std::ranges::find_if(selected, deletable);
                    const auto position = editor.NodePosition(first);
                    service.revealAsset = ExtractMaterialFunction(graph, selected, next, project, engine, file,
                        {position[0] / zoom, position[1] / zoom}, catalog);
                    catalog.Refresh();
                    editor.ClearSelection();
                    document.selection.clear();
                    document.functionEditorError.clear();
                } catch (const std::exception& error) {
                    document.functionEditorError = error.what();
                }
            } else {
                for (int pin : editor.SelectedLinks()) {
                    setLink(pin, 0);
                }
                if (hasNodes) {
                    const auto keep = [&](int id) { return deletable(id) ? 0 : id; };
                    for (auto& node : nodes) {
                        RewriteMaterialNodeLinks(node, keep);
                    }
                    for (const auto* key : materialOutputKeys) {
                        if (deletable(ReadMaterialLink(outputs, key))) {
                            outputs.erase(key);
                        }
                    }
                    if (deletable(document.previewNode)) {
                        document.previewNode = 0;
                    }
                    for (auto& node : nodes) {
                        const int id = node.value("id", 0);
                        if (!deletable(id)) continue;
                        ClearDroppedMaterialTexture(graph, node);
                        document.inlinePreviewNodes.erase(id);
                        document.inlinePreviewCache.erase(id);
                    }
                    std::erase_if(nodes.get_ref<Json::array_t&>(), [&](const auto& node) {
                        return deletable(node.value("id", 0));
                    });
                }
                editor.ClearSelection();
                document.selection.clear();
            }
        }
        // Commit after all link events/array mutations; keep live edges by port ID.
        for (auto& [id, draft] : pendingCustomInputs) {
            const auto node = std::ranges::find_if(nodes, [id](const auto& value) { return value.value("id", 0) == id; });
            if (node == nodes.end() || node->value("type", "") != std::string_view("CustomHlsl")) continue;
            if (!node->contains("customInputs")) {
                // Legacy A/B could implicitly widen an undersized vector. Do not
                // silently turn a working linked shader into a broken new graph.
                const auto legacy = CustomHlslInputDraft(*node);
                bool compatible = true;
                for (const auto& port : draft) {
                    const auto previous = std::ranges::find_if(legacy, [&](const auto& candidate) {
                        return CustomHlslInputId(candidate) == CustomHlslInputId(port);
                    });
                    if (previous == legacy.end()) continue;
                    const auto linked = outputTypesById.find(ReadMaterialLink(*previous, "node"));
                    if (linked != outputTypesById.end() && MaterialPinWidth(linked->second) > 1 &&
                        MaterialPinWidth(linked->second) < MaterialPinWidth(CustomHlslString(port, "type", "float4"))) {
                        compatible = false;
                        break;
                    }
                }
                if (!compatible) {
                    document.graphActionMessage = locale.Text("material.custom.legacyWidth");
                    continue;
                }
            }
            CommitCustomHlslInputDraft(*node, std::move(draft));
        }
        std::vector<int> validComments{0};
        for (const auto& node : nodes) validComments.push_back(node.value("id", 0));
        editor.PruneComments(validComments);
        if (!frameGraph && !focusNode && !nav.frameSelection && nav.requestedZoom == zoom && document.graphZoom == zoom) {
            document.graphZoom = editor.ZoomFromWheel(zoom, {origin.x, origin.y});
        }
        document.graphPanning = editor.Panning();
    }
    ImGui::EndChild();
}

