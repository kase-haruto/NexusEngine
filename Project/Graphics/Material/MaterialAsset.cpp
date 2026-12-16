#include "MaterialAsset.h"
#include "MaterialGraphDefaults.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"
#include "ThirdParty/nlohmann/json.hpp"
#include <fstream>
#include <vector>
#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <tuple>

namespace NexusEngine {
bool IsGraphSamplerPreset(std::string_view preset) {
    return preset == "LinearRepeat" || preset == "LinearClamp" ||
        preset == "PointRepeat" || preset == "PointClamp";
}
void MergeMaterialValues(DynamicMaterialValues& target, const DynamicMaterialValues& source) {
    if (source.baseColor) target.baseColor = source.baseColor;
    if (source.metallic) target.metallic = source.metallic;
    if (source.roughness) target.roughness = source.roughness;
    if (source.normalScale) target.normalScale = source.normalScale;
    if (source.emissive) target.emissive = source.emissive;
    if (source.occlusionStrength) target.occlusionStrength = source.occlusionStrength;
    for (const auto& entry : source.graphValues) {
        const auto found = std::ranges::find_if(target.graphValues, [&](const auto& item) {
            return item.first == entry.first;
        });
        if (found == target.graphValues.end()) {
            target.graphValues.push_back(entry);
        } else {
            found->second = entry.second;
        }
    }
}
bool DynamicMaterialValues::IsValid() const {
    if (graphValues.size() > 64) {
        return false;
    }
    for (const auto& [id, value] : graphValues) {
        const auto finite = std::visit([](const auto& typed) {
            if constexpr (std::is_same_v<std::decay_t<decltype(typed)>, std::string>) {
                return typed.size() <= 3072 && std::ranges::none_of(typed, [](unsigned char byte) { return byte < 32; });
            } else if constexpr (std::is_same_v<std::decay_t<decltype(typed)>, bool>) {
                return true;
            } else if constexpr (std::is_same_v<std::decay_t<decltype(typed)>, float>) {
                return std::isfinite(typed);
            } else {
                return std::ranges::all_of(typed, [](float channel) { return std::isfinite(channel); });
            }
        }, value);
        if (id.empty() || id.size() > 512 || !finite) {
            return false;
        }
    }
    MaterialOverride candidate;
    std::array<float, 4> pbr{candidate.metallic, candidate.roughness, candidate.normalScale, 0};
    std::array<float, 4> emission{0, 0, 0, candidate.occlusionStrength};
    Apply(candidate.baseColor, pbr, emission);
    candidate.metallic = pbr[0];
    candidate.roughness = pbr[1];
    candidate.normalScale = pbr[2];
    candidate.emissive = {emission[0], emission[1], emission[2]};
    candidate.occlusionStrength = emission[3];
    return candidate.IsValid();
}

void DynamicMaterialValues::Apply(std::array<float, 4>& color, std::array<float, 4>& pbr,
    std::array<float, 4>& emission) const {
    if (baseColor) {
        color = *baseColor;
    }
    pbr[0] = metallic.value_or(pbr[0]);
    pbr[1] = roughness.value_or(pbr[1]);
    pbr[2] = normalScale.value_or(pbr[2]);
    if (emissive) {
        std::ranges::copy(*emissive, emission.begin());
    }
    emission[3] = occlusionStrength.value_or(emission[3]);
}

// 同じSlotを共有する別の範囲も区別する。履歴とLevelで同じ形式を使う。
std::string SerializeSubmeshMaterials(const SubmeshMaterials& materials) {
    auto entries = nlohmann::json::array();
    for (const auto& [key, asset] : materials) {
        entries.push_back({key.first, key.second, asset});
    }
    return entries.dump();
}

std::optional<SubmeshMaterials> ParseSubmeshMaterials(std::string_view source) {
    const auto entries = nlohmann::json::parse(source, nullptr, false);
    if (!entries.is_array()) {
        return {};
    }
    SubmeshMaterials result;
    for (const auto& row : entries) {
        if (!row.is_array() || row.size() != 3 || !row[0].is_number_unsigned() ||
            !row[1].is_number_unsigned() || row[0].get<uint64_t>() >= UINT32_MAX ||
            row[1].get<uint64_t>() >= UINT32_MAX || !row[2].is_string()) {
            return {};
        }
        const auto asset = row[2].get<std::string>();
        const SubmeshKey key{row[0].get<uint32_t>(), row[1].get<uint32_t>()};
        if (asset.empty() || asset.find_first_of("\r\n\0", 0, 3) != std::string::npos ||
            (!result.empty() && result.back().first >= key)) {
            return {};
        }
        result.emplace_back(key, asset);
    }
    return result;
}

std::string SerializeMaterialSlots(const MaterialSlotValues& slots) {
    auto document = nlohmann::json::object();
    for (const auto& [name, value] : slots) {
        auto entry = nlohmann::json::object();
        const auto set = [&](const char* key, const auto& field) {
            if (field) {
                entry[key] = *field;
            }
        };
        set("baseColor", value.baseColor);
        set("metallic", value.metallic);
        set("roughness", value.roughness);
        set("normalScale", value.normalScale);
        set("emissive", value.emissive);
        set("occlusionStrength", value.occlusionStrength);
        for (const auto& [id, graph] : value.graphValues) {
            std::visit([&](const auto& typed) { entry["graphValues"][id] = typed; }, graph);
        }
        document[name] = std::move(entry);
    }
    return document.dump();
}

std::optional<MaterialSlotValues> ParseMaterialSlots(std::string_view source) {
    if (source.size() > 65536) {
        return std::nullopt;
    }
    try {
        const auto document = nlohmann::json::parse(source);
        if (!document.is_object() || document.size() > 256) {
            return std::nullopt;
        }
        MaterialSlotValues slots;
        for (const auto& [name, entry] : document.items()) {
            if (!entry.is_object() || name.size() > 512) {
                return std::nullopt;
            }
            DynamicMaterialValues values;
            const auto read = [&](const char* key, auto& field) {
                using Value = typename std::remove_reference_t<decltype(field)>::value_type;
                if (entry.contains(key)) {
                    field = entry.at(key).get<Value>();
                }
            };
            read("baseColor", values.baseColor);
            read("metallic", values.metallic);
            read("roughness", values.roughness);
            read("normalScale", values.normalScale);
            read("emissive", values.emissive);
            read("occlusionStrength", values.occlusionStrength);
            if (const auto graph = entry.find("graphValues"); graph != entry.end()) {
                if (!graph->is_object() || graph->size() > 64) {
                    return std::nullopt;
                }
                for (const auto& [id, typed] : graph->items()) {
                    if (typed.is_string()) {
                        values.graphValues.emplace_back(id, typed.get<std::string>());
                    } else if (typed.is_boolean()) {
                        values.graphValues.emplace_back(id, typed.get<bool>());
                    } else if (typed.is_number()) {
                        values.graphValues.emplace_back(id, typed.get<float>());
                    } else if (typed.is_array() && typed.size() == 2) {
                        values.graphValues.emplace_back(id, typed.get<std::array<float, 2>>());
                    } else if (typed.is_array() && typed.size() == 3) {
                        values.graphValues.emplace_back(id, typed.get<std::array<float, 3>>());
                    } else {
                        values.graphValues.emplace_back(id, typed.get<std::array<float, 4>>());
                    }
                }
            }
            if (!values.IsValid()) {
                return std::nullopt;
            }
            slots.emplace_back(name, std::move(values));
        }
        return slots;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

const std::array<const char*, 4> kMaterialTextureKeys{
    "metallicRoughnessTexture", "normalTexture", "emissiveTexture", "occlusionTexture"
};
namespace {
using Json = nlohmann::json;
using ComponentMath = float (*)(float, float, float);
struct GraphMath {
    MaterialGraphOperation operation;
    std::string_view hlsl;
    ComponentMath evaluate;
    std::array<float, 3> defaults {};
};
struct GraphInput {
    MaterialGraphOperation operation;
    const char* hlsl;
    std::array<float, 4> fallback;
};
constexpr GraphInput kGraphInputs[]{
    {{"TextureCoordinate", 0}, "float4(uv, 0, 0)", {}},
    {{"WorldPosition", 0}, "float4(graphWorldPosition, 0)", {}},
    {{"LocalPosition", 0}, "float4(graphLocalPosition, 0)", {}},
    {{"ObjectPosition", 0}, "float4(graphObjectPosition, 0)", {}},
    {{"WorldNormal", 0}, "float4(normal, 0)", {0, 1, 0, 0}},
    {{"VertexColor", 0}, "graphVertexColor", {1, 1, 1, 1}},
    {{"CameraPosition", 0}, "float4(graphCameraPosition, 0)", {}},
    {{"ViewDirection", 0}, "float4(view, 0)", {0, 0, 1, 0}},
    {{"Time", 0}, "time.xxxx", {}}
};
constexpr MaterialGraphOperation kTextureOperations[]{
    {"TextureObject", 0}, {"Sampler", 0}, {"TextureSample", 3},
    {"WorldAlignedTexture", 3}, {"WorldAlignedNormal", 3}
};
constexpr MaterialGraphOperation kNoiseOperations[]{
    {"SimpleNoise", 1}, {"GradientNoise", 1}, {"Voronoi", 1}
};
constexpr MaterialGraphOperation kChannelOperations[]{
    {"Swizzle", 1}, {"Split", 1}, {"Combine", 4}, {"TilingOffset", 3}
};
float NoiseHash(int x, int y, uint32_t seed = 0) {
    uint32_t key = static_cast<uint32_t>(x) * 0x9e3779b9u ^ static_cast<uint32_t>(y) * 0x85ebca6bu ^ seed;
    key = (key ^ (key >> 16)) * 0x7feb352du;
    key = (key ^ (key >> 15)) * 0x846ca68bu;
    return static_cast<float>((key ^ (key >> 16)) & 0xffffffu) / 16777216.f;
}
float EvaluateNoise(float x, float y, unsigned mode) {
    x = std::clamp(x, -1000000.f, 1000000.f);
    y = std::clamp(y, -1000000.f, 1000000.f);
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    const float u = x - static_cast<float>(ix), v = y - static_cast<float>(iy);
    if (mode == 2) {
        float closest = 2.f;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const float px = static_cast<float>(dx) + NoiseHash(ix + dx, iy + dy) - u;
                const float py = static_cast<float>(dy) + NoiseHash(ix + dx, iy + dy, 17) - v;
                closest = std::min(closest, px * px + py * py);
            }
        }
        return std::sqrt(closest);
    }
    const auto corner = [&](int dx, int dy) {
        const float value = NoiseHash(ix + dx, iy + dy);
        if (mode == 0) return value;
        const float angle = value * 6.283185307f;
        return std::cos(angle) * (u - static_cast<float>(dx)) + std::sin(angle) * (v - static_cast<float>(dy));
    };
    const float sx = u * u * (3.f - 2.f * u), sy = v * v * (3.f - 2.f * v);
    const float value = std::lerp(std::lerp(corner(0, 0), corner(1, 0), sx),
        std::lerp(corner(0, 1), corner(1, 1), sx), sy);
    return mode == 0 ? value : std::clamp(value + .5f, 0.f, 1.f);
}
using GraphVector3 = std::array<float, 3>;
constexpr float GraphDot(const GraphVector3& a, const GraphVector3& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
struct GraphVectorMath {
    MaterialGraphOperation operation;
    std::string_view hlsl;
    std::array<float, 4> (*evaluate)(const GraphVector3&, const GraphVector3&);
};
constexpr GraphVectorMath kGraphVectorMath[]{
    {{"Dot", 2}, "dot({0}.xyz, {1}.xyz).xxxx", [](const GraphVector3& a, const GraphVector3& b) {
        const auto value = GraphDot(a, b);
        return std::array{value, value, value, value};
    }},
    {{"Cross", 2}, "float4(cross({0}.xyz, {1}.xyz), 0)", [](const GraphVector3& a, const GraphVector3& b) {
        return std::array{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0], 0.f};
    }},
    {{"Length", 1}, "length({0}.xyz).xxxx", [](const GraphVector3& a, const GraphVector3&) {
        const auto value = std::sqrt(GraphDot(a, a));
        return std::array{value, value, value, value};
    }},
    {{"Distance", 2}, "distance({0}.xyz, {1}.xyz).xxxx", [](const GraphVector3& a, const GraphVector3& b) {
        const GraphVector3 delta{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
        const auto value = std::sqrt(GraphDot(delta, delta));
        return std::array{value, value, value, value};
    }},
    {{"Normalize", 1}, "float4({0}.xyz * rsqrt(max(dot({0}.xyz, {0}.xyz), 1e-8f)), 0)",
        [](const GraphVector3& a, const GraphVector3&) {
        const auto scale = 1.f / std::sqrt(std::max(GraphDot(a, a), 1e-8f));
        return std::array{a[0] * scale, a[1] * scale, a[2] * scale, 0.f};
    }}
};
static constexpr GraphMath kGraphMath[]{
    {{"Add", 2}, "{0} + {1}", [](float a, float b, float) { return a + b; }},
    {{"Subtract", 2}, "{0} - {1}", [](float a, float b, float) { return a - b; }},
    {{"Multiply", 2}, "{0} * {1}", [](float a, float b, float) { return a * b; }, {1, 1, 0}},
    {{"Divide", 2}, "{0} / max(abs({1}), 1e-8f) * lerp(-1.0f, 1.0f, step(0.0f, {1}))",
        [](float a, float b, float) { return a / std::max(std::abs(b), 1e-8f) * (b < 0 ? -1 : 1); }, {0, 1, 0}},
    {{"Power", 2}, "pow(max({0}, 0.0f), {1})",
        [](float a, float b, float) { return std::pow(std::max(a, 0.f), b); }, {0, 1, 0}},
    {{"Abs", 1}, "abs({0})", [](float a, float, float) { return std::abs(a); }},
    {{"Min", 2}, "min({0}, {1})", [](float a, float b, float) { return std::min(a, b); }},
    {{"Max", 2}, "max({0}, {1})", [](float a, float b, float) { return std::max(a, b); }},
    {{"Lerp", 3}, "lerp({0}, {1}, {2})", [](float a, float b, float t) { return std::lerp(a, b, t); }},
    {{"Clamp", 3}, "clamp({0}, min({1}, {2}), max({1}, {2}))",
        [](float a, float b, float c) { return std::clamp(a, std::min(b, c), std::max(b, c)); }, {0, 0, 1}},
    {{"Saturate", 1}, "saturate({0})", [](float a, float, float) { return std::clamp(a, 0.f, 1.f); }},
    {{"Smoothstep", 3}, "NexusGraphSmoothstep({0}, {1}, {2})",
        [](float a, float b, float t) {
            const auto x = std::clamp((t - a) / std::max(b - a, 1e-8f), 0.f, 1.f);
            return x * x * (3.f - 2.f * x);
        }, {0, 1, 0}},
    {{"Sin", 1}, "sin({0})", [](float a, float, float) { return std::sin(a); }},
    {{"Cos", 1}, "cos({0})", [](float a, float, float) { return std::cos(a); }},
    {{"Tan", 1}, "tan({0})", [](float a, float, float) { return std::tan(a); }},
    {{"OneMinus", 1}, "1.0f - {0}", [](float a, float, float) { return 1.f - a; }},
    {{"Reroute", 1}, "{0}", [](float a, float, float) { return a; }},
    {{"Comparison", 2}, "step({1}, {0})", [](float a, float b, float) { return a >= b ? 1.f : 0.f; }},
    {{"Branch", 3}, "lerp({1}, {0}, step(0.5f, {2}))",
        [](float a, float b, float test) { return test >= .5f ? a : b; }},
    {{"Fresnel", 2}, "lerp({1}, 1.0f, pow(1.0f - saturate(dot(normal, view)), max({0}, 0.0f)))",
        [](float, float b, float) { return b; }, {5, 0, 0}},
    {{"Panner", 2}, "{0} + {1} * time", [](float a, float, float) { return a; }}
};
constexpr auto kMaterialMathOperations = [] {
    std::array<MaterialGraphOperation, std::size(kGraphMath) + std::size(kGraphInputs) +
        std::size(kGraphVectorMath) + std::size(kTextureOperations) + std::size(kNoiseOperations) +
        std::size(kChannelOperations)> result {};
    size_t index = 0;
    for (const auto& entry : kGraphMath) result[index++] = entry.operation;
    for (const auto& entry : kGraphVectorMath) result[index++] = entry.operation;
    for (const auto& entry : kGraphInputs) result[index++] = entry.operation;
    for (const auto& entry : kTextureOperations) result[index++] = entry;
    for (const auto& entry : kNoiseOperations) result[index++] = entry;
    for (const auto& entry : kChannelOperations) result[index++] = entry;
    return result;
}();

Error InvalidMaterial(const std::string& reference, const std::string& reason) {
    return Error(ErrorCategory::Resource, 397, "Material " + reference + ": " + reason);
}

void ResolveCustomHlslSources(Json& graph, const std::filesystem::path& project,
    const std::filesystem::path& engine, bool engineScope,
    std::vector<std::pair<std::filesystem::path, std::filesystem::file_time_type>>* dependencies = nullptr) {
    const auto resolveNodes = [&](Json& nodes) {
        if (!nodes.is_array()) {
            throw std::runtime_error("invalid material graph nodes");
        }
        for (auto& node : nodes) {
            if (node.value("type", std::string{}) != "CustomHlsl") {
                continue;
            }
            const auto load = [&](const char* sourceKey, const char* bodyKey) {
                if (!node.contains(sourceKey)) {
                    return;
                }
                const auto reference = node.at(sourceKey).get<std::string>();
                if (reference.empty() || reference.starts_with("editor://") ||
                    (engineScope && reference.starts_with("project://")) ||
                    (project.empty() && engine.empty())) {
                    throw std::runtime_error("invalid Custom HLSL content reference");
                }
                const auto path = engineScope ?
                    ResolveAssetReference(engine, reference.starts_with("engine://") ? reference.substr(9) : reference) :
                    ResolveRuntimeAssetReference(project, engine, reference);
                if (!path) {
                    throw std::runtime_error(path.error().GetMessageText());
                }
                const auto timestamp = std::filesystem::last_write_time(*path);
                const auto size = std::filesystem::file_size(*path);
                if (path->extension() != ".hlsl" || size == 0 || size > 16384) {
                    throw std::runtime_error("Custom HLSL requires a .hlsl body of at most 16 KiB");
                }
                std::string body(static_cast<size_t>(size), '\0');
                std::ifstream input(NativeFilePath(*path), std::ios::binary);
                if (!input.read(body.data(), static_cast<std::streamsize>(size))) {
                    throw std::runtime_error("could not read Custom HLSL: " + reference);
                }
                if (body.starts_with("\xef\xbb\xbf")) {
                    body.erase(0, 3);
                }
                node[bodyKey] = std::move(body);
                node.erase(sourceKey);
                if (dependencies) {
                    dependencies->emplace_back(*path, timestamp);
                }
            };
            load("source", "body");
            load("raySource", "rayBody");
        }
    };
    resolveNodes(graph.at("nodes"));
    if (auto functions = graph.find("functions"); functions != graph.end() && functions->is_object()) {
        for (auto& entry : *functions) {
            resolveNodes(entry.at("nodes"));
        }
    }
}

void ResolveMaterialFunctions(Json& graph, const std::filesystem::path& project,
    const std::filesystem::path& engine, bool engineScope,
    std::vector<std::pair<std::filesystem::path, std::filesystem::file_time_type>>* dependencies = nullptr) {
    Json loaded = graph.value("functions", Json::object());
    if (!loaded.is_object()) {
        throw std::runtime_error("invalid Material Function definitions");
    }
    std::set<std::filesystem::path> active;
    const auto visit = [&](auto&& self, Json& owner, bool scope) -> void {
        for (auto& call : owner.at("nodes")) {
            if (call.value("type", std::string{}) != "Function" || !call.contains("function")) {
                continue;
            }
            auto reference = call.at("function").get<std::string>();
            if (loaded.contains(reference)) {
                continue;
            }
            if (reference.empty() || reference.starts_with("editor://") ||
                (scope && reference.starts_with("project://")) || (project.empty() && engine.empty())) {
                throw std::runtime_error("invalid Material Function reference: " + reference);
            }
            const bool engineFunction = scope || reference.starts_with("engine://");
            if (scope && !reference.starts_with("engine://")) {
                reference = "engine://" + reference;
                call["function"] = reference;
                if (loaded.contains(reference)) {
                    continue;
                }
            }
            const auto path = engineFunction ?
                ResolveAssetReference(engine, reference.starts_with("engine://") ? reference.substr(9) : reference) :
                ResolveRuntimeAssetReference(project, engine, reference);
            if (!path) {
                throw std::runtime_error(path.error().GetMessageText());
            }
            const auto size = std::filesystem::file_size(*path);
            if (path->extension() != ".nxmatfunc" || size > 65536 || loaded.size() >= 64 ||
                active.size() >= 8 || !active.insert(*path).second) {
                throw std::runtime_error("invalid Material Function file or dependency cycle: " + reference);
            }
            const auto timestamp = std::filesystem::last_write_time(*path);
            std::ifstream input(NativeFilePath(*path), std::ios::binary);
            auto definition = Json::parse(input);
            if (definition.at("version") != 1 || !definition.contains("outputs")) {
                throw std::runtime_error("unsupported Material Function schema: " + reference);
            }
            ResolveCustomHlslSources(definition, project, engine, engineFunction, dependencies);
            self(self, definition, engineFunction);
            active.erase(*path);
            if (dependencies) {
                dependencies->emplace_back(*path, timestamp);
            }
            loaded[reference] = std::move(definition);
        }
    };
    auto local = loaded;
    for (auto& [name, definition] : local.items()) {
        visit(visit, definition, engineScope);
    }
    visit(visit, graph, engineScope);
    loaded.update(local);
    if (!loaded.empty()) {
        graph["functions"] = std::move(loaded);
    }
}

unsigned GraphNumericConstantWidth(std::string_view type) {
    if (type == "Scalar" || type == "Float") {
        return 1;
    }
    if (type == "Float2" || type == "Float3" || type == "Float4") {
        return static_cast<unsigned>(type.back() - '0');
    }
    return type == "Color" ? 4u : 0u;
}

// 値グラフはアセット解決時に一度だけ評価し、描画側は通常の材質パラメータを受け取る。
class MaterialGraphEvaluator final {
public:
    MaterialGraphEvaluator(const Json& graph, const MaterialOverride& parameters, std::string* source = nullptr,
        const Json* functions = nullptr, std::string prefix = "node_", unsigned depth = 0, unsigned* budget = nullptr,
        const Json* values = nullptr, bool runtimeParameters = false, bool dynamicSwitches = false)
        : source_(source), parameters_(parameters), functions_(functions), prefix_(std::move(prefix)), depth_(depth),
          budget_(budget ? budget : &ownedBudget_), definitions_(graph.value("parameters", Json::object())),
          overrides_(values), runtimeParameters_(runtimeParameters), dynamicSwitches_(dynamicSwitches) {
        if (!definitions_.is_object() || definitions_.size() > 64) {
            throw std::runtime_error("invalid public graph parameters");
        }
        const auto& nodes = graph.at("nodes");
        // 入力ファイルには別途64ノード制限がある。ここでは属性展開後の内部ノードも含める。
        if (!nodes.is_array() || nodes.size() > ownedBudget_) {
            throw std::runtime_error("material graph exceeds its expanded node limit");
        }
        for (const auto& node : nodes) {
            const auto id = node.at("id").get<int>();
            if (id < 1 || id > 1000000 || !nodes_.emplace(id, &node).second) {
                throw std::runtime_error("invalid or duplicate material graph node ID");
            }
        }
    }

    void Apply(const Json& graph, MaterialOverride& surface) {
        const auto& outputs = graph.at("outputs");
        if (!outputs.is_object()) {
            throw std::runtime_error("material graph outputs must be an object");
        }
        for (const auto& [name, output] : outputs.items()) {
            const auto value = Evaluate(output.get<int>());
            if (name == "baseColor") {
                surface.baseColor = value;
            } else if (name == "emissive") {
                surface.emissive = {value[0], value[1], value[2]};
            } else if (name == "metallic") {
                surface.metallic = value[0];
            } else if (name == "roughness") {
                surface.roughness = value[0];
            } else if (name == "opacity" || name == "opacityMask") {
                // CPUで色のアルファへ合成するとGPUで二重に掛かるため、描画パスだけで適用する。
                continue;
            } else if (name != "uvOffset" && name != "normal" && name != "ambientOcclusion") {
                throw std::runtime_error("unsupported material graph output: " + name);
            }
        }
        // 読み込みでは未接続の値も検査し、HLSLには出力経路で必要な式だけを生成する。
        if (!source_) {
            for (const auto& [id, node] : nodes_) {
                const auto& type = node->at("type");
                if (type != "TextureObject" && type != "Sampler" && ResourceOutputKind(*node).empty()) {
                    Evaluate(id);
                }
            }
        }
    }

private:
    using Vector = std::array<float, 4>;
    const Json* FunctionOutput(const Json& node) const {
        if (!functions_ || node.at("type") != "Function" || !node.contains("function")) {
            return nullptr;
        }
        const auto& definition = functions_->at(node.at("function").get<std::string>());
        const auto outputs = definition.find("outputs");
        if (outputs == definition.end() || !outputs->is_object() || outputs->empty()) {
            return nullptr;
        }
        return &outputs->at(node.value("output", outputs->begin().key()));
    }

    std::string ResourceOutputKind(const Json& node) const {
        if (const auto* output = FunctionOutput(node)) {
            const auto type = output->value("type", std::string{});
            if (type == "Texture2D") {
                return "TextureObject";
            }
            if (type == "Sampler") {
                return "Sampler";
            }
        }
        return {};
    }

    std::string ResourceMap(int id, std::string_view expected, unsigned remaining = 8) const {
        const auto& node = *nodes_.at(id);
        if (node.at("type").get_ref<const std::string&>() == expected) {
            if (node.contains("parameter")) {
                const auto parameter = node.at("parameter").get<std::string>();
                const auto& definition = definitions_.at(parameter);
                if (definition.at("type") != (expected == "TextureObject" ? "Texture2D" : "Sampler")) {
                    throw std::runtime_error("Material Graph resource parameter type mismatch");
                }
                return "@" + std::to_string(std::distance(definitions_.begin(), definitions_.find(parameter)) * 16);
            }
            return FixedGraphMap(node, "map");
        }
        if (node.at("type") == "FunctionInput") {
            const auto& entry = namedResources_.at(node.at("name").get<std::string>());
            if (entry.first == expected) {
                return entry.second;
            }
        }
        // リソースを返す関数は値グラフを展開せず、呼び出し先のバインディングを辿る。
        if (remaining && node.at("type") == "Function" && ResourceOutputKind(node) == expected) {
            const auto& function = functions_->at(node.at("function").get<std::string>());
            MaterialGraphEvaluator nested(function, parameters_, nullptr, functions_);
            nested.definitions_ = definitions_;
            const auto inputs = function.value("inputs", Json::object());
            const auto arguments = node.value("arguments", Json::object());
            for (const auto& [name, port] : inputs.items()) {
                const auto type = port.value("type", std::string{});
                if (type != "Texture2D" && type != "Sampler") {
                    continue;
                }
                const std::string kind = type == "Texture2D" ? "TextureObject" : "Sampler";
                const auto binding = arguments.contains(name) ?
                    ResourceMap(arguments.at(name).get<int>(), kind, remaining - 1) :
                    FixedGraphMap(port, "default");
                nested.namedResources_.emplace(name, std::pair{kind, binding});
            }
            return nested.ResourceMap(FunctionOutput(node)->at("node").get<int>(), expected, remaining - 1);
        }
        throw std::runtime_error("Material Graph resource type mismatch");
    }

    std::string FixedGraphMap(const Json& node, const char* key) const {
        const auto map = node.value(key, std::string("BaseColor"));
        if (map != "BaseColor" && map != "Normal" && map != "MetallicRoughness" &&
            map != "Emissive" && map != "Occlusion") {
            throw std::runtime_error("Invalid built-in Material Graph resource binding");
        }
        return map;
    }

    Vector Evaluate(int id) {
        if (const auto found = values_.find(id); found != values_.end()) {
            return found->second;
        }
        if (*budget_ == 0) {
            throw std::runtime_error("material graph expanded beyond its evaluation budget");
        }
        --*budget_;
        if (!active_.insert(id).second) {
            throw std::runtime_error("material graph contains a cycle");
        }
        const auto found = nodes_.find(id);
        if (found == nodes_.end()) {
            throw std::runtime_error("material graph references a missing node");
        }
        const auto& node = *found->second;
        const auto type = node.at("type").get<std::string>();
        Vector result{};
        std::string expression;
        if (type == "TextureObject" || type == "Sampler") {
            throw std::runtime_error("Texture and Sampler pins must connect to a Texture Sample");
        } else if (type == "TextureSample" || type == "WorldAlignedTexture" || type == "WorldAlignedNormal") {
            const auto binding = [](const std::string& map, bool sampler) {
                if (map.starts_with("@") && map.size() > 1 &&
                    map.find_first_not_of("0123456789", 1) == std::string::npos) {
                    return "nexusGraphParameters.Load(graphDataOffset + " + map.substr(1) + ")";
                }
                constexpr std::array<std::string_view, 5> names{"BaseColor", "Normal", "MetallicRoughness", "Emissive", "Occlusion"};
                for (size_t index = 0; index < names.size(); ++index) {
                    if (names[index] != map) continue;
                    if (index == 4) return std::string(sampler ? "graphOcclusion.y" : "graphOcclusion.x");
                    return std::format("{}[{}]", sampler ? "graphSamplers" : "graphTextures", index);
                }
                throw std::runtime_error("invalid Texture Sample map");
            };
            const auto resource = [&](const char* pin, const char* expected, bool sampler) {
                if (const auto link = node.find(pin); link != node.end()) {
                    return binding(ResourceMap(link->get<int>(), expected), sampler);
                }
                return binding(FixedGraphMap(node, "map"), sampler);
            };
            const auto texture = resource("a", "TextureObject", false);
            const auto sampler = node.contains("a") && !node.contains("weight") &&
                !ResourceMap(node.at("a").get<int>(), "TextureObject").starts_with("@") ?
                resource("a", "TextureObject", true) : resource("weight", "Sampler", true);
            const bool projected = type != "TextureSample";
            const bool normalMap = type == "WorldAlignedNormal";
            auto coordinates = std::string(projected ? "1.0f" : "uv");
            if (const auto link = node.find("b"); link != node.end()) {
                const int source = link->get<int>();
                Evaluate(source);
                coordinates = prefix_ + std::to_string(source) + (projected ? ".x" : ".xy");
            }
            result = node.value("fallback", normalMap ? Vector{0, 1, 0, 0} : Vector{1, 1, 1, 1});
            const auto fallbackValue = std::format("float4({:.9e}f,{:.9e}f,{:.9e}f,{:.9e}f)",
                result[0], result[1], result[2], result[3]);
            if (projected) {
                expression = std::format("NexusGraphProjectedSample({}, {}, graphWorldPosition, normal, {}, {}, {})",
                    texture, sampler, coordinates, normalMap ? "true" : "false", fallbackValue);
            } else {
                expression = std::format("NexusGraphTextureSample({}, {}, {}, {})", texture, sampler, coordinates, fallbackValue);
            }
        } else if (const auto constantWidth = GraphNumericConstantWidth(type); constantWidth || type == "Boolean") {
            const auto& value = node.at("value");
            if (type == "Boolean") {
                result.fill(value.get<bool>() ? 1.f : 0.f);
            } else if (constantWidth == 1) {
                result.fill(value.get<float>());
            } else {
                if (!value.is_array() || value.size() != constantWidth) {
                    throw std::runtime_error(std::format("Material Graph node {} requires {} components", id, constantWidth));
                }
                for (unsigned i = 0; i < constantWidth; ++i) {
                    result[i] = value[i].get<float>();
                }
            }
            if (!std::ranges::all_of(result, [](float channel) { return std::isfinite(channel); })) {
                throw std::runtime_error(std::format("Material Graph node {} has a non-finite constant", id));
            }
            if (source_) {
                expression = std::format("float4({:.9e}f, {:.9e}f, {:.9e}f, {:.9e}f)",
                    result[0], result[1], result[2], result[3]);
            }
        } else if (type == "Parameter") {
            const auto property = node.at("property").get<std::string>();
            if (property == "baseColor") {
                result = parameters_.baseColor;
                expression = "baseColor";
            } else if (property == "emissive") {
                result = {parameters_.emissive[0], parameters_.emissive[1], parameters_.emissive[2], 1.f};
                expression = "float4(emissive, 1.0f)";
            } else if (property == "metallic") {
                result.fill(parameters_.metallic);
                expression = "metallic.xxxx";
            } else if (property == "roughness") {
                result.fill(parameters_.roughness);
                expression = "roughness.xxxx";
            } else {
                throw std::runtime_error("unknown material parameter: " + property);
            }
        } else if (type == "PublicParameter") {
            const auto key = node.at("parameter").get<std::string>();
            const auto& definition = definitions_.at(key);
            const auto& initial = definition.at("default");
            const auto override = overrides_ ? overrides_->find(key) : Json::const_iterator{};
            const bool overridden = overrides_ && override != overrides_->end();
            const auto& value = overridden ? *override : initial;
            if (initial.is_number() && value.is_number()) {
                result.fill(value.get<float>());
            } else if (initial.is_array() && value.is_array() && initial.size() == value.size() &&
                value.size() >= 2 && value.size() <= result.size()) {
                for (size_t channel = 0; channel < value.size(); ++channel) {
                    result[channel] = value[channel].get<float>();
                }
            } else if (initial.is_boolean() && value.is_boolean()) {
                result.fill(value.get<bool>() ? 1.f : 0.f);
            } else {
                throw std::runtime_error("public graph parameter type mismatch: " + key);
            }
            if (source_) {
                if (runtimeParameters_) {
                    const auto index = std::distance(definitions_.begin(), definitions_.find(key));
                    expression = std::format("asfloat(nexusGraphParameters.Load4(graphDataOffset + {}))", index * 16);
                } else {
                    expression = std::format("float4({:.9e}f, {:.9e}f, {:.9e}f, {:.9e}f)",
                        result[0], result[1], result[2], result[3]);
                }
            }
        } else if (type == "Swizzle" || type == "Split") {
            const int input = node.value("a", 0);
            const auto values = input ? Evaluate(input) : Vector{};
            const auto components = node.value("components", std::string(type == "Split" ? "x" : "xyz"));
            if (components.empty() || components.size() > (type == "Split" ? 1u : 4u) ||
                components.find_first_not_of("xyzw") != std::string::npos) {
                throw std::runtime_error("Material Graph channel selection must use x, y, z or w");
            }
            for (size_t index = 0; index < components.size(); ++index) {
                result[index] = values[std::string_view("xyzw").find(components[index])];
            }
            if (components.size() == 1) result.fill(result[0]);
            const auto operand = input ? prefix_ + std::to_string(input) : std::string("(0.0f).xxxx");
            expression = "float4((" + operand + ")." + components;
            if (components.size() == 1) expression += components + components + components;
            for (size_t index = std::max<size_t>(2, components.size()); components.size() > 1 && index < 4; ++index) {
                expression += ", 0";
            }
            expression += ")";
        } else if (type == "Combine" || type == "TilingOffset") {
            constexpr std::array pins{"a", "b", "weight", "d"};
            const bool combine = type == "Combine";
            std::array<std::string, 4> terms{"0.0f", "0.0f", "0.0f", "0.0f"};
            if (!combine) terms = {"uv", "float2(1, 1)", "float2(0, 0)", "0"};
            for (size_t index = 0; index < (combine ? 4u : 3u); ++index) {
                if (const auto link = node.find(pins[index]); link != node.end()) {
                    const auto input = link->get<int>();
                    const auto value = Evaluate(input);
                    terms[index] = prefix_ + std::to_string(input) + (combine ? ".x" : ".xy");
                    if (combine) result[index] = value[0];
                    else if (index == 0) result = value;
                    else for (size_t axis = 0; axis < 2; ++axis) {
                        if (index == 1) result[axis] *= value[axis];
                        else result[axis] += value[axis];
                    }
                }
            }
            if (!combine) result[2] = result[3] = 0;
            expression = combine ? std::format("float4({}, {}, {}, {})", terms[0], terms[1], terms[2], terms[3]) :
                std::format("float4({} * {} + {}, 0, 0)", terms[0], terms[1], terms[2]);
        } else if (type == "SimpleNoise" || type == "GradientNoise" || type == "Voronoi") {
            const unsigned mode = type == "SimpleNoise" ? 0 : type == "GradientNoise" ? 1 : 2;
            auto coordinates = std::string("uv");
            Vector fallback{};
            if (const auto link = node.find("a"); link != node.end()) {
                const int input = link->get<int>();
                fallback = Evaluate(input);
                coordinates = prefix_ + std::to_string(input) + ".xy";
            }
            result.fill(EvaluateNoise(fallback[0], fallback[1], mode));
            expression = std::format("NexusGraphNoise({}, {}u).xxxx", coordinates, mode);
        } else if (type == "PreviewValue") {
            const int input = node.at("a").get<int>();
            result = Evaluate(input);
            for (auto& channel : result) channel = std::clamp(channel, 0.f, 1.f);
            result[3] = 1.f;
            expression = std::format("float4(saturate({}{}.rgb), 1.0f)", prefix_, input);
        } else if (type == "StaticSwitch") {
            bool condition = node.value("condition", false);
            std::string parameter;
            if (node.contains("parameter")) {
                const auto name = node.at("parameter").get<std::string>();
                parameter = name;
                const auto& initial = definitions_.at(name).at("default");
                if (!initial.is_boolean()) {
                    throw std::runtime_error("Static Switch requires a Boolean parameter");
                }
                condition = overrides_ && overrides_->contains(name) ?
                    overrides_->at(name).get<bool>() : initial.get<bool>();
            }
            if (const auto link = node.find(condition ? "a" : "b"); link != node.end()) {
                const auto selected = link->get<int>();
                result = Evaluate(selected);
                expression = prefix_ + std::to_string(selected);
            } else {
                expression = "(0.0f).xxxx";
            }
            if (source_ && dynamicSwitches_ && !parameter.empty()) {
                const auto input = [&](const char* pin) {
                    if (const auto link = node.find(pin); link != node.end()) {
                        const auto id = link->get<int>();
                        Evaluate(id);
                        return prefix_ + std::to_string(id);
                    }
                    return std::string("(0.0f).xxxx");
                };
                const auto first = input("a");
                const auto second = input("b");
                const auto offset = std::distance(definitions_.begin(), definitions_.find(parameter)) * 16;
                expression = std::format("(nexusGraphParameters.Load(graphDataOffset + {}) != 0 ? {} : {})",
                    offset, first, second);
            }
        } else if (type == "FunctionInput") {
            if (depth_ == 0) {
                throw std::runtime_error("invalid Material Function input");
            }
            if (node.contains("name")) {
                const auto& argument = namedArguments_.at(node.at("name").get<std::string>());
                result = argument.first;
                expression = argument.second;
            } else {
                const int input = node.at("index").get<int>();
                if (input < 0 || input >= static_cast<int>(arguments_.size())) {
                    throw std::runtime_error("invalid Material Function input index");
                }
                result = arguments_[input].first;
                expression = arguments_[input].second;
            }
        } else if (type == "Function") {
            const auto name = node.at("function").get<std::string>();
            if (depth_ >= 8 || !functions_ || !functions_->is_object() || !functions_->contains(name)) {
                throw std::runtime_error("missing Material Function or recursion limit exceeded: " + name);
            }
            const auto& function = functions_->at(name);
            const auto prefix = prefix_ + std::to_string(id) + "_";
            MaterialGraphEvaluator nested(function, parameters_, source_, functions_, prefix, depth_ + 1, budget_,
                nullptr, runtimeParameters_, dynamicSwitches_);
            nested.definitions_ = definitions_;
            nested.overrides_ = overrides_;
            // 呼び出し元の式を先に評価し、関数ごとに独立した入力とノード名を使う。
            constexpr std::array pins{"a", "b"};
            for (size_t index = 0; index < pins.size(); ++index) {
                const auto linked = node.find(pins[index]);
                if (linked == node.end()) {
                    nested.arguments_[index].second = "(0.0f).xxxx";
                } else {
                    const int source = linked->get<int>();
                    nested.arguments_[index] = {Evaluate(source), prefix_ + std::to_string(source)};
                }
            }
            const auto typedValue = [&](const Json& value, const Json& definition) -> std::pair<Vector, std::string> {
                const auto pinType = definition.value("type", std::string("Float4"));
                const auto width = pinType == "Float" ? 1u : pinType == "Float2" ? 2u :
                    pinType == "Float3" ? 3u : (pinType == "Float4" || pinType == "Value") ? 4u : 0u;
                Vector components{};
                if (pinType == "Boolean") {
                    components.fill(value.get<bool>() ? 1.f : 0.f);
                } else if (width == 0) {
                    throw std::runtime_error("unknown Material Function port type: " + pinType);
                } else if (width == 1 && value.is_number()) {
                    components.fill(value.get<float>());
                } else if (value.is_array() && value.size() == width) {
                    for (unsigned i = 0; i < width; ++i) {
                        components[i] = value[i].get<float>();
                    }
                } else {
                    throw std::runtime_error("Material Function port default does not match its type");
                }
                return {components, std::format("float4({:.9e}f,{:.9e}f,{:.9e}f,{:.9e}f)",
                    components[0], components[1], components[2], components[3])};
            };
            if (function.contains("inputs")) {
                const auto links = node.value("arguments", Json::object());
                const auto& inputs = function.at("inputs");
                if (!links.is_object() || !inputs.is_object() || inputs.size() > 32) {
                    throw std::runtime_error("invalid Material Function input ports");
                }
                for (const auto& [port, definition] : inputs.items()) {
                    const auto portType = definition.value("type", std::string("Float4"));
                    const auto link = links.find(port);
                    if (portType == "Texture2D" || portType == "Sampler") {
                        const std::string kind = portType == "Texture2D" ? "TextureObject" : "Sampler";
                        const auto map = link != links.end() ? ResourceMap(link->get<int>(), kind) :
                            FixedGraphMap(definition, "default");
                        nested.namedResources_.emplace(port, std::pair{kind, map});
                    } else if (link != links.end()) {
                        const int linked = link->get<int>();
                        nested.namedArguments_[port] = {Evaluate(linked), prefix_ + std::to_string(linked)};
                    } else {
                        nested.namedArguments_[port] = typedValue(definition.at("default"), definition);
                    }
                }
            }
            int output = 0;
            if (function.contains("outputs")) {
                const auto& outputs = function.at("outputs");
                if (!outputs.is_object() || outputs.empty() || outputs.size() > 32) {
                    throw std::runtime_error("invalid Material Function output ports");
                }
                const auto port = node.value("output", outputs.begin().key());
                output = outputs.at(port).at("node").get<int>();
            } else {
                output = function.at("result").get<int>();
            }
            result = nested.Evaluate(output);
            expression = prefix + std::to_string(output);
        } else if (type == "CustomHlsl") {
            if (node.value("stage", "Pixel") != std::string_view("Pixel")) {
                throw std::runtime_error("Custom HLSL stage must be Pixel");
            }
            const auto fallback = node.at("fallback");
            if (fallback.is_number()) {
                result.fill(fallback.get<float>());
            } else if (fallback.is_array() && fallback.size() == 4) {
                result = fallback.get<Vector>();
            } else {
                throw std::runtime_error("Custom HLSL needs a scalar or float4 fallback for non-raster evaluation");
            }
            const bool externalFallback = !source_ && node.contains("source");
            const bool block = node.contains("body");
            const auto code = externalFallback ? std::string{} : node.at(block ? "body" : "expression").get<std::string>();
            const auto ray = node.value("rayBody", std::string{});
            if (!ray.empty() && ((!block && !externalFallback) || ray.size() > 16384 || ray.find_first_of("#\0", 0, 2) != std::string::npos ||
                ray.find("register") != std::string::npos)) {
                throw std::runtime_error("invalid Custom HLSL ray body");
            }
            if (!externalFallback && (code.empty() || (block && (code.size() > 16384 ||
                    code.find_first_of("#\0", 0, 2) != std::string::npos || code.find("register") != std::string::npos)) ||
                (!block && (code.size() > 2048 || code.find_first_of("#;{}\r\n") != std::string::npos ||
                    code.find("//") != std::string::npos || code.find("/*") != std::string::npos)))) {
                throw std::runtime_error("invalid Custom HLSL body or expression");
            }
            constexpr std::array pins{"a", "b"};
            std::array<std::string, 2> operands{"(0.0f).xxxx", "(0.0f).xxxx"};
            for (size_t index = 0; index < pins.size(); ++index) {
                if (const auto pin = node.find(pins[index]); pin != node.end()) {
                    const int linked = pin->get<int>();
                    Evaluate(linked);
                    operands[index] = prefix_ + std::to_string(linked);
                }
            }
            if (source_) {
                const auto variable = prefix_ + std::to_string(id);
                if (block) {
                    constexpr std::array<std::string_view, 4> types{"float", "float2", "float3", "float4"};
                    constexpr std::array swizzles{".x", ".xy", ".xyz", ""};
                    const auto typeIndex = [&](std::string_view key) {
                        const auto typeName = node.value(key, std::string("float4"));
                        for (size_t index = 0; index < types.size(); ++index) {
                            if (types[index] == typeName) {
                                return index;
                            }
                        }
                        throw std::runtime_error("invalid Custom HLSL type");
                    };
                    const auto identifier = [&](std::string_view key, const char* initial) {
                        auto name = node.value(key, std::string(initial));
                        constexpr auto letters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
                        constexpr auto valid = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
                        if (name.empty() || name.size() > 64 || name.find_first_of(letters) != 0 ||
                            name.find_first_not_of(valid) != std::string::npos) {
                            throw std::runtime_error("invalid Custom HLSL identifier");
                        }
                        return name;
                    };
                    const auto first = typeIndex("aType"), second = typeIndex("bType"), output = typeIndex("outputType");
                    const auto nameA = identifier("aName", "a"), nameB = identifier("bName", "b");
                    const auto function = variable + "_" + identifier("functionName", "Evaluate");
                    // 画面微分を使う Pixel 処理には、交差シェーダー向けの代替本体を指定できる。
                    const auto body = ray.empty() ? code : "#ifdef NEXUS_GRAPH_RAY\n" + ray + "\n#else\n" + code + "\n#endif";
                    const auto definition = std::format(
                        "{} {}({} {}, {} {}, float2 uv, float3 normal, float3 view, float time) {{\n{}\n}}\n",
                        types[output], function, types[first], nameA, types[second], nameB, body);
                    source_->insert(0, definition);
                    const auto call = std::format("{}({}{}, {}{}, uv, normal, view, time)",
                        function, operands[0], swizzles[first], operands[1], swizzles[second]);
                    constexpr std::array outputPadding{"", ", 0, 0", ", 0", ""};
                    *source_ += std::format("    const float4 {} = float4({}{}{});\n", variable, call,
                        output == 0 ? ".xxxx" : "", outputPadding[output]);
                } else {
                    *source_ += std::format("    float4 {}; {{ const float4 a = {}; const float4 b = {}; {} = ({}); }}\n",
                        variable, operands[0], operands[1], variable, code);
                }
            }
        } else if (const auto input = std::ranges::find_if(kGraphInputs, [&](const auto& entry) {
                       return entry.operation.name == type;
                   }); input != std::end(kGraphInputs)) {
            result = input->fallback;
            expression = input->hlsl;
        } else if (const auto vectorOp = std::ranges::find_if(kGraphVectorMath, [&](const auto& entry) {
                       return entry.operation.name == type;
                   }); vectorOp != std::end(kGraphVectorMath)) {
            std::array<GraphVector3, 2> operands {};
            std::array<std::string, 2> sourceOperands{"(0.0f).xxxx", "(0.0f).xxxx"};
            constexpr std::array pins{"a", "b"};
            for (unsigned i = 0; i < vectorOp->operation.pinCount; ++i) {
                if (const auto link = node.find(pins[i]); link != node.end()) {
                    const auto connected = link->get<int>();
                    const auto values = Evaluate(connected);
                    operands[i] = {values[0], values[1], values[2]};
                    sourceOperands[i] = prefix_ + std::to_string(connected);
                }
            }
            result = vectorOp->evaluate(operands[0], operands[1]);
            if (source_) expression = std::vformat(vectorOp->hlsl, std::make_format_args(sourceOperands[0], sourceOperands[1]));
        } else if (const auto op = std::ranges::find_if(kGraphMath, [&](const auto& entry) {
                       return entry.operation.name == type;
                   }); op != std::end(kGraphMath)) {
            constexpr std::array pins{"a", "b", "weight"};
            std::array<Vector, 3> operands {};
            std::array<std::string, 3> sourceOperands;
            for (unsigned i = 0; i < op->operation.pinCount; ++i) {
                if (const auto link = node.find(pins[i]); link != node.end()) {
                    const auto connected = link->get<int>();
                    operands[i] = Evaluate(connected);
                    sourceOperands[i] = prefix_ + std::to_string(connected);
                } else {
                    operands[i].fill(op->defaults[i]);
                    sourceOperands[i] = std::format("({:.9e}f).xxxx", op->defaults[i]);
                }
            }
            if (source_) {
                expression = std::vformat(op->hlsl,
                    std::make_format_args(sourceOperands[0], sourceOperands[1], sourceOperands[2]));
            }
            for (size_t channel = 0; channel < result.size(); ++channel) {
                result[channel] = op->evaluate(operands[0][channel], operands[1][channel], operands[2][channel]);
            }
        } else {
            throw std::runtime_error("unsupported material graph node: " + type);
        }
        if (!std::ranges::all_of(result, [](float value) {
            return std::isfinite(value);
        })) {
            throw std::runtime_error("material graph produced a non-finite parameter");
        }
        if (source_ && type != "CustomHlsl") {
            *source_ += std::format("    const float4 {}{} = {};\n", prefix_, id, expression);
        }
        active_.erase(id);
        values_.emplace(id, result);
        return result;
    }
    std::string* source_;
    MaterialOverride parameters_; //< Graph出力が次のParameter参照値を上書きしないよう、評価前の値を固定する。
    const Json* functions_;
    std::string prefix_;
    unsigned depth_;
    unsigned ownedBudget_ = 512;
    unsigned* budget_;
    Json definitions_;
    const Json* overrides_;
    bool runtimeParameters_;
    bool dynamicSwitches_;
    std::array<std::pair<Vector, std::string>, 2> arguments_{};
    std::map<std::string, std::pair<Vector, std::string>> namedArguments_;
    std::map<std::string, std::pair<std::string, std::string>> namedResources_;
    std::map<int, const Json*> nodes_;
    std::map<int, Vector> values_;
    std::set<int> active_;
};

// Attributesを既存の値ノードへ展開し、CPU評価とHLSLで同じ出力優先順位を使う。
enum class GraphPinKind { Value, Boolean, Texture, Sampler, Attributes };
constexpr std::array kGraphAttributeFields{
    std::pair{"baseColor", 4u}, std::pair{"metallic", 1u}, std::pair{"roughness", 1u},
    std::pair{"emissive", 3u}, std::pair{"normal", 3u}, std::pair{"ambientOcclusion", 1u},
    std::pair{"opacity", 1u}
};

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

Result<ResolvedMaterialAsset> ResolveMaterial(const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::string& reference, bool engineAsset, std::vector<std::filesystem::path>& chain,
    const std::string_view* draft = nullptr, const MaterialDrafts* drafts = nullptr, const Json* inheritedOverrides = nullptr) {
    try {
        // Engineの親はEngineに閉じる。Project向けのIDフォールバックは材質継承に適用しない。
        const auto path = engineAsset ?
            ResolveAssetReference(engine, reference.starts_with("engine://") ? reference.substr(9) : reference) :
            ResolveRuntimeAssetReference(project, engine, reference);
        if (!path) {
            return std::unexpected(path.error());
        }
        std::string_view applied;
        if (!draft && drafts && !engineAsset) {
            const auto found = std::ranges::find_if(*drafts, [&](const auto& entry) {
                return SameFilePath(entry.first, *path);
            });
            if (found != drafts->end()) {
                applied = found->second;
                draft = &applied;
            }
        }
        const auto extension = path->extension();
        const bool instance = extension == ".nxmatinstance";
        if ((!instance && extension != ".nxmat") || (draft ? draft->size() : std::filesystem::file_size(*path)) > 65536) {
            return std::unexpected(InvalidMaterial(reference, "expected a material document under 64 KiB"));
        }
        if (chain.size() == 32 || std::ranges::any_of(chain, [&](const auto& parent) {
                return SameFilePath(parent, *path);
            })) {
            return std::unexpected(InvalidMaterial(reference, "inheritance cycle or depth limit"));
        }

        std::ifstream input(NativeFilePath(*path), std::ios::binary);
        const auto document = draft ? Json::parse(*draft) : Json::parse(input);
        if (!document.is_object() || document.at("version") != 1) {
            return std::unexpected(InvalidMaterial(reference, "unsupported schema"));
        }
        ResolvedMaterialAsset result;
        result.surface.enabled = true;
        const auto parameters = document.value("parameters", Json::object());
        if (!parameters.is_object()) {
            return std::unexpected(InvalidMaterial(reference, "parameters must be an object"));
        }
        auto graphOverrides = parameters.value("graphValues", Json::object());
        if (!graphOverrides.is_object()) {
            return std::unexpected(InvalidMaterial(reference, "graphValues must be an object"));
        }
        if (inheritedOverrides) {
            graphOverrides.update(*inheritedOverrides);
        }
        if (instance) {
            const auto parentReference = document.at("parent").get<std::string>();
            if (parentReference.empty() || parentReference.starts_with("editor://") ||
                (engineAsset && parentReference.starts_with("project://"))) {
                return std::unexpected(InvalidMaterial(reference, "invalid parent content scope"));
            }
            chain.push_back(*path);
            auto parent = ResolveMaterial(project, engine, parentReference,
                engineAsset || parentReference.starts_with("engine://"), chain, nullptr, drafts, &graphOverrides);
            chain.pop_back();
            if (!parent) {
                return parent;
            }
            result = std::move(*parent);
        } else {
            const auto shader = document.at("template").get<std::string>();
            if (shader == "Blockout") {
                result.worldTileSize = 1;
            } else if (shader == "Unlit") {
                result.unlit = true;
            } else if (shader == "Emissive") {
                result.surface.emissive = {2.f, .65f, .2f};
            } else if (shader == "Transparent") {
                result.alphaBlend = true;
                result.surface.baseColor[3] = .35f;
            } else if (shader != "StandardPBR") {
                return std::unexpected(InvalidMaterial(reference, "unsupported template"));
            }
        }
        if (parameters.contains("alphaMode")) {
            const auto mode = parameters.at("alphaMode").get<std::string>();
            if (mode != "Opaque" && mode != "Mask" && mode != "Blend") {
                return std::unexpected(InvalidMaterial(reference, "unsupported alpha mode"));
            }
            result.alphaBlend = mode == "Blend";
            result.alphaCutoff = mode == "Mask" ? (result.alphaCutoff >= 0 ? result.alphaCutoff : 0.5f) : -1.0f;
        }
        if (parameters.contains("alphaCutoff")) {
            const auto cutoff = parameters.at("alphaCutoff").get<float>();
            if (!std::isfinite(cutoff) || cutoff < 0 || cutoff > 1) {
                return std::unexpected(InvalidMaterial(reference, "alpha cutoff must be in [0, 1]"));
            }
            if (result.alphaCutoff >= 0) {
                result.alphaCutoff = cutoff;
            }
        }
        auto& surface = result.surface;
        surface.baseColor = parameters.value("baseColor", surface.baseColor);
        surface.metallic = parameters.value("metallic", surface.metallic);
        surface.roughness = parameters.value("roughness", surface.roughness);
        surface.normalScale = parameters.value("normalScale", surface.normalScale);
        surface.emissive = parameters.value("emissive", surface.emissive);
        surface.occlusionStrength = parameters.value("occlusionStrength", surface.occlusionStrength);
        result.worldTileSize = parameters.value("worldTileSize", result.worldTileSize);
        result.projectionSharpness = parameters.value("projectionSharpness", result.projectionSharpness);
        if (parameters.contains("projectionMode")) {
            const auto mode = parameters.at("projectionMode").get<std::string>();
            if (mode == "MeshUV") {
                result.worldTileSize = 0.f;
            } else if (mode == "WorldAligned" || mode == "ObjectAligned") {
                if (result.worldTileSize <= 0.f) {
                    result.worldTileSize = 1.f;
                }
            } else {
                return std::unexpected(InvalidMaterial(reference, "unknown texture projection mode"));
            }
            result.objectAligned = mode == "ObjectAligned";
        }
        auto textures = Json::object();
        if (parameters.contains("textureSet")) {
            const auto set = parameters.at("textureSet").get<std::string>();
            if (!set.empty()) {
                if (set.starts_with("editor://") || (engineAsset && set.starts_with("project://"))) {
                    return std::unexpected(InvalidMaterial(reference, "invalid PBR Texture Set scope"));
                }
                const bool qualifiedEngine = set.starts_with("engine://");
                const auto setPath = engineAsset || qualifiedEngine ?
                    ResolveAssetReference(engine, qualifiedEngine ? set.substr(9) : set) :
                    ResolveRuntimeAssetReference(project, engine, set);
                if (!setPath || setPath->extension() != ".nxpbrset" || std::filesystem::file_size(*setPath) > 65536) {
                    return std::unexpected(InvalidMaterial(reference, "invalid PBR Texture Set reference"));
                }
                std::ifstream stream(NativeFilePath(*setPath), std::ios::binary);
                const auto textureSet = Json::parse(stream);
                textures = textureSet.at("parameters");
                if (textureSet.at("version") != 1 || !textures.is_object()) {
                    return std::unexpected(InvalidMaterial(reference, "unsupported PBR Texture Set schema"));
                }
                // Set内の画像は作者のルートで解決し、利用するMaterial側のルートに付け替えない。
                const auto relative = setPath->lexically_relative(engine);
                if (engineAsset || qualifiedEngine ||
                    (!engine.empty() && !relative.empty() && *relative.begin() != "..")) {
                    for (const auto& [key, value] : textures.items()) {
                        if (key.ends_with("Texture")) {
                            auto imageReference = value.get<std::string>();
                            if (imageReference.starts_with("project://") || imageReference.starts_with("editor://")) {
                                return std::unexpected(InvalidMaterial(reference, "invalid Engine PBR texture scope"));
                            }
                            if (!imageReference.empty() && !imageReference.starts_with("engine://")) {
                                textures[key] = "engine://" + imageReference;
                            }
                        }
                    }
                }
            }
        }
        textures.update(parameters);
        constexpr std::array channelKeys{"metallicChannel", "roughnessChannel", "occlusionChannel"};
        for (uint32_t channel = 0; channel < channelKeys.size(); ++channel) {
            const auto value = textures.find(channelKeys[channel]);
            if (value == textures.end()) {
                continue;
            }
            if (!value->is_number_integer() || value->get<int64_t>() < 0 || value->get<int64_t>() > 3) {
                return std::unexpected(InvalidMaterial(reference, "texture channel must be 0 (R) through 3 (A)"));
            }
            const uint32_t shift = channel * 2;
            result.textureMaps.channels = static_cast<uint8_t>((result.textureMaps.channels & ~(3u << shift)) |
                (value->get<uint32_t>() << shift));
        }
        const auto resolveTexture = [&](const char* key, std::string& texture) -> Result<void> {
            if (textures.contains(key)) {
                texture = textures.at(key).get<std::string>();
                if (texture.starts_with("editor://") || (engineAsset && texture.starts_with("project://"))) {
                    return std::unexpected(InvalidMaterial(reference, std::string(key) + ": invalid texture content scope"));
                }
                // 継承後もテクスチャの作者側ルートを保つ。
                if (engineAsset && !texture.empty() && !texture.starts_with("engine://")) {
                    texture.insert(0, "engine://");
                }
            }
            if (!texture.empty()) {
                const auto path = ResolveRuntimeAssetReference(project, engine, texture);
                if (!path || !std::filesystem::is_regular_file(*path)) {
                    return std::unexpected(InvalidMaterial(reference, std::string(key) + ": texture was not found"));
                }
            }
            return {};
        };
        if (const auto resolved = resolveTexture("baseColorTexture", result.baseColorTexture); !resolved) {
            return std::unexpected(resolved.error());
        }
        for (size_t index = 0; index < kMaterialTextureKeys.size(); ++index) {
            if (const auto resolved = resolveTexture(kMaterialTextureKeys[index], result.textureMaps.references[index]); !resolved) {
                return std::unexpected(resolved.error());
            }
        }
        if (document.contains("graph")) {
            if (instance) {
                return std::unexpected(InvalidMaterial(reference, "a graph belongs to the parent material"));
            }
            auto program = std::make_shared<MaterialGraphProgram>();
            program->projectContent = project;
            program->engineContent = engine;
            auto graphDocument = document;
            auto& authoredGraph = graphDocument.at("graph");
            ResolveMaterialFunctions(authoredGraph, project, engine, engineAsset, &program->externalSources);
            ResolveCustomHlslSources(authoredGraph, project, engine, engineAsset, &program->externalSources);
            const auto graph = LowerMaterialAttributes(authoredGraph);
            const auto& graphOutputs = graph.at("outputs");
            program->outputMask = 0; // 接続済みの出力だけで、標準の材質チャンネルを置き換える。
            constexpr std::array surfaceFields{"baseColor", "metallic", "roughness", "emissive"};
            for (size_t i = 0; i < surfaceFields.size(); ++i) {
                if (graphOutputs.contains(surfaceFields[i])) {
                    program->outputMask |= static_cast<uint8_t>(1u << i);
                }
            }
            if (graphOutputs.contains("opacity") || graphOutputs.contains("opacityMask")) {
                program->outputMask |= 16;
            }
            if (graphOutputs.contains("normal")) program->outputMask |= 32;
            if (graphOutputs.contains("ambientOcclusion")) program->outputMask |= 64;
            if (parameters.value("graphColorIncludesTexture", false)) program->outputMask |= 128;
            const auto functions = graph.find("functions");
            const auto definitions = graph.value("parameters", Json::object());
            if (!definitions.is_object() || definitions.size() > 64) {
                return std::unexpected(InvalidMaterial(reference, "invalid graph parameter definitions"));
            }
            std::set<std::string, std::less<>> referenceNames;
            auto effectiveGraphOverrides = parameters.value("graphValues", Json::object());
            for (const auto& [id, definition] : definitions.items()) {
                const auto& fallback = definition.at("default");
                PublicMaterialValue parameter{};
                parameter.id = id;
                parameter.label = definition.value("label", id);
                parameter.referenceName = definition.value("referenceName", id);
                parameter.group = definition.value("group", std::string{});
                parameter.unit = definition.value("unit", std::string{});
                parameter.description = definition.value("description", std::string{});
                parameter.order = definition.value("order", 0);
                parameter.exposeToParameters = definition.value("exposeToParameters", true);
                parameter.exposeToInstance = definition.value("exposeToInstance", true);
                parameter.accessibleFromScript = definition.value("accessibleFromScript", true);
                if (id.empty() || parameter.referenceName.empty() ||
                    (parameter.referenceName != id && definitions.contains(parameter.referenceName)) ||
                    !referenceNames.insert(parameter.referenceName).second) {
                    return std::unexpected(InvalidMaterial(reference, "duplicate or empty Graph parameter reference name: " + id));
                }
                for (const auto& [key, bound] : {std::pair{"min", &parameter.minimum}, std::pair{"max", &parameter.maximum}}) {
                    if (definition.contains(key)) {
                        *bound = definition.at(key).get<float>();
                        if (!std::isfinite(**bound)) {
                            return std::unexpected(InvalidMaterial(reference, "invalid Graph parameter editing range: " + id));
                        }
                    }
                }
                if (parameter.minimum && parameter.maximum && *parameter.minimum > *parameter.maximum) {
                    return std::unexpected(InvalidMaterial(reference, "invalid Graph parameter editing range: " + id));
                }
                const auto type = definition.value("type", std::string{});
                // インスタンスの公開を止めても、ベース材質で設定した値と既存の保存値は維持する。
                if (parameter.exposeToInstance && inheritedOverrides && inheritedOverrides->contains(id)) {
                    const auto& inherited = inheritedOverrides->at(id);
                    const bool compatibleResource = fallback.is_string() && inherited.is_string() &&
                        (IsGraphSamplerPreset(inherited.get_ref<const std::string&>()) == (type == "Sampler"));
                    const bool compatible = (fallback.is_number() && inherited.is_number()) ||
                        (fallback.is_boolean() && inherited.is_boolean()) || compatibleResource ||
                        (fallback.is_array() && inherited.is_array() && fallback.size() == inherited.size() &&
                            std::ranges::all_of(inherited, [](const auto& channel) { return channel.is_number(); }));
                    if (compatible) {
                        effectiveGraphOverrides[id] = inherited;
                    }
                }
                const auto actual = effectiveGraphOverrides.find(id);
                const auto& value = actual == effectiveGraphOverrides.end() ? fallback : *actual;
                parameter.type = type.empty() ? (fallback.is_boolean() ? "Boolean" : fallback.is_array() ?
                    (fallback.size() == 4 ? "Color" : "Float" + std::to_string(fallback.size())) : "Float") : type;
                const auto& declared = parameter.type;
                const bool matchingType = (declared == "Float" && fallback.is_number()) ||
                    (declared == "Boolean" && fallback.is_boolean()) ||
                    ((declared == "Texture2D" || declared == "Sampler") && fallback.is_string()) ||
                    (fallback.is_array() && ((declared == "Float2" && fallback.size() == 2) ||
                        (declared == "Float3" && fallback.size() == 3) ||
                        ((declared == "Float4" || declared == "Color") && fallback.size() == 4)));
                if (!matchingType) {
                    return std::unexpected(InvalidMaterial(reference, "invalid Graph parameter type: " + id));
                }
                if (type == "Texture2D" || type == "Sampler") {
                    auto resource = value.get<std::string>();
                    if (type == "Sampler") {
                        if (!IsGraphSamplerPreset(resource)) {
                            return std::unexpected(InvalidMaterial(reference, "invalid Graph sampler preset"));
                        }
                        parameter.resourceKind = GraphResourceKind::Sampler;
                    } else {
                        parameter.resourceKind = GraphResourceKind::Texture;
                        if (!resource.empty()) {
                            if (engineAsset && resource.starts_with("project://")) {
                                return std::unexpected(InvalidMaterial(reference, "Engine graph depends on Project Content"));
                            }
                            if (engineAsset && !resource.starts_with("engine://")) {
                                resource = "engine://" + resource;
                            }
                            const auto texturePath = ResolveRuntimeAssetReference(project, engine, resource);
                            if (!texturePath) {
                                return std::unexpected(texturePath.error());
                            }
                        }
                    }
                    parameter.value = resource;
                    program->resourceParameters.push_back({program->parameters.size(), parameter.resourceKind, std::move(resource)});
                    program->parameters.emplace_back();
                } else if (fallback.is_number() && value.is_number() && std::isfinite(value.get<float>())) {
                    parameter.value = value.get<float>();
                    const auto scalar = std::get<float>(parameter.value);
                    program->parameters.push_back({scalar, scalar, scalar, scalar});
                } else if (fallback.is_array() && fallback.size() >= 2 && fallback.size() <= 4 &&
                    value.is_array() && value.size() == fallback.size() && std::ranges::all_of(value, [](const auto& channel) {
                        return channel.is_number() && std::isfinite(channel.template get<float>());
                    })) {
                    if (value.size() == 2) {
                        parameter.value = value.get<std::array<float, 2>>();
                    } else if (value.size() == 3) {
                        parameter.value = value.get<std::array<float, 3>>();
                    } else {
                        parameter.value = value.get<std::array<float, 4>>();
                    }
                    std::array<float, 4> row{};
                    for (size_t channel = 0; channel < value.size(); ++channel) {
                        row[channel] = value[channel].get<float>();
                    }
                    program->parameters.push_back(row);
                } else if (fallback.is_boolean() && value.is_boolean()) {
                    parameter.value = value.get<bool>();
                    std::array<float, 4> row{};
                    row.fill(value.get<bool>() ? 1.f : 0.f);
                    program->parameters.push_back(row);
                } else {
                    return std::unexpected(InvalidMaterial(reference, "type mismatch for graph parameter " + id));
                }
                program->parameterIds.push_back(id);
                program->parameterTypes.push_back(parameter.value.index());
                result.publicValues.push_back(std::move(parameter));
            }
            std::ranges::sort(result.publicValues, [](const auto& a, const auto& b) {
                return std::tie(a.group, a.order, a.id) < std::tie(b.group, b.order, b.id);
            });
            graphOverrides = std::move(effectiveGraphOverrides);
            program->inputs = surface;
            graphDocument["parameters"]["graphValues"] = graphOverrides;
            auto generated = GenerateMaterialGraphPixelHlsl(graphDocument.dump());
            if (!generated) {
                return std::unexpected(generated.error());
            }
            program->pixelSource = std::move(*generated);
            if (std::ranges::find(program->parameterTypes, size_t{2}) != program->parameterTypes.end()) {
                auto dynamic = GenerateMaterialGraphPixelHlsl(graphDocument.dump(), {}, {}, false, true);
                if (!dynamic) {
                    return std::unexpected(dynamic.error());
                }
                program->dynamicSwitchSource = std::move(*dynamic);
            }
            result.graphProgram = std::move(program);
            MaterialGraphEvaluator(graph, surface, nullptr, functions == graph.end() ? nullptr : &*functions, "node_", 0, nullptr, &graphOverrides).Apply(graph, surface);
        }
        if (instance && result.graphProgram) {
            constexpr std::array fields{"baseColor", "metallic", "roughness", "emissive"};
            uint8_t mask = result.graphProgram->outputMask;
            for (size_t i = 0; i < fields.size(); ++i) {
                if (parameters.contains(fields[i])) {
                    mask = static_cast<uint8_t>(mask & ~(1u << i));
                }
            }
            if (mask != result.graphProgram->outputMask) {
                auto updated = std::make_shared<MaterialGraphProgram>(*result.graphProgram);
                updated->outputMask = mask;
                result.graphProgram = std::move(updated);
            }
        }
        if (result.graphProgram && !inheritedOverrides) {
            auto program = std::make_shared<MaterialGraphProgram>(*result.graphProgram);
            program->assetReference = reference;
            const auto readCooked = [&](std::wstring_view suffix, std::vector<uint8_t>& bytes) {
                auto cookedPath = *path;
                cookedPath += suffix;
                std::ifstream cooked(NativeFilePath(cookedPath), std::ios::binary | std::ios::ate);
                if (!cooked.is_open()) {
                    return;
                }
                const auto length = cooked.tellg();
                if (length < 4 || length > 16 * 1024 * 1024) {
                    throw std::runtime_error("invalid cooked graph size");
                }
                bytes.resize(static_cast<size_t>(length));
                cooked.seekg(0);
                if (!cooked.read(reinterpret_cast<char*>(bytes.data()), length)) {
                    throw std::runtime_error("could not read cooked graph");
                }
            };
            if (!draft && !drafts) {
                readCooked(L".graph.ps.dxil", program->cookedPixel);
                if (!program->dynamicSwitchSource.empty()) {
                    readCooked(L".graph.dynamic.ps.dxil", program->cookedDynamicSwitch);
                }
            }
            result.graphProgram = std::move(program);
        }
        if (!surface.IsValid() || !std::isfinite(result.worldTileSize) || result.worldTileSize < 0 ||
            !std::isfinite(result.projectionSharpness) || result.projectionSharpness < 1 || result.projectionSharpness > 32) {
            return std::unexpected(InvalidMaterial(reference, "parameter value outside its supported range"));
        }
        return result;
    } catch (const std::exception& exception) {
        return std::unexpected(InvalidMaterial(reference, exception.what()));
    }
}
}

std::optional<MaterialOperandDefault> MaterialGraphDefault(std::string_view type, unsigned slot) {
    // 評価とシェーダー生成が参照する演算定義から取得し、エディターに数値を複製しない。
    for (const auto& op : kGraphMath) {
        if (op.operation.name == type && slot < op.operation.pinCount) {
            return MaterialOperandDefault{1, {op.defaults[slot]}};
        }
    }
    for (const auto& op : kGraphVectorMath) {
        if (op.operation.name == type && slot < op.operation.pinCount) {
            return MaterialOperandDefault{3, {}};
        }
    }
    if (type == "Combine" && slot < 4) {
        return MaterialOperandDefault{1, {}};
    }
    if (type == "TilingOffset" && (slot == 1 || slot == 2)) {
        const float value = slot == 1 ? 1.f : 0.f;
        return MaterialOperandDefault{2, {value, value}};
    }
    return std::nullopt;
}

std::span<const MaterialGraphOperation> MaterialGraphOperations() {
    return kMaterialMathOperations;
}

static Result<std::string> GenerateGraphHlsl(std::string_view contents,
    const std::filesystem::path& project, const std::filesystem::path& engine, bool engineScope, bool runtimeParameters,
    bool dynamicSwitches = false) {
    if (contents.size() > 4u * 1024u * 1024u) {
        return std::unexpected(InvalidMaterial({}, "expanded material graph exceeds 4 MiB"));
    }
    try {
        const auto document = Json::parse(contents);
        auto graph = document.at("graph");
        ResolveMaterialFunctions(graph, project, engine, engineScope);
        ResolveCustomHlslSources(graph, project, engine, engineScope);
        graph = LowerMaterialAttributes(graph);
        std::string source = "export float4 NexusEvaluateMaterial(uint outputId, float4 baseColor, float metallic, "
            "float roughness, float3 emissive, float2 uv, float3 normal, float3 view, float time, "
            "uint graphDataIndex, uint graphDataOffset, float3 graphWorldPosition, float3 graphLocalPosition, "
            "float3 graphObjectPosition, float4 graphVertexColor, float3 graphCameraPosition, "
            "uint4 graphTextures, uint4 graphSamplers, uint2 graphOcclusion) {\n";
        if (graph.contains("parameters") && !graph.at("parameters").empty()) {
            source += "    ByteAddressBuffer nexusGraphParameters = ResourceDescriptorHeap[NonUniformResourceIndex(graphDataIndex)];\n";
        }
        MaterialOverride values;
        const auto overrides = document.value("parameters", Json::object()).value("graphValues", Json::object());
        if (!overrides.is_object()) {
            throw std::runtime_error("graphValues must be an object");
        }
        const auto functions = graph.find("functions");
        MaterialGraphEvaluator(graph, values, &source, functions == graph.end() ? nullptr : &*functions,
            "node_", 0, nullptr, &overrides, runtimeParameters, dynamicSwitches).Apply(graph, values);
        constexpr std::array fields{"baseColor", "metallic", "roughness", "emissive", "uvOffset", "opacity",
            "normal", "ambientOcclusion", "opacityMask"};
        constexpr std::array defaults{"baseColor", "metallic.xxxx", "roughness.xxxx", "float4(emissive, 1.0f)", "0", "1",
            "float4(normal, 0)", "1", "1"};
        source += "    switch (outputId) {\n";
        const auto& outputs = graph.at("outputs");
        for (size_t index = 0; index < fields.size(); ++index) {
            const auto found = outputs.find(fields[index]);
            const std::string expression = found != outputs.end() ? "node_" + std::to_string(found->get<int>()) :
                defaults[index];
            source += std::format("    case {}: return {};\n", index, expression);
        }
        source += "    default: return 0;\n    }\n}\n";
        if (source.find("NexusGraphSmoothstep(") != std::string::npos) {
            source.insert(0, "float4 NexusGraphSmoothstep(float4 a, float4 b, float4 value) { "
                "float4 t = saturate((value - a) / max(b - a, 1e-8f)); return t * t * (3 - 2 * t); }\n");
        }
        if (source.find("NexusGraphTextureSample(") != std::string::npos) {
            source.insert(0, "float4 NexusGraphTextureSample(uint index, uint samplerIndex, float2 uv, float4 fallbackValue) { "
                "if (index == 0) return fallbackValue; Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(index)]; "
                "SamplerState state = SamplerDescriptorHeap[NonUniformResourceIndex(samplerIndex)];\n"
                "#ifdef NEXUS_GRAPH_RAY\nreturn map.SampleLevel(state, uv, 0);\n"
                "#else\nreturn map.Sample(state, uv);\n#endif\n}\n");
        }
        if (source.find("NexusGraphProjectedSample(") != std::string::npos) {
            source.insert(0, "#include \"PrimitiveGraphProjection.hlsli\"\n");
        }
        if (source.find("NexusGraphNoise(") != std::string::npos) {
            source.insert(0, R"hlsl(
float NexusGraphHash(int2 cell, uint seed) {
    uint key = uint(cell.x) * 0x9e3779b9u ^ uint(cell.y) * 0x85ebca6bu ^ seed;
    key = (key ^ (key >> 16)) * 0x7feb352du;
    key = (key ^ (key >> 15)) * 0x846ca68bu;
    return float((key ^ (key >> 16)) & 0xffffffu) / 16777216.0f;
}
float NexusGraphNoise(float2 position, uint mode) {
    position = clamp(position, -1000000.0f, 1000000.0f);
    int2 cell = int2(floor(position));
    float2 local = frac(position);
    if (mode == 2) {
        float nearest = 2.0f;
        [unroll] for (int y = -1; y <= 1; ++y) {
            [unroll] for (int x = -1; x <= 1; ++x) {
                int2 offset = int2(x, y);
                float2 cellDelta = float2(offset) + float2(NexusGraphHash(cell + offset, 0),
                    NexusGraphHash(cell + offset, 17)) - local;
                nearest = min(nearest, dot(cellDelta, cellDelta));
            }
        }
        return sqrt(nearest);
    }
    float4 corners;
    [unroll] for (uint index = 0; index < 4; ++index) {
        int2 corner = int2(index & 1, index >> 1);
        float hash = NexusGraphHash(cell + corner, 0);
        float angle = hash * 6.283185307f;
        corners[index] = mode == 0 ? hash : dot(float2(cos(angle), sin(angle)), local - float2(corner));
    }
    float2 t = local * local * (3.0f - 2.0f * local);
    float value = lerp(lerp(corners.x, corners.y, t.x), lerp(corners.z, corners.w, t.x), t.y);
    return mode == 0 ? value : saturate(value + 0.5f);
}
)hlsl");
        }
        return source;
    } catch (const std::exception& exception) {
        return std::unexpected(InvalidMaterial({}, exception.what()));
    }
}

Result<std::string> GenerateMaterialGraphHlsl(std::string_view contents,
    const std::filesystem::path& project, const std::filesystem::path& engine, bool engineScope) {
    return GenerateGraphHlsl(contents, project, engine, engineScope, false);
}

Result<std::string> GenerateMaterialGraphPixelHlsl(std::string_view contents,
    const std::filesystem::path& project, const std::filesystem::path& engine, bool engineScope, bool dynamicSwitches) {
    auto code = GenerateGraphHlsl(contents, project, engine, engineScope, true, dynamicSwitches);
    if (!code) {
        return std::unexpected(code.error());
    }
    const auto exportPosition = code->rfind("export float4 NexusEvaluateMaterial(");
    code->erase(exportPosition, std::string_view("export ").size());
    return "#define NEXUS_GRAPH_PIXEL 1\n" + *code + "\n#include \"Primitive.PS.hlsl\"\n";
}

Result<ResolvedMaterialAsset> LoadMaterialAsset(const std::filesystem::path& project,
    const std::filesystem::path& engine, const std::string& reference, const MaterialDrafts* drafts) {
    std::vector<std::filesystem::path> chain;
    return ResolveMaterial(project, engine, reference, reference.starts_with("engine://"), chain, nullptr, drafts);
}

Result<ResolvedMaterialAsset> EvaluateMaterialDraft(const std::filesystem::path& project,
    const std::filesystem::path& engine, const std::string& reference, std::string_view contents) {
    std::vector<std::filesystem::path> chain;
    return ResolveMaterial(project, engine, reference, reference.starts_with("engine://"), chain, &contents);
}

Result<void> SaveMaterialAsset(const std::filesystem::path& project, const std::filesystem::path& engine,
    const std::filesystem::path& file, std::string_view contents, const std::string* original) {
    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(project, error);
    if (error || project.empty()) {
        return std::unexpected(InvalidMaterial({}, "project root unavailable"));
    }
    const auto encoded = file.lexically_relative(root).generic_u8string();
    const std::string relative(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    const auto target = ResolveFileWithinRoot(root, relative);
    if (!target) {
        return std::unexpected(target.error());
    }

    // 配布ルートがProject配下に置かれていても、その内容を編集対象にしない。
    if (!engine.empty()) {
        const auto standardRoot = std::filesystem::weakly_canonical(engine, error);
        const auto engineRelative = target->lexically_relative(standardRoot);
        if (error || (!engineRelative.empty() && !engineRelative.is_absolute() && *engineRelative.begin() != "..")) {
            return std::unexpected(InvalidMaterial(relative, "Engine Content is read-only"));
        }
    }
    auto validated = EvaluateMaterialDraft(root, engine, relative, contents);
    if (!validated) {
        return std::unexpected(validated.error());
    }
    return WithFileLock(*target, [&]() -> Result<void> {
        if (original) {
            std::ifstream input(NativeFilePath(*target), std::ios::binary);
            const std::string disk{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
            if (!input || disk != *original) {
                return std::unexpected(InvalidMaterial(relative, "file changed on disk; reopen before saving"));
            }
        }
        return WriteFileAtomically(*target, std::string(contents), original != nullptr);
    });
}
}
