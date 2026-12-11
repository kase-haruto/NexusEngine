#include "ContentAssetInspector.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/SelectionService.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Services/LocalizationService.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"
#include "ThirdParty/nlohmann/json.hpp"
#include "Graphics/Material/MaterialAsset.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include <future>
#include "Platform/FileSystem/AtomicFile.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>

namespace NexusEngine {
struct MaterialInspectorDocument {
    std::string original;
    nlohmann::json versioned;
    std::string error;
    ResolvedMaterialAsset effective;
    std::unique_ptr<UI::NodeEditor> graphEditor;
    std::string previewBytes, previewError;
    std::optional<ResolvedMaterialAsset> previewDraft;
    nlohmann::json saved;
    std::vector<nlohmann::json> undo, redo;
    bool editing = false;
    bool livePreview = true;
    bool autoApply = false;
    std::optional<ResolvedMaterialAsset> savedPreview;
    bool compareSaved = false;
    float graphZoom = 1.f;
    std::string graphSearch;
    struct GraphCompileResult {
        std::string graph, hlsl;
        Result<std::vector<uint8_t>> code;
    };
    std::future<GraphCompileResult> graphCompile;
    std::string requestedGraph, compiledGraph, compileError, generatedHlsl;
    bool compileSucceeded = false;
    bool autoCompile = false;
    std::string functionEditorName, functionEditorText, functionEditorError;
    std::string standaloneFunctionText;
    int previewNode = 0;
    int evaluatedPreviewNode = 0;
    std::string nodePreviewBytes;
    std::optional<ResolvedMaterialAsset> nodePreview;
    std::chrono::steady_clock::time_point nextExternalPreviewPoll;
};
}

namespace NexusEngine::UI {
namespace {
using Json = nlohmann::json;

Json MakeParameterGraph() {
    constexpr std::array fields{"baseColor", "metallic", "roughness", "emissive"};
    Json nodes = Json::array(), outputs = Json::object();
    for (int index = 0; index < static_cast<int>(fields.size()); ++index) {
        const int id = index + 1;
        nodes.push_back({{"id", id}, {"type", "Parameter"}, {"property", fields[index]},
            {"position", {30.f, 30.f + index * 85.f}}});
        outputs[fields[index]] = id;
    }
    return {{"nodes", std::move(nodes)}, {"outputs", std::move(outputs)}};
}

void ExtractMaterialFunction(Json& graph, const std::vector<int>& selection, int next,
    const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::filesystem::path& materialFile, const std::array<float, 2>& origin, const AssetCatalog& catalog) {
    std::set<int> selected(selection.begin(), selection.end());
    selected.erase(0);
    if (selected.empty()) throw std::runtime_error("Select a material graph node.");
    auto changed = graph;
    Json functionNodes = Json::array(), inputs = Json::object(), outputs = Json::object(), arguments = Json::object();
    std::map<int, int> inputNodes, outputCalls;
    const auto links = [](Json& node, const auto& visit) {
        for (const char* key : {"a", "b", "weight", "d"}) {
            if (auto link = node.find(key); link != node.end() && link->is_number_integer()) visit(*link);
        }
        for (const char* key : {"fields", "arguments"}) {
            if (auto pins = node.find(key); pins != node.end() && pins->is_object()) {
                for (auto& pin : *pins) if (pin.is_number_integer()) visit(pin);
            }
        }
    };
    int inputId = next;
    for (auto& node : changed.at("nodes")) {
        if (!selected.contains(node.at("id").get<int>())) continue;
        const auto type = node.at("type").get<std::string>();
        if (type == "MakeAttributes" || type == "BreakAttributes" || type == "BlendAttributes" ||
            type == "PublicParameter" || (type == "Function" && graph.contains("functions") &&
                graph.at("functions").contains(node.value("function", std::string{})))) {
            throw std::runtime_error("Extract scalar and vector nodes with project-wide dependencies.");
        }
        auto copy = node;
        links(copy, [&](Json& link) {
            const int id = link.get<int>();
            if (selected.contains(id)) return;
            const auto [entry, inserted] = inputNodes.try_emplace(id, inputId);
            if (inserted) {
                ++inputId;
                const auto pin = "Input" + std::to_string(inputNodes.size());
                functionNodes.push_back({{"id", entry->second}, {"type", "FunctionInput"}, {"name", pin}});
                inputs[pin] = {{"type", "Value"}, {"default", {0, 0, 0, 0}}};
                arguments[pin] = id;
            }
            link = entry->second;
        });
        functionNodes.push_back(std::move(copy));
    }
    const auto expose = [&](Json& value) {
        if (!value.is_number_integer() || !selected.contains(value.get<int>())) return;
        const int id = value.get<int>();
        const auto [entry, inserted] = outputCalls.try_emplace(id, next);
        if (inserted) {
            ++next;
            outputs["Result" + std::to_string(entry->second)] = {{"type", "Value"}, {"node", id}};
        }
        value = entry->second;
    };
    auto& nodes = changed.at("nodes");
    for (auto& node : nodes) {
        if (!selected.contains(node.at("id").get<int>())) links(node, expose);
    }
    for (auto& output : changed.at("outputs")) expose(output);
    if (outputCalls.empty() || outputs.size() > 32 || inputs.size() > 32 || functionNodes.size() > 64 ||
        nodes.size() - selected.size() + outputs.size() > 64 || next > 1000001 || inputId > 1000001) {
        throw std::runtime_error("Selection needs a connected output and must fit the Material Function port limits.");
    }
    std::erase_if(nodes.get_ref<Json::array_t&>(), [&](const auto& node) {
        return selected.contains(node.at("id").template get<int>());
    });
    const Json definition{{"version", 1}, {"nodes", std::move(functionNodes)},
        {"inputs", std::move(inputs)}, {"outputs", std::move(outputs)}};
    std::filesystem::path file;
    for (int suffix = 1; suffix < 10000; ++suffix) {
        file = materialFile.parent_path() / (L"MF_" + materialFile.stem().wstring() + std::to_wstring(suffix) + L".nxmatfunc");
        if (!std::filesystem::exists(file)) break;
        file.clear();
    }
    if (file.empty()) throw std::runtime_error("Could not allocate a Material Function asset name.");
    const auto reference = "project://" + AssetCatalog::Utf8(file.lexically_relative(project));
    for (const auto& [source, call] : outputCalls) {
        nodes.push_back({{"id", call}, {"type", "Function"}, {"function", reference}, {"arguments", arguments},
            {"output", "Result" + std::to_string(call)}, {"position", {origin[0], origin[1] + 120.f * static_cast<float>(call - outputCalls.begin()->second)}}});
    }
    // ファイル作成前は仮定義を使い、元グラフを変更せずにリンクを検証する。
    auto validation = changed;
    validation["functions"][reference] = definition;
    const auto valid = GenerateMaterialGraphHlsl(Json{{"graph", validation}}.dump(), project, engine);
    if (!valid) throw std::runtime_error(valid.error().GetMessageText());
    const auto saved = WriteFileAtomically(file, definition.dump(2) + "\n");
    if (!saved) throw std::runtime_error(saved.error().GetMessageText());
    const auto identity = catalog.StableReference(file);
    if (!identity) throw std::runtime_error(identity.error().GetMessageText());
    for (auto& node : nodes) {
        if (node.value("function", std::string{}) == reference) node["function"] = *identity;
    }
    graph = std::move(changed);
}

void DrawMaterialGraph(MaterialInspectorDocument& document,
    const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::filesystem::path& file, const AssetCatalog& catalog) {
    auto& asset = document.versioned;
    constexpr const char* fields[]{"baseColor", "metallic", "roughness", "emissive"};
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
    if (ImGui::CollapsingHeader("Material Functions")) {
        if (ImGui::Button("Add Function")) {
            if (!graph.contains("functions")) {
                graph["functions"] = Json::object();
            }
            auto& functions = graph["functions"];
            if (functions.is_object() && functions.size() < 64) {
                size_t index = 1;
                std::string name;
                do {
                    name = "Function" + std::to_string(index++);
                } while (functions.contains(name));
                functions[name] = {{"nodes", Json::array({{{"id", 1}, {"type", "FunctionInput"}, {"index", 0}}})},
                    {"result", 1}};
                document.functionEditorName = name;
                document.functionEditorText = functions[name].dump(2);
                document.functionEditorError.clear();
            }
        }
        if (auto functions = graph.find("functions"); functions != graph.end() && functions->is_object()) {
            if (ImGui::BeginCombo("Function", document.functionEditorName.c_str())) {
                for (const auto& [name, definition] : functions->items()) {
                    if (ImGui::Selectable(name.c_str(), name == document.functionEditorName)) {
                        document.functionEditorName = name;
                        document.functionEditorText = definition.dump(2);
                        document.functionEditorError.clear();
                    }
                }
                ImGui::EndCombo();
            }
            if (functions->contains(document.functionEditorName)) {
                ImGui::InputTextMultiline("##Definition", &document.functionEditorText, {-1.f, 150.f});
                if (ImGui::Button("Apply Function Definition")) {
                    auto definition = Json::parse(document.functionEditorText, nullptr, false);
                    if (definition.is_object() && definition.contains("nodes") && definition["nodes"].is_array() &&
                        definition["nodes"].size() <= 64 && definition.contains("result") &&
                        definition["result"].is_number_integer() && document.functionEditorText.size() <= 65536) {
                        (*functions)[document.functionEditorName] = std::move(definition);
                        document.functionEditorError.clear();
                    } else {
                        document.functionEditorError = "A function requires a nodes array and an integer result node ID.";
                    }
                }
                if (!document.functionEditorError.empty()) {
                    ImGui::TextWrapped("%s", document.functionEditorError.c_str());
                }
            }
        }
    }
    if (ImGui::CollapsingHeader("Public Parameters")) {
        if (!graph.contains("parameters")) {
            if (ImGui::Button("Create Public Parameters")) {
                graph["parameters"] = Json::object();
            }
        }
        if (auto definitions = graph.find("parameters"); definitions != graph.end() && definitions->is_object()) {
            const auto add = [&](const char* button, Json initial, const char* type = nullptr) {
                if (definitions->size() >= 64 || !ImGui::Button(button)) {
                    return;
                }
                size_t index = 1;
                std::string key;
                do {
                    key = "Parameter" + std::to_string(index++);
                } while (definitions->contains(key));
                (*definitions)[key] = {{"label", key}, {"default", std::move(initial)}};
                if (type) {
                    (*definitions)[key]["type"] = type;
                }
            };
            add("Add Scalar", 0.f);
            ImGui::SameLine();
            add("Add Color", Json::array({1.f, 1.f, 1.f, 1.f}), "Color");
            ImGui::SameLine();
            add("Add Vector4", Json::array({0.f, 0.f, 0.f, 0.f}), "Float4");
            add("Add Vector2", Json::array({0.f, 0.f}));
            ImGui::SameLine();
            add("Add Vector3", Json::array({0.f, 0.f, 0.f}));
            ImGui::SameLine();
            add("Add Switch", false);
            add("Add Texture2D", "", "Texture2D");
            ImGui::SameLine();
            add("Add Sampler", "LinearRepeat", "Sampler");
            for (auto& [key, definition] : definitions->items()) {
                if (!definition.is_object() || !definition.contains("default")) {
                    continue;
                }
                ImGui::PushID(key.c_str());
                const auto label = definition.value("label", key);
                std::array<char, 128> name{};
                std::copy_n(label.data(), std::min(label.size(), name.size() - 1), name.data());
                if (ImGui::InputText("Label", name.data(), name.size())) {
                    definition["label"] = name.data();
                }
                ImGui::TextDisabled("ID: %s", key.c_str());
                for (const auto& [caption, field] : {std::pair{"Reference Name", "referenceName"}, std::pair{"Group", "group"},
                    std::pair{"Unit", "unit"}, std::pair{"Description", "description"}}) {
                    auto value = definition.value(field, std::string_view(field) == "referenceName" ? key : std::string{});
                    if (ImGui::InputText(caption, &value)) {
                        definition[field] = std::move(value);
                    }
                }
                int order = definition.value("order", 0);
                if (ImGui::InputInt("Display Order", &order)) {
                    definition["order"] = order;
                }
                for (const auto& [caption, field] : {std::pair{"Expose to Parameters", "exposeToParameters"},
                    std::pair{"Expose to Material Instance", "exposeToInstance"}, std::pair{"Accessible from Script", "accessibleFromScript"}}) {
                    bool enabled = definition.value(field, true);
                    if (ImGui::Checkbox(caption, &enabled)) {
                        definition[field] = enabled;
                    }
                }
                auto& initial = definition["default"];
                if (initial.is_number() || initial.is_array()) {
                    for (const auto& [caption, field] : {std::pair{"Minimum", "min"}, std::pair{"Maximum", "max"}}) {
                        ImGui::PushID(field);
                        bool enabled = definition.contains(field);
                        if (ImGui::Checkbox(caption, &enabled)) {
                            if (enabled) {
                                definition[field] = 0.f;
                            } else {
                                definition.erase(field);
                            }
                        }
                        if (enabled) {
                            ImGui::SameLine();
                            float bound = definition.value(field, 0.f);
                            if (ImGui::DragFloat("##Range", &bound, .01f)) {
                                definition[field] = bound;
                            }
                        }
                        ImGui::PopID();
                    }
                }
                const auto inferred = initial.is_boolean() ? std::string("Boolean") : initial.is_array() ?
                    (initial.size() == 4 ? "Color" : "Float" + std::to_string(initial.size())) : std::string("Float");
                const auto parameterType = definition.value("type", inferred);
                if (ImGui::BeginCombo("Type", parameterType.c_str())) {
                    for (const char* option : {"Float", "Float2", "Float3", "Float4", "Color", "Boolean", "Texture2D", "Sampler"}) {
                        if (!ImGui::Selectable(option, parameterType == option) || parameterType == option) {
                            continue;
                        }
                        const std::string_view selected(option);
                        const bool canKeepVector = (selected == "Color" || selected == "Float4") &&
                            (parameterType == "Color" || parameterType == "Float4");
                        definition["type"] = option;
                        if (!canKeepVector) {
                            if (selected == "Boolean") {
                                initial = false;
                            } else if (selected == "Sampler") {
                                initial = "LinearRepeat";
                            } else if (selected == "Texture2D") {
                                initial = "";
                            } else if (selected == "Float") {
                                initial = 0.f;
                            } else {
                                const size_t count = selected == "Color" ? 4 : static_cast<size_t>(selected.back() - '0');
                                initial = std::vector<float>(count, selected == "Color" ? 1.f : 0.f);
                            }
                            // 型変更前のベース材質の上書きだけ解除する。IDと各Instanceの保存値は維持する。
                            if (auto settings = asset.find("parameters"); settings != asset.end() && settings->is_object()) {
                                if (auto overridesById = settings->find("graphValues");
                                    overridesById != settings->end() && overridesById->is_object()) {
                                    overridesById->erase(key);
                                }
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                if (initial.is_string()) {
                    auto value = initial.get<std::string>();
                    if (ImGui::InputText("Default", &value)) {
                        initial = std::move(value);
                    }
                } else if (initial.is_boolean()) {
                    bool value = initial.get<bool>();
                    if (ImGui::Checkbox("Default", &value)) initial = value;
                } else if (initial.is_number()) {
                    float value = initial.get<float>();
                    if (ImGui::DragFloat("Default", &value, .01f)) {
                        initial = value;
                    }
                } else if (initial.is_array() && initial.size() >= 2 && initial.size() <= 4 &&
                    std::ranges::all_of(initial, [](const auto& value) { return value.is_number(); })) {
                    auto value = initial.get<std::vector<float>>();
                    const bool edited = value.size() == 4 && definition.value("type", std::string("Color")) == "Color" ?
                        ImGui::ColorEdit4("Default", value.data()) :
                        ImGui::DragScalarN("Default", ImGuiDataType_Float, value.data(), static_cast<int>(value.size()), .01f);
                    if (edited) {
                        initial = std::move(value);
                    }
                }
                ImGui::PopID();
            }
        }
    }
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
    ImGui::BeginDisabled(document.graphCompile.valid());
    const bool compile = ImGui::SmallButton("Compile Graph");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Auto Compile", &document.autoCompile);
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
    if (document.graphCompile.valid()) {
        ImGui::TextDisabled("Compiling graph library...");
    } else if (document.compiledGraph == snapshot) {
        if (document.compileSucceeded) {
            ImGui::TextDisabled("Graph library compiled");
        } else {
            ImGui::TextWrapped("%s", document.compileError.c_str());
        }
    }
    if (document.compiledGraph == snapshot && !document.generatedHlsl.empty() &&
        ImGui::CollapsingHeader("Generated HLSL")) {
        if (ImGui::SmallButton("Copy HLSL")) {
            ImGui::SetClipboardText(document.generatedHlsl.c_str());
        }
        ImGui::InputTextMultiline("##GraphHlsl", &document.generatedHlsl, ImVec2(-1, 180),
            ImGuiInputTextFlags_ReadOnly);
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
    if (!document.graphEditor) {
        document.graphEditor = std::make_unique<NodeEditor>();
        NodeEditorSession session(*document.graphEditor);
        for (const auto& [id, node] : index) {
            const auto position = node->find("position");
            std::array<float, 2> origin{30.f, static_cast<float>(id % 64) * 58.f};
            if (position != node->end() && position->is_array() && position->size() == 2 &&
                (*position)[0].is_number() && (*position)[1].is_number()) {
                const auto saved = position->get<std::array<float, 2>>();
                if (std::isfinite(saved[0]) && std::isfinite(saved[1])) {
                    origin = saved;
                }
            }
            document.graphEditor->SetNodePosition(id, origin);
        }
        document.graphEditor->SetNodePosition(0, {320, 50});
    }
    auto& editor = *document.graphEditor;
    NodeEditorSession session(editor);
    const auto operations = MaterialGraphOperations();
    if (nodes.size() < 64 && next <= 1000000) {
        const char* constant = nullptr;
        ImGui::SetNextItemWidth(130);
        if (ImGui::BeginCombo("##GraphConstant", "Add Constant")) {
            for (const char* type : {"Scalar", "Float2", "Float3", "Float4", "Color", "Boolean"}) {
                if (ImGui::Selectable(type)) {
                    constant = type;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        for (const char* kind : {"Scalar", "Float2", "Float3", "Float4", "Color", "Boolean", "StaticSwitch",
            "Parameter", "Function", "MakeAttributes", "BlendAttributes", "BreakAttributes", "PublicParameter", "CustomHlsl"}) {
            const std::string_view type(kind);
            const bool isConstant = type == "Scalar" || type.starts_with("Float") || type == "Color" || type == "Boolean";
            const bool create = isConstant ? constant && type == constant : ImGui::SmallButton(kind);
            if (create) {
                Json node{{"id", next}, {"type", kind}};
                if (std::string_view(kind) == "CustomHlsl") {
                    node["expression"] = "a";
                    node["fallback"] = 0.f;
                } else if (std::string_view(kind) == "Scalar") {
                    node["value"] = 1.f;
                } else if (type.starts_with("Float")) {
                    node["value"] = std::vector<float>(static_cast<size_t>(type.back() - '0'), 0.f);
                } else if (type == "Color") {
                    node["value"] = {1.f, 1.f, 1.f, 1.f};
                } else if (type == "Boolean") {
                    node["value"] = false;
                } else if (std::string_view(kind) == "MakeAttributes") {
                    node["fields"] = Json::object();
                } else if (std::string_view(kind) == "Parameter" || std::string_view(kind) == "BreakAttributes") {
                    node["property"] = fields[0];
                }
                const std::array<float, 2> position{30.f, 30.f + static_cast<float>(next % 6) * 45.f};
                node["position"] = position;
                nodes.push_back(std::move(node));
                editor.SetNodePosition(next, position);
                return;
            }
            if (!isConstant) {
                ImGui::SameLine();
            }
        }
        ImGui::NewLine();
        ImGui::SetNextItemWidth(165);
        std::string math;
        if (ImGui::BeginCombo("##GraphOperation", "Add Math Node")) {
            for (const auto& operation : operations) {
                if (ImGui::Selectable(operation.name.data())) math = operation.name;
            }
            ImGui::EndCombo();
        }
        if (!math.empty()) {
            const std::array<float, 2> position{30.f, 30.f + static_cast<float>(next % 6) * 45.f};
            nodes.push_back({{"id", next}, {"type", std::move(math)}, {"position", position}});
            editor.SetNodePosition(next, position);
            return;
        }
    }
    SearchBar("MaterialGraphSearch", document.graphSearch, "Find a node by type or ID");
    const ImGuiTextFilter filter(document.graphSearch.c_str());
    int focusNode = 0;
    if (!document.graphSearch.empty() && ImGui::BeginChild("GraphSearchResults", {0, 80}, ImGuiChildFlags_Borders)) {
        for (const auto& [id, node] : index) {
            const auto label = node->at("type").get<std::string>() + " #" + std::to_string(id);
            if (filter.PassFilter(label.c_str()) && ImGui::Selectable(label.c_str())) {
                focusNode = id;
            }
        }
    }
    if (!document.graphSearch.empty()) {
        ImGui::EndChild();
    }
    const bool frameGraph = ImGui::SmallButton("Fit Graph");
    {
        auto parameters = asset.value("parameters", Json::object());
        bool usesTexture = parameters.value("graphColorIncludesTexture", false);
        if (ImGui::Checkbox("Base Color Includes Texture", &usesTexture)) {
            parameters["graphColorIncludesTexture"] = usesTexture;
            asset["parameters"] = std::move(parameters);
        }
    }
    const auto drawLink = [&](int pin, const Json& json, const char* key) {
        const auto field = json.find(key);
        if (field != json.end() && field->is_number_integer() && index.contains(field->get<int>())) {
            editor.Link(pin, field->get<int>() * 16, pin);
        }
    };
    if (ImGui::BeginChild("MaterialGraphCanvas", {0, 320}, ImGuiChildFlags_Borders)) {
        const auto canvasSize = ImGui::GetContentRegionAvail();
        std::vector<NodeEditor::Layout> layouts;
        layouts.reserve(index.size() + 1);
        layouts.push_back({0, editor.NodePosition(0)});
        for (const auto& [id, node] : index) {
            layouts.push_back({id, editor.NodePosition(id)});
        }
        NodeEditorCanvas canvas(editor, document.graphZoom);
        for (const auto& [id, node] : index) {
            const auto& type = node->at("type").get_ref<const std::string&>();
            const auto operation = std::ranges::find(operations, std::string_view(type), &MaterialGraphOperation::name);
            editor.BeginNode(id);
            editor.BeginTitle();
            ImGui::TextUnformatted(type.c_str());
            editor.EndTitle();
            const bool textureSample = type == "TextureSample" || type == "WorldAlignedTexture" || type == "WorldAlignedNormal";
            if (type == "TextureObject" || type == "Sampler" || textureSample) {
                if (textureSample) {
                    editor.BeginInput(id * 16 + 1);
                    ImGui::TextUnformatted("Texture");
                    editor.EndInput();
                    editor.BeginInput(id * 16 + 2);
                    ImGui::TextUnformatted(type == "TextureSample" ? "UV" : "Tile Size");
                    editor.EndInput();
                    editor.BeginInput(id * 16 + 4);
                    ImGui::TextUnformatted("Sampler");
                    editor.EndInput();
                }
                editor.BeginStatic(id * 16 + 3);
                ImGui::PushID(id);
                if (!textureSample) {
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
                ImGui::PopID();
                editor.EndStatic();
            } else if (type == "MakeAttributes") {
                for (size_t field = 0; field < attributePins.size(); ++field) {
                    editor.BeginInput(id * 16 + attributePins[field]);
                    ImGui::TextUnformatted(attributeFields[field]);
                    editor.EndInput();
                }
            } else if (operation != operations.end() || type == "Function" || type == "StaticSwitch" ||
                type == "BlendAttributes" || type == "CustomHlsl") {
                if (operation == operations.end() || operation->pinCount >= 1) {
                    editor.BeginInput(id * 16 + 1);
                    ImGui::TextUnformatted(type == "StaticSwitch" ? "True" : "A");
                    editor.EndInput();
                }
                if (operation == operations.end() || operation->pinCount >= 2) {
                    editor.BeginInput(id * 16 + 2);
                    ImGui::TextUnformatted(type == "StaticSwitch" ? "False" : "B");
                    editor.EndInput();
                }
                if ((operation != operations.end() && operation->pinCount >= 3) || type == "BlendAttributes") {
                    editor.BeginInput(id * 16 + 4);
                    ImGui::TextUnformatted(type == "Combine" ? "Z" : type == "TilingOffset" ? "Offset" : "Weight");
                    editor.EndInput();
                }
                if (type == "Combine") {
                    editor.BeginInput(id * 16 + 6);
                    ImGui::TextUnformatted("W");
                    editor.EndInput();
                }
                if (type == "Swizzle" || type == "Split") {
                    editor.BeginStatic(id * 16 + 3);
                    ImGui::PushID(id);
                    auto channels = node->value("components", std::string(type == "Split" ? "x" : "xyz"));
                    ImGui::SetNextItemWidth(100);
                    if (ImGui::InputText("Components", &channels)) (*node)["components"] = std::move(channels);
                    ImGui::PopID();
                    editor.EndStatic();
                }
                if (type == "CustomHlsl") {
                    editor.BeginStatic(id * 16 + 3);
                    ImGui::PushID(id);
                    bool external = node->contains("source");
                    bool bodyMode = node->contains("body") || external;
                    if (ImGui::Checkbox("Function Body", &bodyMode)) {
                        if (bodyMode) {
                            (*node)["body"] = "return a;";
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
                        ImGui::SetNextItemWidth(260);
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
                        } else {
                            auto body = node->value("body", std::string("return a;"));
                            if (ImGui::InputTextMultiline("##Body", &body, ImVec2(260, 80))) {
                                (*node)["body"] = std::move(body);
                            }
                        }
                        text("Function Name", "functionName", "Evaluate");
                        text("Input A Name", "aName", "a");
                        text("Input B Name", "bName", "b");
                        constexpr const char* types[]{"float", "float2", "float3", "float4"};
                        const auto typeField = [&](const char* label, const char* key) {
                            const auto value = node->value(key, std::string("float4"));
                            const auto found = std::ranges::find(types, value);
                            int option = found == std::end(types) ? 3 : static_cast<int>(found - std::begin(types));
                            ImGui::SetNextItemWidth(120);
                            if (ImGui::Combo(label, &option, types, IM_ARRAYSIZE(types))) {
                                (*node)[key] = types[option];
                            }
                        };
                        typeField("Input A Type", "aType");
                        typeField("Input B Type", "bType");
                        typeField("Output Type", "outputType");
                        auto raySource = node->value("raySource", std::string{});
                        ImGui::SetNextItemWidth(260);
                        if (ImGui::InputText("DXR HLSL Reference", &raySource)) {
                            if (raySource.empty()) {
                                node->erase("raySource");
                            } else {
                                (*node)["raySource"] = raySource;
                            }
                        }
                        if (raySource.empty()) {
                            auto rayBody = node->value("rayBody", std::string{});
                            if (ImGui::InputTextMultiline("DXR Body", &rayBody, ImVec2(260, 60))) {
                                if (rayBody.empty()) {
                                    node->erase("rayBody");
                                } else {
                                    (*node)["rayBody"] = std::move(rayBody);
                                }
                            }
                        }
                    }
                    if (auto fallback = node->find("fallback"); fallback != node->end() && fallback->is_array() && fallback->size() == 4 &&
                        std::ranges::all_of(*fallback, [](const auto& value) { return value.is_number(); })) {
                        auto fallbackColor = fallback->get<std::array<float, 4>>();
                        if (ImGui::DragFloat4("Fallback", fallbackColor.data(), .01f)) {
                            (*node)["fallback"] = fallbackColor;
                        }
                    } else {
                        float fallbackValue = node->value("fallback", 0.f);
                        if (ImGui::DragFloat("Fallback", &fallbackValue, .01f)) {
                            (*node)["fallback"] = fallbackValue;
                        }
                        if (ImGui::SmallButton("Use float4 fallback")) {
                            (*node)["fallback"] = Json::array({fallbackValue, fallbackValue, fallbackValue, fallbackValue});
                        }
                    }
                    ImGui::PopID();
                    editor.EndStatic();
                }
                if (type == "StaticSwitch") {
                    editor.BeginStatic(id * 16 + 3);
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
                    editor.EndStatic();
                }
                if (type == "Function") {
                    editor.BeginStatic(id * 16 + 3);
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
                    editor.EndStatic();
                }
            } else {
                if (type == "BreakAttributes") {
                    editor.BeginInput(id * 16 + 1);
                    ImGui::TextUnformatted("Attributes");
                    editor.EndInput();
                }
                editor.BeginStatic(id * 16 + 3);
                ImGui::PushID(id);
                ImGui::SetNextItemWidth(98);
                if (type == "Scalar" || type == "Float") {
                    float value = (*node)["value"].is_number() ? (*node)["value"].get<float>() : 0;
                    if (ImGui::DragFloat("##value", &value, .01f)) {
                        (*node)["value"] = value;
                    }
                } else if (type == "Boolean") {
                    bool value = (*node)["value"].is_boolean() && (*node)["value"].get<bool>();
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
                    if (ImGui::ColorEdit4("##value", color.data(), ImGuiColorEditFlags_NoInputs)) {
                        (*node)["value"] = color;
                    }
                }
                if (type == "PublicParameter") {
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
                    const auto property = node->find("property");
                    const std::string name = property != node->end() && property->is_string() ?
                        property->get<std::string>() : "";
                    if (ImGui::BeginCombo("##parameter", name.c_str())) {
                        const size_t count = type == "BreakAttributes" ? attributeFields.size() : std::size(fields);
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
                editor.EndStatic();
            }
            editor.BeginOutput(id * 16);
            ImGui::TextUnformatted(type == "MakeAttributes" || type == "BlendAttributes" ? "Attributes" :
                type == "TextureObject" ? "Texture2D" : type == "Sampler" ? "Sampler" : "Value");
            editor.EndOutput();
            editor.EndNode();
        }
        editor.BeginNode(0);
        editor.BeginTitle();
        ImGui::TextUnformatted("Material Output");
        editor.EndTitle();
        for (int i = 0; i < 4; ++i) {
            editor.BeginInput(i + 1);
            ImGui::TextUnformatted(fields[i]);
            editor.EndInput();
        }
        editor.BeginInput(5);
        ImGui::TextUnformatted("Attributes");
        editor.EndInput();
        editor.BeginInput(6);
        ImGui::TextUnformatted("UV Offset");
        editor.EndInput();
        editor.BeginInput(7);
        ImGui::TextUnformatted("Opacity");
        editor.EndInput();
        editor.BeginInput(8);
        ImGui::TextUnformatted("World Normal");
        editor.EndInput();
        editor.BeginInput(9);
        ImGui::TextUnformatted("Ambient Occlusion");
        editor.EndInput();
        editor.BeginInput(10);
        ImGui::TextUnformatted("Opacity Mask");
        editor.EndInput();
        editor.EndNode();
        drawLink(5, outputs, "attributes");
        drawLink(6, outputs, "uvOffset");
        drawLink(7, outputs, "opacity");
        drawLink(8, outputs, "normal");
        drawLink(9, outputs, "ambientOcclusion");
        drawLink(10, outputs, "opacityMask");
        for (const auto& [id, node] : index) {
            if (node->at("type") == "MakeAttributes" && node->contains("fields")) {
                for (size_t field = 0; field < attributePins.size(); ++field) {
                    drawLink(id * 16 + attributePins[field], node->at("fields"), attributeFields[field]);
                }
            }
            drawLink(id * 16 + 1, *node, "a");
            drawLink(id * 16 + 2, *node, "b");
            drawLink(id * 16 + 4, *node, "weight");
            drawLink(id * 16 + 6, *node, "d");
        }
        for (int i = 0; i < 4; ++i) {
            drawLink(i + 1, outputs, fields[i]);
        }
        editor.MiniMap();
        canvas.Close();
        if (focusNode) {
            const auto selected = std::ranges::find(layouts, focusNode, &NodeEditor::Layout::id);
            editor.ClearSelection();
            editor.SelectNode(focusNode);
            document.graphZoom = editor.FrameAll({*selected}, {canvasSize.x, canvasSize.y}, document.graphZoom);
        } else if (frameGraph) {
            document.graphZoom = editor.FrameAll(layouts, {canvasSize.x, canvasSize.y}, document.graphZoom);
        }
        const auto setLink = [&](int pin, int source) {
            Json* target = nullptr;
            const char* key = nullptr;
            if (pin >= 1 && pin <= 10) {
                target = &outputs;
                constexpr std::array outputNames{"baseColor", "metallic", "roughness", "emissive", "attributes", "uvOffset", "opacity",
                    "normal", "ambientOcclusion", "opacityMask"};
                key = outputNames[pin - 1];
            } else if (const auto node = index.find(pin / 16); node != index.end()) {
                const int slot = pin % 16;
                if (node->second->at("type") == "MakeAttributes") {
                    const auto attribute = std::ranges::find(attributePins, slot);
                    if (attribute != attributePins.end()) {
                        target = &(*node->second)["fields"];
                        key = attributeFields[static_cast<size_t>(attribute - attributePins.begin())];
                    }
                } else if (slot == 1 || slot == 2 || slot == 4 || slot == 6) {
                    target = node->second;
                    key = slot == 6 ? "d" : slot == 4 ? "weight" : slot == 1 ? "a" : "b";
                }
            }
            if (target && source) {
                const auto& sourceType = index.at(source)->at("type");
                const bool bundle = sourceType == "MakeAttributes" || sourceType == "BlendAttributes";
                bool expectsBundle = pin == 5;
                const bool resourceValue = sourceType == "TextureObject" || sourceType == "Sampler";
                bool expectsResource = false;
                if (pin >= 16) {
                    const auto& targetType = index.at(pin / 16)->at("type");
                    expectsBundle = targetType == "BreakAttributes" ||
                        (targetType == "BlendAttributes" && pin % 16 != 4);
                    expectsResource = (targetType == "TextureSample" || targetType == "WorldAlignedTexture" ||
                        targetType == "WorldAlignedNormal") && (pin % 16 == 1 || pin % 16 == 4);
                    if (expectsResource && sourceType != "Function" &&
                        sourceType != (pin % 16 == 1 ? "TextureObject" : "Sampler")) {
                        return;
                    }
                }
                // 外部 Function の出力型はアセット解決後のコンパイル時に検査する。
                if (bundle == expectsBundle && (resourceValue == expectsResource || sourceType == "Function")) {
                    (*target)[key] = source;
                }
            } else if (target) {
                target->erase(key);
            }
        };
        int from = 0, to = 0;
        if (editor.LinkDestroyed(to)) {
            setLink(to, 0);
        }
        if (editor.LinkCreated(from, to) && from % 16 == 0 && index.contains(from / 16) && from / 16 != to / 16) {
            setLink(to, from / 16);
        }
        for (const auto& [id, node] : index) {
            const auto position = editor.NodePosition(id);
            const auto previous = std::ranges::find(layouts, id, &NodeEditor::Layout::id);
            if (position != previous->position) {
                (*node)["position"] = position;
            }
        }
    }
    ImGui::EndChild();
    const auto selected = editor.SelectedNodes();
    if (selected.size() == 1) {
        const int id = selected.front();
        if (id == 0) {
            ImGui::SeparatorText("Material Output");
            for (const char* field : fields) {
                ImGui::BulletText("%s: %s", field, outputs.contains(field) ? "Connected" : "Material parameter");
            }
        } else if (const auto node = index.find(id); node != index.end()) {
            const auto& type = node->second->at("type").get_ref<const std::string&>();
            ImGui::SeparatorText("Selected Node");
            const auto label = type + " #" + std::to_string(id);
            ImGui::TextUnformatted(label.c_str());
            if (type != "MakeAttributes" && type != "BlendAttributes") {
                if (ImGui::SmallButton(document.previewNode == id ? "Stop Node Preview" : "Preview Node")) {
                    document.previewNode = document.previewNode == id ? 0 : id;
                }
            }
            if (type == "Add" || type == "Multiply") {
                ImGui::TextDisabled("A: %s / B: %s", node->second->contains("a") ? "Connected" : "Default",
                    node->second->contains("b") ? "Connected" : "Default");
            }
            if (type == "Function") {
                auto arguments = node->second->value("arguments", Json::object());
                if (arguments.is_object()) {
                    std::string removed;
                    for (auto& [port, link] : arguments.items()) {
                        ImGui::PushID(port.c_str());
                        if (ImGui::SmallButton("Remove")) {
                            removed = port;
                        }
                        ImGui::SameLine();
                        const auto linkLabel = link.is_number_integer() ? "Node " + std::to_string(link.get<int>()) : "Unassigned";
                        if (ImGui::BeginCombo(port.c_str(), linkLabel.c_str())) {
                            for (const auto& [candidate, definition] : index) {
                                if (candidate == id) continue;
                                const auto choice = definition->value("type", std::string{}) + " #" + std::to_string(candidate);
                                if (ImGui::Selectable(choice.c_str(), link == candidate)) {
                                    link = candidate;
                                    (*node->second)["arguments"] = arguments;
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::PopID();
                    }
                    if (!removed.empty()) {
                        arguments.erase(removed);
                        (*node->second)["arguments"] = arguments;
                    }
                    ImGui::InputText("Input Name", &document.functionEditorName);
                    if (ImGui::SmallButton("Add Input Link") && arguments.size() < 32 &&
                        !document.functionEditorName.empty() && index.size() > 1) {
                        const int candidate = index.begin()->first == id ? std::next(index.begin())->first : index.begin()->first;
                        arguments[document.functionEditorName] = candidate;
                        (*node->second)["arguments"] = std::move(arguments);
                    }
                }
            }
        }
    }
    if (!selected.empty() && ImGui::Button("Extract Material Function")) {
        try {
            ExtractMaterialFunction(graph, selected, next, project, engine, file, editor.NodePosition(selected.front()), catalog);
            editor.ClearSelection();
            for (const auto& node : graph.at("nodes")) {
                const auto id = node.at("id").get<int>();
                if (id >= next) editor.SetNodePosition(id, node.at("position").get<std::array<float, 2>>());
            }
            document.functionEditorError.clear();
            return;
        } catch (const std::exception& error) {
            document.functionEditorError = error.what();
        }
    }
    if (!selected.empty() && ImGui::Button("Delete selected nodes")) {
        if (std::ranges::find(selected, document.previewNode) != selected.end()) document.previewNode = 0;
        const auto removeLinks = [&](Json& document, const char* key) {
            const auto field = document.find(key);
            if (field != document.end() && field->is_number_integer() &&
                std::ranges::find(selected, field->get<int>()) != selected.end()) {
                document.erase(field);
            }
        };
        for (const auto& [id, node] : index) {
            removeLinks(*node, "a");
            removeLinks(*node, "b");
            removeLinks(*node, "weight");
            removeLinks(*node, "d");
            if (auto bundle = node->find("fields"); bundle != node->end() && bundle->is_object()) {
                for (const char* field : fields) {
                    removeLinks(*bundle, field);
                }
            }
            if (auto links = node->find("arguments"); links != node->end() && links->is_object()) {
                auto& connectedPorts = links->get_ref<Json::object_t&>();
                std::erase_if(connectedPorts, [&](const auto& link) {
                    return link.second.is_number_integer() &&
                        std::ranges::find(selected, link.second.template get<int>()) != selected.end();
                });
            }
        }
        for (const auto* field : fields) {
            removeLinks(outputs, field);
        }
        removeLinks(outputs, "attributes");
        removeLinks(outputs, "uvOffset");
        removeLinks(outputs, "opacity");
        removeLinks(outputs, "opacityMask");
        removeLinks(outputs, "normal");
        removeLinks(outputs, "ambientOcclusion");
        for (auto node = nodes.begin(); node != nodes.end();) {
            if (std::ranges::find(selected, node->at("id").get<int>()) != selected.end()) {
                node = nodes.erase(node);
            } else {
                ++node;
            }
        }
        editor.ClearSelection();
    }
    if (ImGui::Button("Remove material graph")) {
        asset.erase("graph");
        // Sessionが終了するまでNodeEditorは保持する。
    }
}

void DrawMaterialFunctionDocument(ContentBrowserServices& service, const std::filesystem::path& file) {
    if (file.extension() != ".nxmatfunc") {
        return;
    }
    const auto owner = service.RootFor(file);
    if (!owner) {
        return;
    }
    const auto& source = service.roots[*owner];
    const auto read = [&] {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    auto& document = service.materialDocuments[file];
    if (!document) {
        document = std::make_shared<MaterialInspectorDocument>();
        document->original = read();
        document->standaloneFunctionText = document->original;
    }
    ImGui::SeparatorText("Material Function");
    ImGui::InputTextMultiline("##FunctionDefinition", &document->standaloneFunctionText, ImVec2(-1, 240),
        source.readOnly || source.id != "Content" ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None);
    if (!source.readOnly && source.id == "Content" && ImGui::Button("Save Function")) {
        try {
            const auto definition = Json::parse(document->standaloneFunctionText);
            if (definition.at("version") != 1 || !definition.at("outputs").is_object() ||
                definition.at("outputs").empty() || document->standaloneFunctionText.size() > 65536) {
                throw std::runtime_error("invalid Material Function document");
            }
            std::filesystem::path engine;
            for (const auto& root : service.roots) {
                if (root.id == "Engine") engine = root.catalog->Root();
            }
            // 各出力を呼び出し、保存前にピン、依存関係、生成HLSLを検証する。
            for (const auto& [name, port] : definition.at("outputs").items()) {
                const Json call{{"id", 1}, {"type", "Function"}, {"function", "Edited"}, {"output", name}};
                const Json graph{{"nodes", Json::array({call})}, {"outputs", {{"uvOffset", 1}}},
                    {"functions", {{"Edited", definition}}}};
                const auto generated = GenerateMaterialGraphHlsl(Json{{"graph", graph}}.dump(), source.catalog->Root(), engine);
                if (!generated) {
                    throw std::runtime_error(generated.error().GetMessageText());
                }
            }
            if (document->original != read()) {
                throw std::runtime_error("Material Function changed on disk. Reload before saving.");
            }
            const auto saved = WriteFileAtomically(file, document->standaloneFunctionText);
            if (!saved) {
                throw std::runtime_error(saved.error().GetMessageText());
            }
            document->original = document->standaloneFunctionText;
            document->functionEditorError.clear();
        } catch (const std::exception& error) {
            document->functionEditorError = error.what();
        }
    }
    if (ImGui::Button("Reload Function")) {
        document->original = read();
        document->standaloneFunctionText = document->original;
        document->functionEditorError.clear();
    }
    if (!document->functionEditorError.empty()) {
        ImGui::TextWrapped("%s", document->functionEditorError.c_str());
    }
}

std::filesystem::path UniqueMaterialCopy(const std::filesystem::path& file, std::wstring_view extension) {
    for (int suffix = 1; suffix < 10000; ++suffix) {
        const auto candidate = file.parent_path() /
            (file.stem().wstring() + L"_" + std::to_wstring(suffix) + std::wstring(extension));
        if (!std::filesystem::exists(candidate)) return candidate;
    }
    throw std::runtime_error("Could not allocate a unique material asset name.");
}

void DrawMaterialTemplateDocument(const EditorContext& context, ContentBrowserServices& service,
    const std::filesystem::path& file) {
    if (file.extension() != ".nxmattemplate") return;
    const auto owner = service.RootFor(file);
    if (!owner) return;
    const auto& source = service.roots[*owner];
    const auto read = [&] {
        if (std::filesystem::file_size(file) > 65536) throw std::runtime_error("Material Template exceeds 64 KiB.");
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    auto& document = service.materialDocuments[file];
    if (!document) {
        document = std::make_shared<MaterialInspectorDocument>();
        try {
            document->original = read();
            document->versioned = Json::parse(document->original);
            if (document->versioned.at("version") != 1 ||
                document->versioned.at("material").contains("parent")) {
                throw std::runtime_error("Invalid Material Template.");
            }
        } catch (const std::exception& error) {
            document->versioned = nullptr;
            document->error = error.what();
        }
    }
    ImGui::SeparatorText("Material Template");
    if (document->versioned.is_object()) {
        auto& asset = document->versioned;
        ImGui::BeginDisabled(source.readOnly || source.id != "Content" || context.session.IsPlaying());
        for (const auto& [key, label] : {std::pair{"name", "Name"}, std::pair{"description", "Description"},
                                        std::pair{"category", "Category"}}) {
            auto value = asset.value(key, std::string{});
            if (ImGui::InputText(label, &value)) asset[key] = std::move(value);
        }
        try {
            if (ImGui::Button("Save Template")) {
                if (document->original != read()) throw std::runtime_error("Template changed on disk.");
                const auto contents = asset.dump(2) + "\n";
                if (contents.size() > 65536) throw std::runtime_error("Material Template exceeds 64 KiB.");
                const auto saved = WriteFileAtomically(file, contents);
                if (!saved) throw std::runtime_error(saved.error().GetMessageText());
                document->original = contents;
                document->error.clear();
            }
            if (ImGui::Button("Create Material")) {
                std::filesystem::path engine;
                for (const auto& root : service.roots) {
                    if (root.id == "Engine") engine = root.catalog->Root();
                }
                const auto candidate = UniqueMaterialCopy(file, L".nxmat");
                const auto saved = SaveMaterialAsset(source.catalog->Root(), engine, candidate, asset.at("material").dump(2) + "\n");
                if (!saved) throw std::runtime_error(saved.error().GetMessageText());
                const auto identity = source.catalog->StableReference(candidate);
                if (!identity) throw std::runtime_error(identity.error().GetMessageText());
                source.catalog->Refresh();
                service.revealAsset = candidate;
                service.materialEditorFile = candidate;
                document->error.clear();
            }
        } catch (const std::exception& error) {
            document->error = error.what();
        }
        ImGui::EndDisabled();
    }
    if (!document->error.empty()) ImGui::TextWrapped("%s", document->error.c_str());
}

void DrawMaterialDocument(const EditorContext& context, ContentBrowserServices& service,
    const std::filesystem::path& file, bool editorPanel = false) {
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
            context.properties.History().Record({"cb.saveAsset",
                [write, before, next] {
                    return write(before, next).has_value();
                },
                [write, before, next] {
                    return write(next, before).has_value();
                }});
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
    if (editorPanel) {
        ImGui::BeginDisabled(!editable || !dirty || !document->versioned.is_object());
        if (ImGui::Button(context.text.Text("cb.saveAsset").c_str())) {
            save();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!editable || !dirty || !document->versioned.is_object());
        apply = ImGui::Button("Apply");
        ImGui::EndDisabled();
        const auto restore = [&](const char* label, auto& from, auto& to) {
            ImGui::SameLine();
            ImGui::BeginDisabled(!editable || from.empty());
            if (ImGui::Button(label)) {
                to.push_back(std::move(document->versioned));
                document->versioned = std::move(from.back());
                from.pop_back();
                document->graphEditor.reset();
                document->editing = false;
            }
            ImGui::EndDisabled();
        };
        restore("Undo", document->undo, document->redo);
        restore("Redo", document->redo, document->undo);
        ImGui::SameLine();
    }
    if (ImGui::Button(context.text.Text("material.reload").c_str())) {
        if (dirty) {
            ImGui::OpenPopup("Discard Material Edits");
        } else {
            reload();
        }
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
    if (editorPanel) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", readOnly ? "Read-only" :
            document->versioned != document->saved ? "Unsaved" : "Saved");
    }
    auto& asset = document->versioned;
    const auto beforeEdit = editable ? asset : Json{};
    bool refreshPreview = false;
    const bool split = editorPanel && ImGui::BeginTable("MaterialLayout", 2,
        ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp);
    if (split) {
        ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableSetupColumn("Editor", ImGuiTableColumnFlags_WidthStretch, 1.f);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted("Preview");
        constexpr const char* shapes[]{"Sphere", "Cube", "Plane", "Model", "Cylinder"};
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::Combo("##PreviewShape", &service.materialPreviewShape, shapes, IM_ARRAYSIZE(shapes));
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
        ImGui::SliderFloat("##PreviewScale", &service.materialPreviewScale, .01f, 50.f,
            "Scale %.2f", ImGuiSliderFlags_Logarithmic);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x);
        ImGui::Combo("##PreviewChannel", &service.materialPreviewChannel, modes, IM_ARRAYSIZE(modes));
        ImGui::SetNextItemWidth(std::max(1.f, ImGui::GetContentRegionAvail().x - 55.f));
        ImGui::SliderFloat("##PreviewZoom", &service.materialPreviewZoom, .6f, 1.6f, "Zoom %.2fx");
        ImGui::SameLine();
        if (ImGui::Button("Fit")) {
            service.materialPreviewZoom = 1.f;
            service.materialPreviewCameraPosition = {};
            service.materialPreviewCameraRotation = {};
        }
        if (ImGui::CollapsingHeader("Preview Settings")) {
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
        }
        if (service.materialPreviewPlaying) {
            service.materialPreviewTime = std::fmod(service.materialPreviewTime +
                std::clamp(ImGui::GetIO().DeltaTime, 0.f, .1f) * service.materialPreviewSpeed, 300.f);
        }
        ImGui::BeginDisabled(!editable);
        ImGui::Checkbox("Auto Apply", &document->autoApply);
        ImGui::EndDisabled();
        ImGui::Checkbox("Live Preview", &document->livePreview);
        ImGui::Checkbox("Compare Saved", &document->compareSaved);
        if (document->compareSaved) {
            ImGui::TextDisabled("Saved (left) / Draft (right)");
        }
        if (document->previewNode) {
            ImGui::Text("Node %d", document->previewNode);
            ImGui::SameLine();
            if (ImGui::SmallButton("Show Material")) document->previewNode = 0;
        }
        ImGui::BeginDisabled(document->livePreview || service.materialPreviewRequest.empty());
        refreshPreview = ImGui::Button("Refresh Preview");
        ImGui::EndDisabled();
        const auto image = context.viewport && !service.materialPreviewRequest.empty() &&
            service.materialPreviewRendered == service.materialPreviewRequest ?
            context.viewport->CameraPreviewImage() : std::nullopt;
        if (image && image->IsValid()) {
            const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
            ImGui::Image(static_cast<ImTextureID>(image->nativeId), {width, width * 9 / 16});
        } else if (!service.materialPreviewRequest.empty()) {
            ImGui::TextDisabled("%s", context.text.Text("viewport.previewPending").c_str());
        }
        if (!document->previewError.empty()) {
            ImGui::TextWrapped("%s", document->previewError.c_str());
        }
        ImGui::TableNextColumn();
    }
    if (asset.is_object()) {
        const bool tabs = editorPanel && ImGui::BeginTabBar("MaterialTabs");
        const bool parameters = !editorPanel || (tabs && ImGui::BeginTabItem(instance ? "Instance" : "Parameters"));
        if (parameters) {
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
                if (ImGui::BeginCombo(context.text.Text("material.template").c_str(), shader.c_str())) {
                    for (const char* choice : {"StandardPBR", "Blockout", "Unlit", "Emissive", "Transparent"}) {
                        if (ImGui::Selectable(choice, shader == choice)) {
                            asset["template"] = choice;
                        }
                    }
                    ImGui::EndCombo();
                }
                if (editable && ImGui::Button("Save as Template")) {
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
                if (ImGui::DragFloat(context.text.Text(label).c_str(), &value, .01f, low, high, "%.3f",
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
            if (ImGui::ColorEdit4(context.text.Text("material.baseColor").c_str(), color.data())) {
                values["baseColor"] = color;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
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
            if (!hadParameters && values.empty()) {
                asset.erase("parameters");
            }
            if (!editorPanel && ImGui::Button(context.text.Text("cb.saveAsset").c_str())) {
                save();
            }
            ImGui::EndDisabled();
            if (tabs) {
                ImGui::EndTabItem();
            }
        }
        if (tabs) {
            if (!instance && ImGui::BeginTabItem("Graph")) {
                if (editable) {
                    if (ImGui::Button("Create Graph Copy")) {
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
                    }
                    DrawMaterialGraph(*document, project, engine, file, *source.catalog);
                } else {
                    ImGui::TextDisabled("Graph editing is unavailable while the material is read-only.");
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    if (editable) {
        const bool active = ImGui::IsAnyItemActive();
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
    if (!document->error.empty()) {
        ImGui::TextWrapped("%s", document->error.c_str());
    }
    if (split) {
        ImGui::EndTable();
    }
    if (editorPanel) {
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
    ImGui::PopID();
}
} // namespace
std::string_view MaterialEditorPanel::Id() const noexcept {
    return "MaterialEditor";
}

std::string_view MaterialEditorPanel::TitleKey() const noexcept {
    return "panel.materialEditor";
}

std::array<float, 2> MaterialEditorPanel::InitialSize() const noexcept {
    return {1040, 720};
}

void MaterialEditorPanel::Draw(const EditorContext& context) {
    if (!context.browser || context.browser->materialEditorFile.empty()) {
        ImGui::TextUnformatted(context.text.Text("material.openHint").c_str());
        return;
    }
    auto& service = *context.browser;
    const auto file = service.materialEditorFile;
    ImGui::TextUnformatted(AssetCatalog::Utf8(file.filename()).c_str());
    const auto owner = service.RootFor(file);
    if (owner && !context.session.IsPlaying()) {
        const auto& root = service.roots[*owner];
        if (root.id == "Content" || root.engine) {
            // RendererにはEditorの絶対パスを渡さず、登録ルート内で解決する。
            service.materialPreviewRequest = (root.engine ? "engine://" : "") +
                AssetCatalog::Utf8(file.lexically_relative(root.catalog->Root()));
        }
    }
    DrawMaterialDocument(context, service, file, true);
}

bool DrawContentAssetInspector(const EditorContext &context) {
    // Drag中は既存Entity Detailsを維持し、Texture/Model/Sourceのdrop領域を隠さない。
    if (ImGui::GetDragDropPayload()) {
        return false;
    }
    if (!context.browser || !context.browser->SelectionActive(context.selection.Revision())) {
        return false;
    }
    auto &service = *context.browser;
    service.Poll();
    const auto selected = service.Selected();
    if (selected.empty()) {
        return false;
    }
    const auto &file = selected.back();
    ImGui::TextWrapped("%s", AssetCatalog::Utf8(file.filename()).c_str());
    ImGui::TextDisabled("%zu selected", selected.size());
    ImGui::Separator();
    ImGui::TextWrapped("%s", AssetCatalog::Utf8(file).c_str());
    if (ImGui::Button(context.text.Text("cb.entityProperties").c_str())) {
        service.ClearSelection();
        return true;
    }
    DrawMaterialDocument(context, service, file);
    DrawMaterialFunctionDocument(service, file);
    DrawMaterialTemplateDocument(context, service, file);
    if (service.documents.Dirty(file)) {
        EditorIcon("dirty");
        ImGui::SameLine();
        ImGui::TextUnformatted(context.text.Text("cb.unsaved").c_str());
        if (ImGui::Button(context.text.Text("cb.saveAsset").c_str())) {
            const auto result = service.documents.Save(file);
            if (!result) {
                ImGui::TextWrapped("%s", result.error().GetMessageText().c_str());
            }
        }
    }
    if (service.metadata.Busy()) {
        EditorIcon("loading");
        ImGui::SameLine();
        ImGui::TextUnformatted(context.text.Text("cb.readMetadata").c_str());
    }
    if (const auto &metadata = service.metadata.Value()) {
        if (!metadata->guid.empty()) {
            ImGui::TextWrapped("GUID: %s", metadata->guid.c_str());
        }
        const auto root = service.RootFor(file);
        if (root && !metadata->guid.empty()) {
            const auto origin = service.Origin({service.roots[*root].id, "asset://" + metadata->guid});
            if (origin) {
                ImGui::TextWrapped("%s: %s", context.text.Text("cb.importOrigin").c_str(),
                                   AssetCatalog::Utf8(origin->source).c_str());
            }
        }
        if (!metadata->language.empty()) {
            ImGui::Text("Language: %s", metadata->language.c_str());
        }
        if (!metadata->nameSpace.empty()) {
            ImGui::TextWrapped("Namespace: %s", metadata->nameSpace.c_str());
        }
        if (!metadata->className.empty()) {
            ImGui::TextWrapped("Class: %s", metadata->className.c_str());
        }
        for (const auto &[name, value] : metadata->fields) {
            ImGui::TextWrapped("%s: %s", name.c_str(), value.c_str());
        }
        if (!metadata->error.empty()) {
            EditorIcon("warning");
            ImGui::SameLine();
            ImGui::TextWrapped("%s", metadata->error.c_str());
        }
    }
    if (ImGui::Button(context.text.Text("cb.dependencies").c_str())) {
        service.Select(std::vector<std::filesystem::path>(selected.begin(), selected.end()),
                       context.selection.Revision(), ContentInspectorMode::Dependencies);
    }
    ImGui::SameLine();
    if (ImGui::Button(context.text.Text("cb.references").c_str())) {
        service.Select(std::vector<std::filesystem::path>(selected.begin(), selected.end()),
                       context.selection.Revision(), ContentInspectorMode::References);
    }
    if (service.InspectorMode() != ContentInspectorMode::Metadata) {
        service.dependencies.Request(service.GraphRoots());
        if (service.dependencies.Busy()) {
            EditorIcon("loading");
            ImGui::SameLine();
            ImGui::TextUnformatted(context.text.Text("cb.buildDependencies").c_str());
        }
        const auto graph = service.dependencies.Snapshot();
        if (service.InspectorMode() == ContentInspectorMode::References) {
            const auto found = graph->references.find(file);
            if (found != graph->references.end()) {
                for (const auto &from : found->second) {
                    ImGui::BulletText("%s", AssetCatalog::Utf8(from).c_str());
                }
            } else if (!service.dependencies.Busy()) {
                ImGui::TextUnformatted(context.text.Text("cb.noReferences").c_str());
            }
        } else {
            const auto found = graph->files.find(file);
            if (found != graph->files.end()) {
                for (const auto &dependency : found->second.dependencies) {
                    EditorIcon(dependency.missing ? "missing" : "file");
                    ImGui::SameLine();
                    ImGui::TextWrapped("%s%s", dependency.reference.c_str(), dependency.missing ? " (missing)" : "");
                }
            }
        }
        if (!service.dependencies.ErrorText().empty()) {
            ImGui::TextWrapped("%s", service.dependencies.ErrorText().c_str());
        }
        size_t warningCount = 0;
        for (const auto &warning : graph->warnings) {
            if (++warningCount > 100) {
                break;
            }
            ImGui::TextWrapped("%s", warning.c_str());
        }
    }
    return true;
}
} // namespace NexusEngine::UI
