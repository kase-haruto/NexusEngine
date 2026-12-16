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
#include "Graphics/Material/MaterialGraphDefaults.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include <future>
#include "Platform/FileSystem/AtomicFile.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Services/PropertyEditService.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Gui/Nodes/NodeEditor.h"
#include "Editor/Gui/Widgets/SearchBar.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Widgets/PreviewOrbit.h"
#include "ThirdParty/imgui/imgui_internal.h"
#include <fstream>
#include <algorithm>
#include <chrono>
#include <charconv>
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
    int dragPin = 0;
    int editingPin = 0;
    std::array<float, 3> operandDraft{}; //< 数値ドラッグの確定までアセットは変更しない。
    UI::NodeEditor::ContextHit graphContext{};
    std::array<float, 2> graphOutputPosition{320.f, 50.f};
    std::map<int, std::array<float, 2>> graphFallbackPositions; //< 配置を持たない旧ノードの表示用
    std::array<float, 2> graphPanning{}; //< Undo/RedoでNodeEditorを再生成しても視点を復元する。
    std::optional<int> diagnosticNode;
    bool graphMoving = false;
    std::vector<int> pendingSelection; //< 次フレームでノード寸法が確定してから選択する。
    std::string graphActionMessage;
    std::string compileStatus; //< 下部ステータスと診断ポップアップで共有する。
    std::vector<int> selection;
    bool frameGraph = true;
    struct GraphCompileResult {
        std::string graph, hlsl;
        Result<std::vector<uint8_t>> code;
    };
    std::future<GraphCompileResult> graphCompile;
    std::string requestedGraph, compiledGraph, compileError, generatedHlsl;
    bool compileSucceeded = false;
    bool autoCompile = false;
    std::string functionEditorName, functionEditorText, functionEditorError, functionInputName;
    std::string standaloneFunctionText;
    int previewNode = 0;
    int evaluatedPreviewNode = 0;
    std::string nodePreviewBytes;
    std::optional<ResolvedMaterialAsset> nodePreview;
    std::chrono::steady_clock::time_point nextExternalPreviewPoll;
};
}

namespace NexusEngine {
// グラフ編集と同一の保存スナップショットを基準にタブの印を決める。
bool ContentBrowserServices::MaterialDirty(const std::filesystem::path& file) const {
    const auto it = materialDocuments.find(file);
    return it != materialDocuments.end() && it->second && it->second->versioned != it->second->saved;
}
}

namespace NexusEngine::UI {
namespace {
using Json = nlohmann::json;

bool MaterialToolbarButton(const char* icon, const char* label) {
    const auto* texture = FindEditorIcon(icon);
    if (!texture) {
        return ImGui::Button(label);
    }
    // 画像とラベルを単一のボタン領域に含め、ラベルの配置だけを右へずらす。
    const float side = ImGui::GetFontSize();
    const auto& style = ImGui::GetStyle();
    const float iconSpace = side + style.ItemInnerSpacing.x;
    const auto labelSize = ImGui::CalcTextSize(label);
    const bool pressed = ImGui::Button((std::string("##") + label).c_str(),
        {labelSize.x + iconSpace + style.FramePadding.x * 2, ImGui::GetFrameHeight()});
    const auto min = ImGui::GetItemRectMin();
    const ImVec2 content{min.x + style.FramePadding.x, min.y + style.FramePadding.y};
    const auto region = ResolveEditorIconRegion(*texture, side);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddImage(*texture, content, {content.x + side, content.y + side},
        region.uv0, region.uv1, ImGui::GetColorU32(region.tint));
    draw->AddText({content.x + iconSpace, content.y}, ImGui::GetColorU32(ImGuiCol_Text), label);
    return pressed;
}


std::string MaterialFieldLabel(std::string_view caption, const char* id, bool compact) {
    auto label = std::string(caption) + "###" + id;
    const float labelWidth = std::min(125.f, ImGui::GetContentRegionAvail().x * .48f) - ImGui::GetStyle().ItemInnerSpacing.x;
    if (compact && ImGui::CalcTextSize(caption.data(), caption.data() + caption.size()).x > labelWidth) {
        ImGui::TextWrapped("%.*s", static_cast<int>(caption.size()), caption.data());
        ImGui::SetNextItemWidth(-FLT_MIN);
        label = std::string("###") + id;
    }
    return label;
}

std::filesystem::path MaterialLayoutPath(const EditorSettingsStore& settings) {
    return settings.UserDirectory() / "MaterialEditorLayout.json";
}

void LoadMaterialLayout(MaterialEditorLayout& layout, const EditorSettingsStore* settings) {
    if (layout.initialized || !settings) {
        return;
    }
    layout.initialized = true;
    std::ifstream file(MaterialLayoutPath(*settings), std::ios::binary);
    if (!file) {
        return;
    }
    const auto data = Json::parse(file, nullptr, false);
    if (!data.is_object()) {
        layout.message = "Could not load Material Editor layout";
        return;
    }
    const auto read = [&](const char* key, auto& target) {
        if (const auto value = data.find(key); value != data.end()) {
            if constexpr (std::is_same_v<std::remove_reference_t<decltype(target)>, bool>) {
                if (value->is_boolean()) {
                    target = value->get<bool>();
                }
            } else if (value->is_number()) {
                const float fraction = value->get<float>();
                if (std::isfinite(fraction)) {
                    target = std::clamp(fraction, .1f, .7f);
                }
            }
        }
    };
    read("preview", layout.preview);
    read("details", layout.details);
    read("maximized", layout.maximized);
    read("left", layout.left);
    read("right", layout.right);
    read("focusLeft", layout.focusLeft);
}

void DrawMaterialLayoutMenu(MaterialEditorLayout& layout, const EditorSettingsStore* settings) {
    if (EditorIconButton("view_details", "Layout")) {
        ImGui::OpenPopup("Material Layout");
    }
    if (!ImGui::BeginPopup("Material Layout")) {
        return;
    }
    if (ImGui::MenuItem("Three panes", nullptr, layout.preview && layout.details && !layout.maximized)) {
        layout.preview = true;
        layout.details = true;
        layout.maximized = false;
    }
    if (ImGui::MenuItem("Graph focus", nullptr, layout.preview && !layout.details && !layout.maximized)) {
        layout.preview = true;
        layout.details = false;
        layout.maximized = false;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Preview / Material Settings", nullptr, &layout.preview) ||
        ImGui::MenuItem("Details / Parameters / Functions", nullptr, &layout.details)) {
        layout.maximized = false;
    }
    ImGui::MenuItem(layout.maximized ? "Restore Graph" : "Maximize Graph", nullptr, &layout.maximized);
    ImGui::Separator();
    if (ImGui::MenuItem("Save Layout", nullptr, false, settings != nullptr)) {
        const Json data{{"preview", layout.preview}, {"details", layout.details}, {"maximized", layout.maximized},
            {"left", layout.left}, {"right", layout.right}, {"focusLeft", layout.focusLeft}};
        const auto saved = WriteFileAtomically(MaterialLayoutPath(*settings), data.dump(2) + "\n");
        layout.message = saved ? "Layout saved" : saved.error().GetMessageText();
    }
    if (ImGui::MenuItem("Reset Layout")) {
        auto clipboard = std::move(layout.graphClipboard);
        layout = {};
        layout.graphClipboard = std::move(clipboard);
        layout.initialized = true;
        // リセットも保存済みのレイアウトに反映し、次回起動時に古い配置へ戻さない。
        if (settings) {
            const auto saved = WriteFileAtomically(MaterialLayoutPath(*settings), "{}\n");
            layout.message = saved ? "Layout reset" : saved.error().GetMessageText();
        }
    }
    ImGui::EndPopup();
}

void DrawMaterialSplitter(const char* id, float width, float height, float total, float direction,
    float current, float minimum, float maximum, float& fraction) {
    ImGui::SameLine(0.f, 0.f);
    ImGui::InvisibleButton(id, {width, height});
    const bool active = ImGui::IsItemActive();
    const bool hover = ImGui::IsItemHovered();
    if (active || hover) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    }
    const auto idKey = ImGui::GetItemID();
    auto* storage = ImGui::GetStateStorage();
    if (ImGui::IsItemActivated()) {
        storage->SetFloat(idKey, current);
    }
    const float delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.f).x;
    if ((active || ImGui::IsItemDeactivated()) && delta != 0.f) {
        // 押下時点からの総移動を使い、表示幅のクランプと低フレームレートの影響を避ける。
        fraction = std::clamp(storage->GetFloat(idKey, current) + delta * direction, minimum, maximum) / total;
    }
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    const float x = (min.x + max.x) * .5f;
    ImGui::GetWindowDrawList()->AddLine({x, min.y}, {x, max.y},
        ImGui::GetColorU32(active || hover ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator), active ? 2.f : 1.f);
    ImGui::SameLine(0.f, 0.f);
}

void DrawMaterialStatus(MaterialInspectorDocument& document, bool readOnly, const std::string& layoutMessage) {
    const bool hasError = !document.error.empty() || !document.previewError.empty() || !document.graphActionMessage.empty() ||
        document.compileStatus == "Compile failed" || !document.functionEditorError.empty();
    const bool hasCode = document.compileStatus == "Compiled" ||
        (document.compileStatus == "Compile failed" && !document.generatedHlsl.empty());
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", readOnly ? "Read-only" : document.versioned != document.saved ? "Unsaved" : "Saved");
    if (!document.compileStatus.empty()) {
        ImGui::SameLine();
        ImGui::TextUnformatted(document.compileStatus.c_str());
    }
    if (hasError || hasCode || !layoutMessage.empty()) {
        ImGui::SameLine();
        if (EditorIconButton("help.about", "Diagnostics")) {
            ImGui::OpenPopup("Material diagnostics");
        }
    }
    if (const auto graph = document.versioned.find("graph");
        graph != document.versioned.end() && graph->is_object() && graph->contains("nodes") && (*graph)["nodes"].is_array()) {
        const int count = static_cast<int>((*graph)["nodes"].size()) + 1;
        if (ImGui::GetContentRegionAvail().x >= ImGui::CalcTextSize("100 nodes").x) {
            ImGui::SameLine();
            ImGui::TextDisabled("%d nodes", count);
        }
    }
    if (ImGui::BeginPopup("Material diagnostics")) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 25);
        for (const auto* issue : {&document.error, &document.previewError, &document.functionEditorError,
            &document.graphActionMessage}) {
            if (!issue->empty()) {
                ImGui::TextUnformatted(issue->c_str());
            }
        }
        if (!layoutMessage.empty()) {
            ImGui::TextUnformatted(layoutMessage.c_str());
        }
        if (document.compileStatus == "Compile failed") {
            ImGui::TextUnformatted(document.compileError.c_str());
        }
        ImGui::PopTextWrapPos();
        if (hasCode && ImGui::CollapsingHeader("Generated HLSL")) {
            if (ImGui::SmallButton("Copy HLSL")) {
                ImGui::SetClipboardText(document.generatedHlsl.c_str());
            }
            ImGui::InputTextMultiline("##GraphHlsl", &document.generatedHlsl,
                {ImGui::GetFontSize() * 26.f, 180.f}, ImGuiInputTextFlags_ReadOnly);
        }
        ImGui::EndPopup();
    }
}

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

// グラフ表示の有無を問わず、同じ編集処理を左右のパネルやメニューから使用する。
void DrawMaterialLibrary(MaterialInspectorDocument& document, bool showFunctions, bool showParameters) {
    auto& asset = document.versioned;
    if (!asset.contains("graph") || !asset["graph"].is_object()) {
        ImGui::TextDisabled("Add a graph to edit its library.");
        return;
    }
    auto& graph = asset["graph"];
    if (showFunctions) {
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
    if (showParameters) {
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
}

void DrawMaterialNodeDetails(MaterialInspectorDocument& document) {
    if (!document.versioned.contains("graph") || !document.versioned["graph"].is_object()) {
        ImGui::TextDisabled("No material graph.");
        return;
    }
    auto& graph = document.versioned["graph"];
    if (!graph.contains("nodes") || !graph["nodes"].is_array() ||
        !graph.contains("outputs") || !graph["outputs"].is_object()) {
        return;
    }
    constexpr const char* fields[]{"baseColor", "metallic", "roughness", "emissive"};
    const auto& outputs = graph["outputs"];
    std::map<int, Json*> index;
    for (auto& node : graph["nodes"]) {
        if (node.is_object() && node.contains("id") && node["id"].is_number_integer() &&
            node.contains("type") && node["type"].is_string()) {
            index.emplace(node["id"].get<int>(), &node);
        }
    }
    const auto& selected = document.selection;
    if (selected.size() != 1) {
        ImGui::TextDisabled(selected.empty() ? "Select a node." : "Multiple nodes selected.");
    } else {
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
            if (const auto value = node->second->find("value"); value != node->second->end()) {
                if (type == "Color" && value->is_array() && value->size() == 4 &&
                    std::ranges::all_of(*value, [](const auto& channel) { return channel.is_number(); })) {
                    const auto color = value->get<std::array<float, 4>>();
                    ImGui::TextDisabled("Value");
                    ImGui::SameLine();
                    ImGui::ColorButton("##SelectedColor", {color[0], color[1], color[2], color[3]},
                        ImGuiColorEditFlags_AlphaPreviewHalf, {ImGui::GetFontSize() * 4.f, ImGui::GetFrameHeight()});
                } else {
                    ImGui::TextWrapped("Value  %s", value->dump().c_str());
                }
            }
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
                    ImGui::InputText("Input Name", &document.functionInputName);
                    if (ImGui::SmallButton("Add Input Link") && arguments.size() < 32 &&
                        !document.functionInputName.empty() && index.size() > 1) {
                        const int candidate = index.begin()->first == id ? std::next(index.begin())->first : index.begin()->first;
                        arguments[document.functionInputName] = candidate;
                        (*node->second)["arguments"] = std::move(arguments);
                    }
                }
            }
        }
    }
}

#include "MaterialGraphEditor.inl"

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
                DrawMaterialGraph(*document, project, engine, file, *source.catalog, context.assets, compile, layout->graphClipboard);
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
} // namespace
std::string_view MaterialEditorPanel::Id() const noexcept {
    return "MaterialEditor";
}

std::string_view MaterialEditorPanel::TitleKey() const noexcept {
    return "panel.materialEditor";
}

std::array<float, 2> MaterialEditorPanel::InitialSize() const noexcept {
    return {1200, 760};
}

bool MaterialEditorPanel::IsScrollable() const noexcept {
    return false;
}

bool IsMaterialEditorFocused() {
    auto* window = ImGui::GetCurrentContext()->NavWindow;
    while (window && (window->Flags & ImGuiWindowFlags_ChildWindow)) {
        window = window->ParentWindow;
    }
    if (!window || std::string_view(window->Name).find("###MaterialEditor") == std::string_view::npos) {
        return false;
    }
    auto* focused = ImGui::GetCurrentContext()->NavWindow;
    // Docking の祖先は共有しても、別のドックタブのショートカットは妨げない。
    return window && focused && ImGui::IsWindowChildOf(focused, window, true, false);
}

void MaterialEditorPanel::Draw(const EditorContext& context) {
    if (!context.browser || context.browser->materialEditorFile.empty()) {
        ImGui::TextUnformatted(context.text.Text("material.openHint").c_str());
        return;
    }
    auto& service = *context.browser;
    const auto file = service.materialEditorFile;
    const auto owner = service.RootFor(file);
    if (owner && !context.session.IsPlaying()) {
        const auto& root = service.roots[*owner];
        if (root.id == "Content" || root.engine) {
            // RendererにはEditorの絶対パスを渡さず、登録ルート内で解決する。
            service.materialPreviewRequest = (root.engine ? "engine://" : "") +
                AssetCatalog::Utf8(file.lexically_relative(root.catalog->Root()));
        }
    }
    LoadMaterialLayout(layout_, service.settings);
    DrawMaterialDocument(context, service, file, &layout_);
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
