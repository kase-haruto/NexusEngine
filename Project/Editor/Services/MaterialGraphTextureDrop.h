#pragma once
#include "ThirdParty/nlohmann/json.hpp"
#include <string>
#include <string_view>

namespace NexusEngine::UI {
inline bool MaterialGraphSampleType(std::string_view type) {
    return type == "TextureSample" || type == "WorldAlignedTexture" || type == "WorldAlignedNormal";
}
inline std::string DroppedMaterialTexture(const nlohmann::json& graph, const nlohmann::json& node,
    bool generatedOnly = false) {
    const auto parameters = graph.find("parameters");
    const auto key = node.find("parameter");
    if (parameters == graph.end() || !parameters->is_object() || key == node.end() || !key->is_string()) return {};
    const auto definition = parameters->find(key->get_ref<const std::string&>());
    if (definition == parameters->end() || !definition->is_object() || definition->value("type", "") != std::string_view("Texture2D") ||
        (generatedOnly && !definition->value("editorTextureBinding", false))) return {};
    const auto value = definition->find("default");
    return value != definition->end() && value->is_string() ? value->get<std::string>() : std::string{};
}
inline bool MaterialTextureParameterShared(const nlohmann::json& graph, const nlohmann::json& node,
    std::string_view key) {
    for (const auto& other : graph.at("nodes")) {
        if (&other == &node || !other.is_object()) continue;
        const auto parameter = other.find("parameter");
        if (parameter != other.end() && parameter->is_string() && parameter->get_ref<const std::string&>() == key)
            return true;
    }
    return false;
}
inline bool BindDroppedMaterialTexture(nlohmann::json& graph, nlohmann::json& node, const std::string& reference) {
    if (reference.empty()) return false;
    const auto type = node.value("type", std::string{});
    if (type != "TextureObject" && (!MaterialGraphSampleType(type) || node.contains("a"))) return false;
    if (!graph.contains("parameters")) graph["parameters"] = nlohmann::json::object();
    auto& parameters = graph["parameters"];
    if (!parameters.is_object()) return false;
    auto key = DroppedMaterialTexture(graph, node, true).empty() ? std::string{} : node.at("parameter").get<std::string>();
    if (key.empty() || MaterialTextureParameterShared(graph, node, key)) {
        if (parameters.size() >= 64) return false;
        const auto base = "NodeTexture_" + std::to_string(node.at("id").get<int>());
        key = base;
        for (unsigned suffix = 2; parameters.contains(key); ++suffix) key = base + "_" + std::to_string(suffix);
    }
    parameters[key] = {{"type", "Texture2D"}, {"default", reference}, {"editorTextureBinding", true},
        {"exposeToParameters", false}, {"exposeToInstance", false}, {"accessibleFromScript", false}};
    node["parameter"] = key;
    return true;
}
inline void ClearDroppedMaterialTexture(nlohmann::json& graph, nlohmann::json& node) {
    if (DroppedMaterialTexture(graph, node, true).empty()) return;
    const auto key = node.at("parameter").get<std::string>();
    if (!MaterialTextureParameterShared(graph, node, key)) graph["parameters"].erase(key);
    node.erase("parameter");
}
}

