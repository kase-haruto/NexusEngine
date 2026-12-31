#include "ContentAssetInspector.h"
#include "PinnedAssetInspector.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/ContentDragPayload.h"
#include "Editor/Services/MaterialGraphTextureDrop.h"
#include "Editor/Services/MaterialCustomHlslEdit.h"
#include <cctype>
#include "Editor/Services/SelectionService.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Services/EditorCommandRegistry.h"
#include "Editor/Services/LocalizationService.h"
#include "ThirdParty/imgui/imgui.h"
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"
#include "ThirdParty/nlohmann/json.hpp"
#include "Graphics/Material/MaterialAsset.h"
#include "Graphics/Material/MaterialHlslSource.h"
#include "Tools/Project/SourceCodeEditor.h"
#include "Graphics/Material/MaterialGraphDefaults.h"
#include "Graphics/Shader/ShaderCompiler.h"
#include <future>
#include "Platform/FileSystem/AtomicFile.h"
#include "Platform/FileSystem/AssetIdentity.h"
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
    UI::CustomHlslCanvasPins customHlslPins;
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
    struct HlslSourceStatus {
        std::string reference, error;
        std::optional<std::filesystem::path> resolved;
        std::chrono::steady_clock::time_point nextCheck{};
    };
    std::map<std::pair<int, bool>, HlslSourceStatus> hlslSources;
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
    struct InlinePreview {
        std::vector<std::array<float, 4>> pixels;
        std::string error;
    };
    std::set<int> inlinePreviewNodes;
    std::map<int, InlinePreview> inlinePreviewCache;
    std::string inlinePreviewSignature;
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

std::filesystem::path ExtractMaterialFunction(Json& graph, const std::vector<int>& selection, int next,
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
        UI::VisitCustomHlslLinks(node, visit);
    };
    int inputId = next;
    for (auto& node : changed.at("nodes")) {
        if (!selected.contains(node.at("id").get<int>())) continue;
        const auto type = node.at("type").get<std::string>();
        if (type == "MakeAttributes" || type == "BreakAttributes" || type == "BlendAttributes" ||
            type == "PublicParameter" || !DroppedMaterialTexture(graph, node, true).empty() ||
            (type == "Function" && graph.contains("functions") &&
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
    auto sidecar = file;
    sidecar += ".nxmeta";
    const bool hadSidecar = std::filesystem::exists(sidecar);
    const auto saved = WriteFileAtomically(file, definition.dump(2) + "\n", false);
    if (!saved) throw std::runtime_error(saved.error().GetMessageText());
    const auto identity = catalog.StableReference(file);
    if (!identity) {
        // 今回作成したファイルだけを取り消す。削除できなければ場所も表示する。
        std::error_code error;
        std::filesystem::remove(file, error);
        if (!error && !hadSidecar) {
            std::filesystem::remove(sidecar, error);
        }
        if (error) {
            throw std::runtime_error(identity.error().GetMessageText() + " Cleanup failed: " + AssetCatalog::Utf8(file));
        }
        throw std::runtime_error(identity.error().GetMessageText());
    }
    for (auto& node : nodes) {
        if (node.value("function", std::string{}) == reference) node["function"] = *identity;
    }
    graph = std::move(changed);
    return file;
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

#include "MaterialDocument.inl"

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

namespace {
bool DrawAssetSelection(const EditorContext& context, std::span<const std::filesystem::path> selected,
    ContentInspectorMode& mode, ContentMetadataRequest& metadataRequest, bool pinned) {
    if (!context.browser || selected.empty()) {
        return false;
    }
    auto& service = *context.browser;
    const auto file = selected.back(); // Selectがvectorを置換しても描画先を変えない
    ImGui::TextWrapped("%s", AssetCatalog::Utf8(file.filename()).c_str());
    ImGui::TextDisabled("%zu selected", selected.size());
    ImGui::Separator();
    ImGui::TextWrapped("%s", AssetCatalog::Utf8(file).c_str());
    ImGui::BeginDisabled(pinned);
    const bool showEntity = ImGui::Button(context.text.Text("cb.entityProperties").c_str());
    if (pinned && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", context.text.Text("details.unpinForSelection").c_str());
    }
    ImGui::EndDisabled();
    if (showEntity) {
        service.ClearSelection();
        return true;
    }
    // モデル一覧とhoverは常にCPU近似。選択Assetだけ、明示トグル中のGPU撮影を許可する。
    const auto extension = file.extension().wstring();
    const bool modelPreview = service.renderSelectedModelPreview &&
        (_wcsicmp(extension.c_str(), L".glb") == 0 || _wcsicmp(extension.c_str(), L".gltf") == 0 ||
         _wcsicmp(extension.c_str(), L".obj") == 0);
    if (service.selectedModelPreviewTarget != file || !modelPreview) {
        service.selectedModelPreviewTarget.clear();
    }
    if (modelPreview) {
        bool render = service.selectedModelPreviewTarget == file;
        if (ImGui::Checkbox(context.text.Label("cb.modelPreviewRender", "RenderSelectedAsset").c_str(), &render)) {
            service.selectedModelPreviewTarget = render ? file : std::filesystem::path{};
        }
        const float side = std::min(220.f * ImGui::GetStyle().FontScaleMain,
            std::max(1.f, ImGui::GetContentRegionAvail().x));
        ImTextureRef image;
        if (render) {
            image = service.renderSelectedModelPreview(file);
            using Status = ContentBrowserServices::SelectedModelPreviewStatus;
            const auto status = service.selectedModelPreviewStatus;
            const char* key = status == Status::Ready ? "cb.modelPreviewReady" :
                status == Status::Busy ? "cb.modelPreviewBusy" :
                status == Status::Failed ? "cb.modelPreviewFailed" : "cb.modelPreviewPending";
            ImGui::TextWrapped("%s", context.text.Text(key).c_str());
        }
        if (image._TexData || image._TexID != ImTextureID_Invalid) {
            ImGui::Image(image, {side, side});
        } else if (context.assets) {
            context.assets->DrawPreview(AssetCatalog::Utf8(file), false, -1, side);
            ImGui::TextDisabled("%s", context.text.Text("cb.modelPreviewApprox").c_str());
        }
    }
    const bool materialPreview = _wcsicmp(extension.c_str(), L".nxmat") == 0 ||
        _wcsicmp(extension.c_str(), L".nxmatinstance") == 0 ||
        _wcsicmp(extension.c_str(), L".nxmattemplate") == 0;
    if (materialPreview && context.assets) {
        // Material一覧はすでに実PBR球の撮影cacheを使用する。
        // Asset Detailsでも同じ画像を拡大し、別Renderer/毎frameの撮影要求を増やさない。
        const float side = std::min(220.f * ImGui::GetStyle().FontScaleMain,
            std::max(1.f, ImGui::GetContentRegionAvail().x));
        ImGui::TextUnformatted(context.text.Text("cb.materialPreviewTitle").c_str());
        const auto image = context.assets->PreviewImage(AssetCatalog::Utf8(file), false, -1);
        if (image._TexData || image._TexID != ImTextureID_Invalid) {
            ImGui::Image(image, {side, side});
        } else {
            UI::EditorIcon("asset_material", std::min(side, ImGui::GetFontSize() * 3.f));
            ImGui::TextWrapped("%s", context.text.Text("cb.materialPreviewFallback").c_str());
        }
        if (service.appliedMaterialDrafts) {
            ImGui::TextWrapped("%s", context.text.Text("cb.materialPreviewDraftHelp").c_str());
        }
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
    if (metadataRequest.Busy()) {
        EditorIcon("loading");
        ImGui::SameLine();
        ImGui::TextUnformatted(context.text.Text("cb.readMetadata").c_str());
    }
    if (const auto& metadata = metadataRequest.Value(); metadata && (metadata->file.empty() || metadata->file == file)) {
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
            const auto translated = name == "Tags" ? context.text.Text("cb.batch.tag") : name;
            ImGui::TextWrapped("%s: %s", translated.c_str(), value.c_str());
        }
        if (!metadata->error.empty()) {
            EditorIcon("warning");
            ImGui::SameLine();
            ImGui::TextWrapped("%s", metadata->error.c_str());
        }
    }
    const auto changeMode = [&](ContentInspectorMode value) {
        mode = value;
        if (!pinned) {
            service.Select(std::vector<std::filesystem::path>(selected.begin(), selected.end()), context.selection.Revision(), value);
        }
    };
    if (ImGui::Button(context.text.Text("cb.dependencies").c_str())) {
        changeMode(ContentInspectorMode::Dependencies);
    }
    ImGui::SameLine();
    if (ImGui::Button(context.text.Text("cb.references").c_str())) {
        changeMode(ContentInspectorMode::References);
    }
    if (mode != ContentInspectorMode::Metadata) {
        service.dependencies.Request(service.GraphRoots());
        if (service.dependencies.Busy()) {
            EditorIcon("loading");
            ImGui::SameLine();
            ImGui::TextUnformatted(context.text.Text("cb.buildDependencies").c_str());
        }
        const auto graph = service.dependencies.Snapshot();
        if (mode == ContentInspectorMode::References) {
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
} // namespace
bool DrawContentAssetInspector(const EditorContext& context) {
    // Drag中は既存Entity Detailsを維持する。固定Assetは別の入口から常に表示する。
    if (ImGui::GetDragDropPayload() || !context.browser || !context.browser->SelectionActive(context.selection.Revision())) {
        return false;
    }
    auto& service = *context.browser;
    service.Poll();
    auto mode = service.InspectorMode();
    return DrawAssetSelection(context, service.Selected(), mode, service.metadata, false);
}
bool DrawPinnedContentAssetInspector(const EditorContext& context,
    std::span<const std::filesystem::path> files, ContentInspectorMode& mode, ContentMetadataRequest& metadata) {
    if (files.empty() || !context.browser) {
        return false;
    }
    // アセット選択のImGui入力と固定中の入力を分け、同じラベルで別文書へ値を持ち越さない。
    ImGui::PushID(AssetCatalog::Utf8(files.back()).c_str());
    const bool drawn = DrawAssetSelection(context, files, mode, metadata, true);
    ImGui::PopID();
    return drawn;
}
} // namespace NexusEngine::UI
