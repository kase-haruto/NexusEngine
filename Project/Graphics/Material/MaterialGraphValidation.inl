void ValidateGraphConnections(const Json& graph) {
    const auto functions = graph.value("functions", Json::object());
    using NamedWidths = std::map<std::string, unsigned, std::less<>>;
    using LegacyWidths = std::array<unsigned, 2>;
    unsigned remainingNodes = 65536;
    const auto validate = [&](auto&& validateDefinition, const Json& definition, unsigned depth,
        const LegacyWidths& legacyWidths, const NamedWidths& namedWidths) -> NamedWidths {
        if (depth > 8) {
            throw std::runtime_error("Material Function recursion limit exceeded during type validation");
        }
        const bool function = depth != 0;
        const auto& nodes = definition.at("nodes");
        if (!nodes.is_array() || nodes.size() > 64) {
            throw std::runtime_error("Material Graph requires an array of at most 64 nodes");
        }
        if (nodes.size() > remainingNodes) {
            throw std::runtime_error("Material Graph expanded beyond its type validation budget");
        }
        remainingNodes -= static_cast<unsigned>(nodes.size());
        std::map<int, const Json*> index;
        for (const auto& node : nodes) {
            const auto& id = node.at("id");
            if (!id.is_number_integer() || id.get<int>() < 1 || id.get<int>() > 1000000 ||
                !index.emplace(id.get<int>(), &node).second) {
                throw std::runtime_error("Invalid or duplicate Material Graph node ID");
            }
        }
        const auto portKind = [](const Json& port) {
            const auto type = port.value("type", std::string("Float4"));
            if (type == "Boolean") {
                return GraphPinKind::Boolean;
            }
            if (type == "Texture2D") {
                return GraphPinKind::Texture;
            }
            if (type == "Sampler") {
                return GraphPinKind::Sampler;
            }
            return GraphPinKind::Value;
        };
        const auto declaredWidth = [](const Json& port) {
            const auto type = port.value("type", std::string{});
            if (type == "Float" || type == "Boolean") {
                return 1u;
            }
            if (type == "Float2" || type == "Float3" || type == "Float4") {
                return static_cast<unsigned>(type.back() - '0');
            }
            return 0u;
        };
        const auto inferWidth = [&](auto&& self, const Json& node) -> unsigned {
            const auto type = node.at("type").get<std::string>();
            if (const auto width = GraphNumericConstantWidth(type)) {
                return width;
            }
            if (type == "Boolean" || type == "Split" || type == "Time" || type == "Length" ||
                type == "Distance" || type == "Dot" || type == "SimpleNoise" || type == "GradientNoise" ||
                type == "Voronoi") {
                return 1u;
            }
            if (type == "Combine" || type == "VertexColor" || type == "TextureSample" ||
                type == "WorldAlignedTexture") {
                return 4u;
            }
            if (type == "TextureCoordinate" || type == "TilingOffset") {
                return 2u;
            }
            if (type == "WorldNormal" || type == "WorldAlignedNormal" || type == "WorldPosition" ||
                type == "LocalPosition" || type == "ObjectPosition" || type == "CameraPosition" ||
                type == "ViewDirection" || type == "Cross" || type == "Normalize") {
                return 3u;
            }
            if (type == "Swizzle") {
                return static_cast<unsigned>(node.value("components", std::string("xyz")).size());
            }
            if (type == "PreviewValue") {
                return 4u;
            }
            if (type == "BreakAttributes") {
                const auto field = node.at("property").get<std::string>();
                const auto attribute = std::ranges::find_if(kGraphAttributeFields, [&](const auto& item) {
                    return field == item.first;
                });
                if (attribute == kGraphAttributeFields.end()) {
                    throw std::runtime_error("invalid Break Attributes field: " + field);
                }
                return attribute->second;
            }
            if (type == "PublicParameter") {
                const auto& initial = graph.at("parameters").at(node.at("parameter").get<std::string>()).at("default");
                if (initial.is_array()) {
                    return static_cast<unsigned>(initial.size());
                }
                return 1u;
            }
            if (type == "FunctionInput") {
                if (!function) {
                    throw std::runtime_error("Material Function input is outside a function definition");
                }
                if (node.contains("name")) {
                    const auto name = node.at("name").get<std::string>();
                    const auto declared = declaredWidth(definition.at("inputs").at(name));
                    const auto supplied = namedWidths.find(name);
                    return declared || supplied == namedWidths.end() ? declared : supplied->second;
                }
                const auto input = node.at("index").get<int>();
                if (input < 0 || input >= static_cast<int>(legacyWidths.size())) {
                    throw std::runtime_error("invalid Material Function input index");
                }
                return legacyWidths[input];
            }
            if (type == "Function" && node.contains("function")) {
                const auto& callee = functions.at(node.at("function").get<std::string>());
                LegacyWidths suppliedLegacy{};
                constexpr std::array pins{"a", "b"};
                for (size_t i = 0; i < pins.size(); ++i) {
                    suppliedLegacy[i] = node.contains(pins[i]) ?
                        self(self, *index.at(node.at(pins[i]).get<int>())) : 1u;
                }
                NamedWidths suppliedNamed;
                if (const auto arguments = node.find("arguments"); arguments != node.end()) {
                    for (const auto& [name, link] : arguments->items()) {
                        suppliedNamed.emplace(name, self(self, *index.at(link.get<int>())));
                    }
                }
                // 型宣言のない旧形式は、呼び出し元の入力幅で関数内の接続と戻り値を検証する。
                const auto results = validateDefinition(validateDefinition, callee, depth + 1, suppliedLegacy, suppliedNamed);
                if (const auto ports = callee.find("outputs"); ports != callee.end() && ports->is_object() && !ports->empty()) {
                    return results.at(node.value("output", ports->begin().key()));
                }
                return results.at("");
            }
            if (type == "Parameter") {
                const auto property = node.value("property", std::string{});
                if (property == "metallic" || property == "roughness") {
                    return 1u;
                }
                return property == "emissive" ? 3u : 4u;
            }
            if (type == "CustomHlsl" && node.contains("customInputs")) {
                return static_cast<unsigned>(CustomHlslTypeIndex(node.value("outputType", std::string("float4"))) + 1);
            }

            if (type == "CustomHlsl" && (node.contains("body") || node.contains("source"))) {
                const auto output = node.value("outputType", std::string("float4"));
                if (output == "float") {
                    return 1u;
                }
                if (output == "float2" || output == "float3" || output == "float4") {
                    return static_cast<unsigned>(output.back() - '0');
                }
            }
            if (type == "StaticSwitch" || std::ranges::any_of(kGraphMath, [&](const auto& operation) {
                    return operation.operation.name == type;
                })) {
                unsigned widest = 1;
                for (const char* pin : {"a", "b", "weight"}) {
                    if (node.contains(pin)) {
                        widest = std::max(widest, self(self, *index.at(node.at(pin).get<int>())));
                    }
                }
                return widest;
            }
            return 0u;
        };
        std::map<int, unsigned> knownWidths;
        const auto cachedWidth = [&](auto&& self, const Json& node) -> unsigned {
            const int id = node.at("id").get<int>();
            if (const auto cached = knownWidths.find(id); cached != knownWidths.end()) {
                return cached->second;
            }
            // 複数の入力が同じノードを参照しても、幅の計算は各ノードにつき一度だけ行う。
            const auto childWidth = [&](auto&&, const Json& child) { return self(self, child); };
            const auto result = inferWidth(childWidth, node);
            knownWidths.emplace(id, result);
            return result;
        };
        const auto width = [&](const Json& node) { return cachedWidth(cachedWidth, node); };
        const auto checkWidth = [&](const Json& link, const Json& port) {
            const auto actual = width(*index.at(link.get<int>()));
            const auto expected = declaredWidth(port);
            if (actual > 1 && expected && actual != expected) {
                throw std::runtime_error("Material Function vector conversion requires an explicit Swizzle");
            }
        };
        std::map<int, GraphPinKind> nodeKinds;
        const auto kind = [&](const Json& node) {
            const auto type = node.at("type").get<std::string>();
            if (type == "Boolean" || (type == "PublicParameter" &&
                graph.at("parameters").at(node.at("parameter").get<std::string>()).at("default").is_boolean())) {
                return GraphPinKind::Boolean;
            }
            if (type == "Reroute" && node.contains("a")) {
                return nodeKinds.at(node.at("a").get<int>());
            }
            if (type == "TextureObject") {
                return GraphPinKind::Texture;
            }
            if (type == "Sampler") {
                return GraphPinKind::Sampler;
            }
            if (type == "MakeAttributes" || type == "BlendAttributes") {
                return GraphPinKind::Attributes;
            }
            if (type == "FunctionInput" && node.contains("name")) {
                return portKind(definition.at("inputs").at(node.at("name").get<std::string>()));
            }
            if (type == "Function" && node.contains("function")) {
                const auto& callee = functions.at(node.at("function").get<std::string>());
                if (const auto ports = callee.find("outputs"); ports != callee.end() && ports->is_object() && !ports->empty()) {
                    return portKind(ports->at(node.value("output", ports->begin().key())));
                }
            }
            return GraphPinKind::Value;
        };
        std::set<int> active, complete;
        // 出力に未接続のノードや Static Switch の不採用側も構造検証する。
        const auto visit = [&](auto&& self, int id) -> void {
            if (complete.contains(id)) {
                return;
            }
            if (!active.insert(id).second) {
                throw std::runtime_error("Material Graph cycle at node " + std::to_string(id));
            }
            const auto& node = *index.at(id);
            const auto type = node.at("type").get<std::string>();
            const auto operation = std::ranges::find(kMaterialMathOperations, type, &MaterialGraphOperation::name);
            if (operation == kMaterialMathOperations.end() && !GraphNumericConstantWidth(type)) {
                constexpr std::array<std::string_view, 11> specialNodes{
                    "Boolean", "PreviewValue", "Parameter", "PublicParameter", "StaticSwitch", "Function",
                    "FunctionInput", "MakeAttributes", "BlendAttributes", "BreakAttributes", "CustomHlsl"
                };
                if (std::ranges::find(specialNodes, type) == specialNodes.end()) {
                    throw std::runtime_error(std::format("Unsupported Material Graph node {}: {}", id, type));
                }
            }
            const auto check = [&](const Json& link, GraphPinKind expected, std::string_view pin) {
                if (link.is_number_integer() && index.contains(link.get<int>())) {
                    const int source = link.get<int>();
                    self(self, source);
                    const auto actual = nodeKinds.at(source);
                    // Branchの条件は従来の数値マスクと、明示的なBooleanの両方を受け取る。
                    const bool acceptsBoolean = (type == "Branch" && pin == "weight") || type == "Reroute" ||
                        type == "PreviewValue";
                    if (actual == expected || (acceptsBoolean && actual == GraphPinKind::Boolean)) {
                        return;
                    }
                }
                throw std::runtime_error(std::format("Invalid Material Graph connection at node {}, pin {}", id, pin));
            };
            if (node.contains("customInputs")) {
                if (type != "CustomHlsl") {
                    throw std::runtime_error("customInputs only belongs to Custom HLSL");
                }
                const auto inputs = ParseStructuredCustomInputs(node);
                static_cast<void>(CustomHlslTypeIndex(node.value("outputType", std::string("float4"))));
                for (const auto& input : inputs) {
                    if (!input.node) {
                        continue;
                    }
                    check(Json(input.node), GraphPinKind::Value, input.name);
                    const auto actual = width(*index.at(input.node));
                    const auto expected = static_cast<unsigned>(input.type + 1);
                    // 従来のA/Bと同じ先頭成分のswizzleで狭めることと、scalar broadcastは安全。
                    // 存在しないvector成分を暗黙に足す場合だけSwizzle/Combine等の明示変換を要求する。
                    if (actual > 1 && actual < expected) {
                        throw std::runtime_error(std::format(
                            "Custom HLSL node {}, input {} requires an explicit vector conversion", id, input.name));
                    }
                }
            }

            const bool samples = type == "TextureSample" || type == "WorldAlignedTexture" || type == "WorldAlignedNormal";
            unsigned operandWidth = 0;
            for (const char* name : {"a", "b", "weight", "d"}) {
                if (!node.contains(name)) {
                    continue;
                }
                if (operation != kMaterialMathOperations.end()) {
                    constexpr std::array<std::string_view, 4> names{"a", "b", "weight", "d"};
                    const auto slot = static_cast<size_t>(std::ranges::find(names, name) - names.begin());
                    if (slot >= operation->pinCount) {
                        throw std::runtime_error(std::format("Unexpected Material Graph pin at node {}, pin {}", id, name));
                    }
                }
                auto expected = GraphPinKind::Value;
                const std::string_view pin(name);
                if (samples && pin == "a") {
                    expected = GraphPinKind::Texture;
                } else if (samples && pin == "weight") {
                    expected = GraphPinKind::Sampler;
                } else if ((type == "BlendAttributes" && (pin == "a" || pin == "b")) ||
                    (type == "BreakAttributes" && pin == "a")) {
                    expected = GraphPinKind::Attributes;
                }
                check(node.at(name), expected, pin);
                if (expected == GraphPinKind::Value) {
                    const auto actual = width(*index.at(node.at(name).get<int>()));
                    const bool vectorMath = type == "Dot" || type == "Cross" || type == "Distance" ||
                        type == "Length" || type == "Normalize";
                    const bool componentMath = std::ranges::any_of(kGraphMath, [&](const auto& op) {
                        return op.operation.name == type;
                    });
                    unsigned required = 0;
                    if (vectorMath) {
                        required = 3;
                    } else if ((type == "BlendAttributes" || type == "Branch") && pin == "weight") {
                        required = 1;
                    } else if ((samples && pin == "b") || type == "Combine") {
                        required = type == "TextureSample" ? 2 : 1;
                    } else if (type == "TilingOffset" || type == "SimpleNoise" || type == "GradientNoise" || type == "Voronoi") {
                        required = 2;
                    } else if (componentMath || type == "StaticSwitch") {
                        required = operandWidth;
                        if (actual > 1 && !operandWidth) {
                            operandWidth = actual;
                        }
                    }
                    if (actual > 1 && required && actual != required) {
                        throw std::runtime_error(std::format(
                            "Material Graph node {}, pin {} requires an explicit vector conversion", id, pin));
                    }
                }
            }
            for (const char* name : {"fields", "arguments"}) {
                if (const auto fields = node.find(name); fields != node.end()) {
                    if (!fields->is_object()) {
                        throw std::runtime_error("Material Graph pin list must be an object");
                    }
                    for (const auto& [pin, link] : fields->items()) {
                        auto expected = GraphPinKind::Value;
                        if (std::string_view(name) == "arguments" && type == "Function") {
                            const auto& target = functions.at(node.at("function").get<std::string>());
                            const auto& port = target.at("inputs").at(pin);
                            expected = portKind(port);
                            check(link, expected, pin);
                            checkWidth(link, port);
                        } else if (std::string_view(name) == "fields" && type == "MakeAttributes") {
                            check(link, expected, pin);
                            const auto actual = width(*index.at(link.get<int>()));
                            const auto attribute = std::ranges::find_if(kGraphAttributeFields, [&](const auto& item) {
                                return pin == item.first;
                            });
                            if (attribute == kGraphAttributeFields.end()) {
                                throw std::runtime_error(std::format("Unknown Material Attributes field at node {}, pin {}", id, pin));
                            }
                            if (actual > 1 && actual != attribute->second) {
                                throw std::runtime_error(std::format(
                                    "Material Graph node {}, pin {} requires an explicit vector conversion", id, pin));
                            }
                        } else {
                            throw std::runtime_error(std::format("Unexpected Material Graph pin at node {}, pin {}", id, pin));
                        }
                    }
                }
            }
            // 出力へつながっていない関数呼び出しも、引数を検証した後に展開する。
            if (type == "Function" || type == "FunctionInput") {
                width(node);
            }
            nodeKinds.emplace(id, kind(node));
            active.erase(id);
            complete.insert(id);
        };
        for (const auto& [id, node] : index) {
            visit(visit, id);
        }
        const auto output = [&](const Json& link, GraphPinKind expected) {
            if (!link.is_number_integer() || !index.contains(link.get<int>()) ||
                nodeKinds.at(link.get<int>()) != expected) {
                throw std::runtime_error("Invalid Material Graph output connection");
            }
        };
        NamedWidths outputWidths;
        if (const auto outputs = definition.find("outputs"); outputs != definition.end()) {
            if (!outputs->is_object()) {
                throw std::runtime_error("Material Graph outputs must be an object");
            }
            for (const auto& [name, link] : outputs->items()) {
                if (function) {
                    output(link.at("node"), portKind(link));
                    checkWidth(link.at("node"), link);
                    const auto declared = declaredWidth(link);
                    outputWidths.emplace(name, declared ? declared : width(*index.at(link.at("node").get<int>())));
                } else {
                    output(link, name == "attributes" ? GraphPinKind::Attributes : GraphPinKind::Value);
                    const auto actual = width(*index.at(link.get<int>()));
                    const unsigned expected = name == "baseColor" ? 4 : name == "uvOffset" ? 2 :
                        name == "normal" || name == "emissive" ? 3 :
                        name == "metallic" || name == "roughness" || name == "ambientOcclusion" ||
                        name == "opacity" || name == "opacityMask" ? 1 : 0;
                    if (actual > 1 && expected && actual != expected) {
                        throw std::runtime_error("Material Graph output " + name + " requires an explicit vector conversion");
                    }
                }
            }
        } else if (function) {
            const auto& result = definition.at("result");
            output(result, GraphPinKind::Value);
            outputWidths.emplace("", width(*index.at(result.get<int>())));
        }
        return outputWidths;
    };
    validate(validate, graph, 0, {}, {});
    for (const auto& function : functions) {
        validate(validate, function, 1, {}, {});
    }
}

Json LowerMaterialAttributes(const Json& graph) {
    ValidateGraphConnections(graph);
    auto result = graph;
    auto& outputs = result.at("outputs");
    const auto root = outputs.find("attributes");
    const int attributesOutput = root == outputs.end() ? 0 : root->get<int>();
    auto& nodes = result.at("nodes");
    if (!nodes.is_array() || nodes.size() > 64) {
        throw std::runtime_error("invalid material attributes graph");
    }
    std::map<int, Json> bundles, extracts;
    std::set<int> ids;
    for (const auto& node : nodes) {
        const int id = node.at("id").get<int>();
        if (!ids.insert(id).second) {
            throw std::runtime_error("duplicate material attributes node ID");
        }
        const auto type = node.at("type").get<std::string>();
        if (type == "MakeAttributes" || type == "BlendAttributes") {
            bundles.emplace(id, node);
        } else if (type == "BreakAttributes") {
            extracts.emplace(id, node);
        }
    }
    std::erase_if(nodes.get_ref<Json::array_t&>(), [&](const auto& node) {
        const int id = node.at("id").template get<int>();
        return bundles.contains(id) || extracts.contains(id);
    });
    outputs.erase("attributes");
    int next = 1000000;
    const auto add = [&](Json node) {
        while (ids.contains(next)) {
            --next;
        }
        const int id = next--;
        node["id"] = id;
        nodes.push_back(std::move(node));
        return id;
    };
    size_t extracted = 0;
    for (const auto& attribute : kGraphAttributeFields) {
        const auto* field = attribute.first;
        const std::string_view name(field);
        const bool normal = name == "normal";
        std::map<int, int> compiled;
        std::set<int> active;
        int defaultValue = 0;
        const auto fallback = [&] {
            if (!defaultValue) {
                if (normal) {
                    defaultValue = add({{"type", "WorldNormal"}});
                } else if (name == "ambientOcclusion" || name == "opacity") {
                    defaultValue = add({{"type", "Scalar"}, {"value", 1.0f}});
                } else {
                    defaultValue = add({{"type", "Parameter"}, {"property", field}});
                }
            }
            return defaultValue;
        };
        const auto lower = [&](auto&& self, int id) -> int {
            if (const auto existing = compiled.find(id); existing != compiled.end()) {
                return existing->second;
            }
            if (!active.insert(id).second || !bundles.contains(id)) {
                throw std::runtime_error("invalid Material Attributes connection or cycle");
            }
            const auto& bundle = bundles.at(id);
            int output = 0;
            if (bundle.at("type") == "MakeAttributes") {
                const auto& fields = bundle.at("fields");
                output = fields.value(field, 0);
            } else {
                const int a = self(self, bundle.at("a").get<int>());
                const int b = self(self, bundle.at("b").get<int>());
                // 両方が未指定なら通常の描画を維持する。片側だけ未指定なら材質の基準値とブレンドする。
                if (a || b) {
                    output = add({{"type", "Lerp"}, {"a", a ? a : fallback()}, {"b", b ? b : fallback()},
                        {"weight", bundle.at("weight")}});
                    if (normal) {
                        output = add({{"type", "Normalize"}, {"a", output}});
                    }
                }
            }
            active.erase(id);
            compiled.emplace(id, output);
            return output;
        };
        if (attributesOutput && !outputs.contains(field)) {
            if (const int output = lower(lower, attributesOutput)) {
                outputs[field] = output;
            }
        }
        for (const auto& [id, node] : extracts) {
            if (node.at("property") == field) {
                const int selected = node.contains("a") ? lower(lower, node.at("a").get<int>()) : 0;
                nodes.push_back({{"id", id}, {"type", "Reroute"}, {"a", selected ? selected : fallback()}});
                ++extracted;
            }
        }
    }
    if (extracts.size() != extracted) {
        throw std::runtime_error("invalid Break Attributes field");
    }
    return result;
}
