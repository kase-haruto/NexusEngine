#include "AnimationStudioView.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include <algorithm>
#include <cstring>

namespace NexusEngine {
////////////////////////////////////////////////////////////////////////////////////////////
bool AnimationStudioWidgets::TextField(const char* label, std::string& value, ImGuiInputTextFlags flags) {
    std::array<char, 2048> buffer{};
    std::memcpy(buffer.data(), value.data(), (std::min)(value.size(), buffer.size()-1));
    if(ImGui::InputText(label, buffer.data(), buffer.size(), flags)) {
        value = buffer.data();
        return true;
    }
    return false;
}

////////////////////////////////////////////////////////////////////////////////////////////
bool AnimationStudioWidgets::AssetField(const EditorContext& context, const AnimationStudioDocument& document, const char* label, std::string& value, const char* extension) {
    ImGui::PushID(label);
    bool changed = false;
    const bool isClip = std::string_view(extension) == ".nxanim";
    const auto path = ResolveAssetReference(document.root, value);
    std::error_code failure;
    const bool valid = path && std::filesystem::is_regular_file(*path, failure);
    const auto filename = valid ? AssetCatalog::Utf8(path->filename()) : value.empty() ? "Select asset…" : "Missing Asset";
    const float button = ImGui::GetFrameHeight();
    const float actionWidth = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.x * 2;
    const float available = (std::min)(ImGui::GetContentRegionAvail().x, ImGui::CalcItemWidth());
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const bool showActions = available > button * 5;
    if(ImGui::Button("##Reference", {(std::max)(1.0f, available - (showActions ? 2 * (actionWidth + gap) : 0)), button})) {
        if(isClip) {
            clipSearch_[0] = '\0';
        }
        ImGui::OpenPopup("AssetPicker");
    }
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    const auto icon = std::string_view(extension) == "model" ? "asset_model" :
        std::string_view(extension) == ".curve" ? "asset_curve" : "asset_animation";
    if(max.x - min.x > button) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(min, max, true);
        UI::DrawEditorIcon(icon, {min.x + 3, min.y + 3}, button - 6);
        const auto color = !value.empty() && !valid ? ImGuiCol_TextDisabled : ImGuiCol_Text;
        draw->AddText({min.x + button, min.y + ImGui::GetStyle().FramePadding.y}, ImGui::GetColorU32(color), filename.c_str());
        draw->PopClipRect();
    }
    if(ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s\n%s\n%s", label, valid ? AssetCatalog::Utf8(*path).c_str() : filename.c_str(), value.c_str());
    }
    if(ImGui::BeginDragDropTarget()) {
        if(const auto* payload = ImGui::AcceptDragDropPayload("NEXUS_ASSET_PATH")) {
            const auto dropped = std::filesystem::path(reinterpret_cast<const char8_t*>(payload->Data));
            const auto relative = dropped.lexically_relative(document.root);
            const bool model = std::string_view(extension) == "model" && (dropped.extension() == ".gltf" || dropped.extension() == ".glb");
            if(!relative.empty() && !relative.is_absolute() && *relative.begin() != ".." && (dropped.extension() == extension || model)) {
                const auto text = relative.generic_u8string();
                value.assign(reinterpret_cast<const char*>(text.data()), text.size());
                const auto identity = EnsureAssetIdentity(document.root, dropped);
                if(identity) {
                    value = *identity;
                }
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    const auto reveal = [&] {
        context.browser->revealAsset = *path;
        if(context.browser->showBrowser) {
            context.browser->showBrowser();
        }
    };
    const bool canReveal = valid && context.browser;
    if(ImGui::BeginPopupContextItem("AssetActions")) {
        if(ImGui::MenuItem("Show in Content Browser", nullptr, false, canReveal)) {
            reveal();
        }
        if(ImGui::MenuItem("Clear reference", nullptr, false, !value.empty())) {
            value.clear();
            changed = true;
        }
        ImGui::EndPopup();
    }
    if(showActions) {
        ImGui::SameLine();
        if(UI::IconButton("search", "Show in Content Browser", canReveal)) {
            reveal();
        }
        ImGui::SameLine();
        if(UI::IconButton("edit.delete", "Clear reference", !value.empty())) {
            value.clear();
            changed = true;
        }
    }
    if(ImGui::BeginPopup("AssetPicker")) {
        if(isClip) {
            if(ImGui::IsWindowAppearing()) {
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
            ImGui::InputTextWithHint("##ClipSearch", "Search clips by name or path", clipSearch_.data(), clipSearch_.size());
            // 一覧だけをスクロールさせ、検索欄は常に操作できるようにする。
            ImGui::BeginChild("ClipResults", {ImGui::GetFontSize() * 24, ImGui::GetTextLineHeightWithSpacing() * 10});
        }
        const ImGuiTextFilter filter(isClip ? clipSearch_.data() : "");
        bool hasMatches = false;
        for(const auto& asset : document.Assets(extension)) {
            if(!filter.PassFilter(asset.c_str())) {
                continue;
            }
            hasMatches = true;
            if(ImGui::Selectable(asset.c_str(), valid && *path == document.root / std::filesystem::path(reinterpret_cast<const char8_t*>(asset.c_str())))) {
                value = asset;
                const auto file = document.root / std::filesystem::path(reinterpret_cast<const char8_t*>(asset.c_str()));
                const auto identity = EnsureAssetIdentity(document.root, file);
                if(identity) {
                    value = *identity;
                }
                changed = true;
                if(isClip) {
                    // 子ウィンドウ内の選択を確定し、親のピッカーを閉じる。
                    ImGui::CloseCurrentPopup();
                }
            }
        }
        if(isClip) {
            if(!hasMatches) {
                ImGui::TextDisabled("No matching clips");
            }
            ImGui::EndChild();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}
} // namespace NexusEngine
