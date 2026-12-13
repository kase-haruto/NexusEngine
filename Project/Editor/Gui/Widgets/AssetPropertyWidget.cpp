#include "AssetPropertyWidget.h"
#include "Editor/Services/ContentDragPayload.h"
#include "SearchBar.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Graphics/Model/ModelAssetReference.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include <cstring>
#include <algorithm>

namespace NexusEngine {
void AssetPropertyWidget::Configure(std::filesystem::path root, Validate validate, Model model, Preview preview,
                                    std::function<void()> refresh, std::filesystem::path engineContent) {
    catalog_ = std::make_unique<AssetCatalog>(std::move(root));
    std::error_code error;
    engineCatalog_ = std::filesystem::is_directory(engineContent, error) ?
        std::make_unique<AssetCatalog>(std::move(engineContent), true) : nullptr;
    pickingEngineTexture_ = false;
    validate_ = std::move(validate);
    model_ = std::move(model);
    preview_ = std::move(preview);
    refreshPreviews_ = std::move(refresh);
}
void AssetPropertyWidget::ConfigureExternalRefresh(std::function<void()> refresh) {
    externalRefresh_ = std::move(refresh);
}
////////////////////////////
// 選択欄からの編集要求はWorkspaceの遅延オープンに接続する
////////////////////////////
void AssetPropertyWidget::ConfigureInputOpen(std::function<void(const std::filesystem::path&)> open) {
    openInput_ = std::move(open);
}
void AssetPropertyWidget::RefreshPreviews(bool reloadAssets) {
    if (!reloadAssets && externalRefresh_) {
        externalRefresh_();
        if (catalog_) {
            catalog_->Refresh();
        }
        return;
    }
    if (refreshPreviews_) {
        refreshPreviews_();
    }
    if (catalog_) {
        catalog_->Refresh();
    }
}
ImTextureRef AssetPropertyWidget::PreviewImage(const std::string &path, bool texture, int node) {
    return preview_ ? preview_(path, texture, node) : ImTextureRef{};
}
void AssetPropertyWidget::DrawPreview(const std::string &path, bool texture, int node, float size) {
    if (!preview_)
        return;
    auto image = preview_(path, texture, node);
    if (image._TexData || image._TexID != ImTextureID_Invalid)
        ImGui::Image(image, {size, size});
}
UI::ItemResult AssetPropertyWidget::Draw(const UI::ItemOptions &options, PropertyValue &value,
                                         const PropertyDescriptor &property, const LocalizationService &text,
                                         const std::string &mesh, int node) {
    if (!catalog_) {
        ImGui::TextDisabled("%s", text.Text("asset.unavailable").c_str());
        return {};
    }
    bool changed = false;
    ImGui::TextWrapped("%s", std::string(options.label).c_str());
    if(property.kind == PropertyKind::MeshNode) {
        auto* number = std::get_if<int>(&value);
        const auto* asset = model_ ? model_(mesh) : nullptr;
        if(!number || !asset) return {};
        std::string current = *number == -1 ? text.Text("asset.allNodes") :
            (*number >= 0 && static_cast<size_t>(*number) < asset->nodes.size() ? asset->nodes[*number].name : text.Text("asset.missing"));
        if(ImGui::BeginCombo("##node", current.c_str())) {
            if(ImGui::Selectable(text.Text("asset.allNodes").c_str(), *number == -1)) { *number = -1; changed = true; }
            for(size_t index = 0; index < asset->nodes.size(); ++index) if(!asset->nodes[index].meshIndices.empty()) {
                ImGui::PushID(static_cast<int>(index));
                auto label = asset->nodes[index].name + " [" + std::to_string(index) + ']';
                if(ImGui::Selectable(label.c_str(), *number == static_cast<int>(index))) { *number = static_cast<int>(index); changed = true; }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    } else if(auto* path = std::get_if<std::string>(&value)) {
        const bool texture = property.kind == PropertyKind::TextureAsset;
        const bool action = property.kind == PropertyKind::InputActionReference;
        const bool inputAsset = action || property.kind == PropertyKind::InputMappingContextReference;
        const bool prefab = property.kind == PropertyKind::PrefabReference;
        const bool material = property.kind == PropertyKind::MaterialAsset;
        const bool stableAsset = inputAsset || prefab || material;
        const auto extension = prefab ? ".nxprefab" : (action ? ".inputaction" : ".inputcontext");
        const auto icon = prefab ? "asset_prefab" : inputAsset ? (action ? "asset_input_action" : "asset_input_context") : (material ? "asset_material" : (texture ? "asset_texture" : "asset_model"));
        const auto supported = [&](const std::filesystem::path& file) {
            return material ? file.extension() == ".nxmat" || file.extension() == ".nxmatinstance" :
                file.extension() == extension;
        };
        const auto assign = [&](const std::filesystem::path& dropped) {
            if(stableAsset && !supported(dropped)) {
                error_ = text.Text("asset.missing");
                return;
            }
            auto result = stableAsset ? catalog_->StableReference(dropped) : validate_(dropped, texture);
            if (!result && material && engineCatalog_) {
                result = engineCatalog_->StableReference(dropped);
                if (result) {
                    result->insert(0, "engine://");
                }
            }
            if(!result) { error_ = result.error().GetMessageText(); return; }
            changed = *path != *result; *path = std::move(*result); error_.clear();
        };
        auto label = path->empty() ? text.Text(texture ? "asset.default" : "asset.none") :
            (!texture && *path == kStartupModelAssetReference ? text.Text("asset.startup") : *path);
        std::filesystem::path inputPath;
        if(stableAsset && !path->empty()) {
            const auto resolved = material ? ResolveRuntimeAssetReference(catalog_->Root(),
                engineCatalog_ ? engineCatalog_->Root() : std::filesystem::path{}, *path) :
                ResolveAssetReference(catalog_->Root(), *path);
            std::error_code error;
            if (resolved && supported(*resolved) && std::filesystem::is_regular_file(*resolved, error)) {
                inputPath = *resolved;
            }
            label = !inputPath.empty() ? AssetCatalog::Utf8(inputPath.stem()) : text.Text("asset.missing") + ": " + *path;
        }
        const auto acceptDrop = [&] {
        if(ImGui::BeginDragDropTarget()) {
            if(const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
                // Payload長を検証し、外部の任意byte列をC文字列として読まない。
                if(payload->Data && payload->DataSize > 1 && payload->DataSize <= 32768) {
                    const auto* bytes = static_cast<const char*>(payload->Data);
                    if(bytes[payload->DataSize - 1] == '\0' && std::strlen(bytes) == static_cast<size_t>(payload->DataSize - 1))
                        assign(std::filesystem::path(reinterpret_cast<const char8_t*>(bytes)));
                }
            }
            if (const auto *payload = ImGui::AcceptDragDropPayload("NEXUS_CONTENT_ITEMS")) {
                const auto files = ContentDragPayload::Decode(payload->Data, static_cast<size_t>(payload->DataSize));
                if (files && files->size() == 1) {
                    assign(files->front());
                } else {
                    error_ = "Choose exactly one asset for this property.";
                }
            }
            ImGui::EndDragDropTarget();
        }
        };
        // 大きなpreviewを毎Propertyの下へ積まず、割当欄と並ぶ小さなAsset cardにする。
        ImGui::BeginGroup();
        const float thumbnail = ImGui::GetFrameHeight() * 1.8f;
        const auto image = (stableAsset || path->empty()) ? ImTextureRef{} : PreviewImage(*path, texture, texture ? -1 : node);
        if (image._TexData || image._TexID != ImTextureID_Invalid) {
            ImGui::Image(image, {thumbnail, thumbnail});
        } else {
            UI::EditorIcon(icon, thumbnail);
        }
        acceptDrop();
        if (!path->empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::BeginTooltip();
            if(!stableAsset) {
                DrawPreview(*path, texture, texture ? -1 : node, thumbnail * 3);
            }
            ImGui::TextUnformatted(label.c_str());
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::Button((label + "###asset").c_str(),
                      {std::max(1.f, ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() - ImGui::GetStyle().FramePadding.x * 2 - ImGui::GetStyle().ItemInnerSpacing.x), 0});
        acceptDrop();
        if(ImGui::IsItemClicked()) ImGui::OpenPopup("asset-picker");
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", label.c_str());
        }
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        if (UI::IconButton("delete", text.Label("property.reference.clear", "ClearAsset").c_str(), !path->empty())) {
            changed = !path->empty();
            path->clear();
            error_.clear();
        }
        if(inputAsset && !inputPath.empty() && !path->empty() && openInput_) {
            if(UI::IconTextButton("file.open", text.Label("input.openAsset", "OpenInputAsset").c_str())) {
                openInput_(inputPath);
            }
        }
        // 自動サイズのPopupで検索欄と更新ボタンが毎フレーム互いの幅を増やさないようにする。
        const float pickerWidth = std::min(ImGui::GetFontSize() * 24.f, ImGui::GetWindowViewport()->WorkSize.x * .9f);
        ImGui::SetNextWindowSize({pickerWidth, 0.f});
        if(ImGui::BeginPopup("asset-picker")) {
            ImGui::TextUnformatted(text.Text(prefab ? "asset.prefab" : inputAsset ? (action ? "input.createAction" : "input.createContext") : (texture ? "asset.chooseTexture" : "asset.chooseMesh")).c_str());
            if ((texture || material) && engineCatalog_) {
                if (ImGui::RadioButton(text.Text("browser.assets").c_str(), !pickingEngineTexture_)) {
                    pickingEngineTexture_ = false;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton(text.Text("cb.engineContentRoot").c_str(), pickingEngineTexture_)) {
                    pickingEngineTexture_ = true;
                }
            }
            auto& picker = (texture || material) && pickingEngineTexture_ && engineCatalog_ ? *engineCatalog_ : *catalog_;
            if (ImGui::Button(text.Text("asset.up").c_str())) {
                picker.Navigate(picker.Current().parent_path());
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(AssetCatalog::Utf8(picker.Current().filename()).c_str());
            const float refreshWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
            UI::SearchBar("filter", search_, text.Text("search").c_str(),
                          std::max(1.f, ImGui::GetContentRegionAvail().x - refreshWidth));
            ImGui::SameLine();
            if(UI::IconButton("refresh", text.Label("asset.refresh", "AssetPickerRefresh").c_str())) {
                RefreshPreviews();
            }
            ImGui::BeginChild("choices", {0.f, ImGui::GetFontSize() * 17.f});
            std::optional<std::filesystem::path> navigate;
            for(const auto& entry : *picker.Snapshot(picker.Current())) {
                if(!entry.directory && (stableAsset ? !supported(entry.path) :
                    entry.typeKey != (texture ? "asset.texture" : "asset.model"))) {
                    continue;
                }
                if(!search_.empty() && entry.name.find(search_) == std::string::npos) continue;
                UI::EditorIcon(entry.directory ? "folder" : icon);
                ImGui::SameLine();
                if(ImGui::Selectable(entry.name.c_str())) {
                    if(entry.directory) navigate = entry.path;
                    else { assign(entry.path); if(error_.empty()) ImGui::CloseCurrentPopup(); }
                }
            }
            if (navigate) {
                picker.Navigate(*navigate);
            }
            ImGui::EndChild(); ImGui::EndPopup();
        }
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text.Text("property.asset.help").c_str());
        ImGui::PopStyleColor();
        ImGui::EndGroup();
        ImGui::EndGroup();
    }
    if(!error_.empty()) ImGui::TextWrapped("%s", error_.c_str());
    return changed ? UI::ItemResult{UI::ItemStatus::Activated | UI::ItemStatus::Edited | UI::ItemStatus::EditCompleted} : UI::ItemResult{};
}
}
