#include "EntityAssetReveal.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Panels/IEditorPanel.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/SelectionService.h"
#include "Graphics/Model/ModelAssetReference.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include <algorithm>
#include <set>

namespace NexusEngine::UI {
namespace {
/** 選択Nodeが描画する原本Meshの範囲。CPU模型が未ロードの場合は使用の断定を避ける。 */
std::set<SubmeshKey> SourceSubmeshes(const ModelAssetData& model, uint32_t nodeIndex) {
    std::set<SubmeshKey> result;
    for (size_t index = 0; index < model.nodes.size(); ++index) {
        if (nodeIndex != PrimitiveRenderComponent::kAllNodes && nodeIndex != index) {
            continue;
        }
        for (const auto mesh : model.nodes[index].meshIndices) {
            if (mesh >= model.meshes.size()) {
                continue;
            }
            for (size_t sub = 0; sub < model.meshes[mesh].submeshes.size(); ++sub) {
                if (model.meshes[mesh].submeshes[sub].indexCount) {
                    result.emplace(mesh, static_cast<uint32_t>(sub));
                }
            }
        }
    }
    return result;
}
}

std::vector<EntityAssetLocation> EntityAssetLocations(const ContentBrowserServices& browser,
    const PrimitiveRenderComponent& render, const ModelAssetData* source) {
    std::filesystem::path project, engine;
    for (const auto& root : browser.roots) {
        if (root.id == "Content") {
            project = root.catalog->Root();
        } else if (root.id == "Engine") {
            engine = root.catalog->Root();
        }
    }
    std::vector<EntityAssetLocation> result;
    const auto add = [&](const char* label, const std::string& reference, std::string slot, bool verified) {
        if (reference.empty()) {
            return;
        }
        EntityAssetLocation location{label, reference, std::move(slot), {}, verified && render.enabled};
        if (reference != kStartupModelAssetReference && !project.empty()) {
            const auto path = ResolveRuntimeAssetReference(project, engine, reference);
            std::error_code error;
            if (path && std::filesystem::is_regular_file(*path, error) && !error) {
                // 不正な型の割当も保存値は読めるが、実モデル/材質として誤ってRevealしない。
                if (const auto owner = browser.RootFor(*path)) {
                    const auto& type = browser.roots[*owner].catalog->Types().Classify(*path, false);
                    if (type.id == (location.labelKey == "cb.revealModel" ? "Model" : "Material")) {
                        location.file = *path;
                    }
                }
            }
        }
        result.push_back(std::move(location));
    };
    const bool asset = render.shape == PrimitiveShape::Asset;
    if (asset) {
        // 生成Primitiveに残った古いmeshAssetは現在の描画元ではない。
        add("cb.revealModel", render.meshAsset, {}, true);
    }
    const auto active = source && asset ? SourceSubmeshes(*source, render.nodeIndex) : std::set<SubmeshKey>{};
    bool primaryUsed = !asset || !source;
    if (source && asset) {
        // RendererのMaterialSlotと同じく、名付きslotは原本内で一意に解決できる時だけ有効。
        std::optional<uint32_t> primarySlot;
        if (render.materialSlotName.empty()) {
            primarySlot = 0;
        } else if (std::ranges::count(source->materials, render.materialSlotName, &ModelMaterialAssetData::name) == 1) {
            primarySlot = static_cast<uint32_t>(std::ranges::find(source->materials, render.materialSlotName,
                &ModelMaterialAssetData::name) - source->materials.begin());
        }
        for (const auto& [mesh, sub] : active) {
            if (std::ranges::any_of(render.submeshMaterials, [&](const auto& entry) {
                return entry.first == SubmeshKey{mesh, sub} && !entry.second.empty();
            })) {
                continue;
            }
            const auto slot = source->meshes[mesh].submeshes[sub].materialSlot;
            if (primarySlot && slot == *primarySlot) {
                primaryUsed = true;
            }
        }
    }
    if (primaryUsed) {
        add("cb.revealMaterial", render.materialAsset, render.materialSlotName, !asset || source);
    }
    for (const auto& [key, reference] : render.submeshMaterials) {
        if ((!asset && key != SubmeshKey{0, 0}) || (asset && source && !active.contains(key))) {
            continue;
        }
        add("cb.revealMaterial", reference, std::to_string(key.first) + " : " + std::to_string(key.second),
            !asset || source);
    }
    return result;
}

bool RequestAssetReveal(ContentBrowserServices& browser, const std::filesystem::path& file) {
    std::error_code error;
    if (file.empty()) {
        return false;
    }
    const auto canonical = std::filesystem::weakly_canonical(file, error);
    if (error || !browser.RootFor(canonical) || !std::filesystem::is_regular_file(canonical, error) || error) {
        return false;
    }
    // Reference()/StableReference()/Select()は呼ばない。参照先のGUIDと主Inspector選択に副作用を出さない。
    browser.revealAsset = canonical;
    if (browser.showBrowser) {
        browser.showBrowser();
    }
    return true;
}

void DrawEntityAssetReveal(const EditorContext& context, const PrimitiveRenderComponent& render) {
    if (!context.browser) {
        return;
    }
    const auto label = context.text.Label("cb.revealEntityAssets", "RevealEntityAssets");
    const float width = std::min(ImGui::GetContentRegionAvail().x, ImGui::CalcTextSize(label.c_str(), nullptr, true).x +
        ImGui::GetStyle().FramePadding.x * 2.f);
    if (ImGui::Button(label.c_str(), {std::max(1.f, width), 0.f})) {
        ImGui::OpenPopup("EntityAssetLocations");
    }
    ImGui::SetItemTooltip("%s", context.text.Text("cb.revealEntityHelp").c_str());
    if (!ImGui::BeginPopup("EntityAssetLocations")) {
        return;
    }
    const auto* source = render.shape == PrimitiveShape::Asset && context.assets && !render.meshAsset.empty()
        ? context.assets->SourceModel(render.meshAsset) : nullptr;
    const auto entries = EntityAssetLocations(*context.browser, render, source);
    if (entries.empty()) {
        ImGui::TextDisabled("%s", context.text.Text("cb.noExternalAssets").c_str());
    }
    for (size_t index = 0; index < entries.size(); ++index) {
        const auto& entry = entries[index];
        ImGui::PushID(static_cast<int>(index));
        auto name = context.text.Text(entry.labelKey) + ": " +
            (entry.file.empty() ? entry.reference : AssetCatalog::Utf8(entry.file.filename()));
        if (!entry.slot.empty()) {
            name += " [" + entry.slot + "]";
        }
        name += "###EntityAssetLocation";
        if (UI::IconMenuItem(entry.labelKey == "cb.revealModel" ? "asset_model" : "asset_material",
                name.c_str(), false, !entry.file.empty())) {
            RequestAssetReveal(*context.browser, entry.file);
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            const auto message = entry.file.empty() ? context.text.Text("cb.revealUnavailable") :
                AssetCatalog::Utf8(entry.file);
            ImGui::SetTooltip("%s%s%s", message.c_str(), entry.verifiedUsage ? "" : "\n",
                entry.verifiedUsage ? "" : context.text.Text("cb.revealUseUnverified").c_str());
        }
        ImGui::PopID();
    }
    ImGui::TextWrapped("%s", context.text.Text("cb.revealEmbedded").c_str());
    ImGui::EndPopup();
}
}
