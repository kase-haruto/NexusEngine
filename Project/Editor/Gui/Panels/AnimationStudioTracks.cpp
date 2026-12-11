#include "Runtime/Scene/Components/SkeletalAnimationComponent.h"
#include "Runtime/Scene/Components/PrimitiveRenderComponent.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Editor/Gui/Widgets/AssetPropertyWidget.h"
#include "Runtime/Scene/Components/KeyframeAnimationComponent.h"
#include "AnimationStudioView.h"
#include "Editor/Core/EditorSession.h"
#include "Editor/Gui/Icons/EditorIcons.h"
#include "Editor/Gui/Widgets/EditorIconButton.h"
#include "Editor/Gui/Widgets/PropertyWidgets.h"
#include "Editor/Services/ContentBrowserServices.h"
#include "Editor/Runtime/ViewportSession.h"
#include "Editor/Services/LocalizationService.h"
#include "Editor/Services/PropertyEditService.h"
#include "Runtime/Scene/Components/AnimatorComponent.h"
#include "ThirdParty/imgui/imgui.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <set>
#include "Platform/FileSystem/AssetIdentity.h"

namespace NexusEngine {
namespace {
std::vector<float> PropertyNumbers(const PropertyValue& value) {
    return std::visit([](const auto& item) -> std::vector<float> {
        using T = std::decay_t<decltype(item)>;
        if constexpr(std::is_same_v<T, float> || std::is_same_v<T, int> || std::is_same_v<T, bool>) {
            return {static_cast<float>(item)};
        } else if constexpr(std::is_same_v<T, std::array<float, 2>> || std::is_same_v<T, std::array<float, 3>> || std::is_same_v<T, std::array<float, 4>>) {
            return {item.begin(), item.end()};
        } else {
            return {};
        }
    }, value);
}
std::string TrackLabel(const AnimationTrack& track) {
    if (track.materialSlot) {
        return (track.target.empty() ? "" : track.target + "/") + "Material [" +
            (track.materialSlot->empty() ? "Default" : *track.materialSlot) + "]." + track.property;
    }
    if(track.component != "$node") {
        return (track.target.empty() ? "" : track.target + "/") + track.component + "." + track.property;
    }
    std::string path;
    size_t offset = 0;
    while(offset < track.target.size()) {
        const auto colon = track.target.find(':', offset);
        if(colon == std::string::npos) {
            break;
        }
        size_t length = 0;
        try {
            length = std::stoul(track.target.substr(offset, colon-offset));
        } catch(const std::exception&) {
            break;
        }
        if(colon+1+length > track.target.size()) {
            break;
        }
        if(!path.empty()) {
            path += "/";
        }
        path += track.target.substr(colon+1,length);
        offset = colon+length+2;
    }
    return path + "." + track.property;
}
const PropertyDescriptor* FindProperty(const TypeRegistry& types, const AnimationTrack& track) {
    const auto* type = types.Find(track.component);
    if(!type) {
        return nullptr;
    }
    const auto found = std::ranges::find(type->properties, track.property, &PropertyDescriptor::id);
    return found == type->properties.end() ? nullptr : &*found;
}
void InsertKey(AnimationTrack& track, float time, const std::vector<float>& value,
    std::optional<std::string> texture = std::nullopt) {
    const auto found = std::ranges::find_if(track.keys, [time](const auto& key) { return std::abs(key.time - time) < .0001f; });
    if(found != track.keys.end()) {
        found->value = value;
        found->texture = std::move(texture);
    } else {
        track.keys.push_back({time, value, {}, {}, std::move(texture)});
        std::ranges::sort(track.keys, {}, &AnimationKey::time);
    }
}
void InsertSampledKey(AnimationTrack& track, float time) {
    if (track.materialType == "Texture2D") {
        const auto* key = SampleSteppedAnimationKey(track, time);
        if (key) {
            InsertKey(track, time, {}, key->texture);
        }
    } else {
        InsertKey(track, time, SampleAnimationTrack(track, time));
    }
}

std::vector<PublicMaterialValue> MaterialBindings(const Level& level, const std::filesystem::path& fallback,
    const PrimitiveRenderComponent& renderer) {
    if (renderer.materialAsset.empty()) {
        return {};
    }
    auto material = LoadMaterialAsset(level.MaterialContentRoot().empty() ? fallback : level.MaterialContentRoot(),
        level.EngineMaterialContentRoot(), renderer.materialAsset);
    if (!material) {
        return {};
    }
    const auto stored = std::ranges::find(renderer.materialSlotOverrides, renderer.materialSlotName,
        &MaterialSlotValues::value_type::first);
    if (stored != renderer.materialSlotOverrides.end()) {
        for (auto& parameter : material->publicValues) {
            for (const auto& [id, value] : stored->second.graphValues) {
                if (id == parameter.id && value.index() == parameter.value.index()) {
                    parameter.value = value;
                }
            }
        }
    }
    return std::move(material->publicValues);
}

void CaptureMaterialKey(AnimationTrack& track, float time, const DynamicGraphValue& value) {
    if (const auto* texture = std::get_if<std::string>(&value)) {
        InsertKey(track, time, {}, *texture);
    } else {
        std::visit([&](const auto& item) { InsertKey(track, time, PropertyNumbers(PropertyValue(item))); }, value);
    }
}
}

////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawClip(const EditorContext& context, AnimationClipDocument& clip, bool& changed) {
    ImGui::SeparatorText("Animation Clip");
    float minimumDuration = .001f;
    for(const auto& track : clip.tracks) {
        if(!track.keys.empty()) {
            minimumDuration = (std::max)(minimumDuration, track.keys.back().time);
        }
    }
    for(const auto& event : clip.events) {
        minimumDuration = (std::max)(minimumDuration, event.time);
    }
    if(ImGui::DragFloat("長さ（秒）", &clip.duration, .01f, minimumDuration, 100000, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
        changed = true;
        clip.durationExplicit = true;
    }
    changed |= ImGui::Checkbox("ループ", &clip.loop);
    if(EffectiveAnimationClipKind(clip) == AnimationClipKind::Skeletal) {
        UI::PropertyTable table("SkeletonRows");
        if(table.Row("Retarget Profile")) {
            changed |= widgets_.AssetField(context, document_, "Retarget Profile", clip.retargetProfile, ".nxretarget");
        }
        if(table.Row("Source Skeleton")) {
            changed |= widgets_.AssetField(context, document_, "Source Skeleton", clip.skeletonSource, "model");
        }
    }
    if(!clip.source.empty()) {
        const auto source = ResolveAssetReference(document_.root, clip.source);
        const auto label = source ? AssetCatalog::Utf8(source->filename()) : "Missing Asset";
        ImGui::TextWrapped("Source: %s / %s", label.c_str(), clip.clip.c_str());
        ImGui::SetItemTooltip("%s", clip.source.c_str());
        if(ImGui::Button("編集可能なキーへ展開")) {
            document_.Report(document_.MakeEditable());
        }
    }
    if(ImGui::Button("Property Trackを追加")) {
        ImGui::OpenPopup("AddAnimatedProperty");
    }
    if(ImGui::BeginPopup("AddAnimatedProperty")) {
        auto entity = context.session.GetSelectedEntity();
        const auto* level = context.session.GetLevel();
        if (const auto* renderer = entity.IsAlive() ? entity.GetComponent<PrimitiveRenderComponent>() : nullptr;
            renderer && level && clip.kind != AnimationClipKind::Skeletal) {
            if (ImGui::BeginMenu("Material")) {
                for (const auto& parameter : MaterialBindings(*level, document_.root, *renderer)) {
                    if (parameter.resourceKind == GraphResourceKind::Sampler) {
                        continue;
                    }
                    const bool duplicate = std::ranges::any_of(clip.tracks, [&](const auto& track) {
                        return track.target.empty() && track.materialSlot == renderer->materialSlotName && track.property == parameter.id;
                    });
                    if (ImGui::MenuItem((parameter.label + "##" + parameter.id).c_str(), nullptr, false, !duplicate)) {
                        AnimationTrack track;
                        track.component = "PrimitiveRender";
                        track.property = parameter.id;
                        track.materialSlot = renderer->materialSlotName;
                        track.materialType = parameter.type;
                        if (parameter.type == "Boolean" || parameter.type == "Texture2D") {
                            track.interpolation = AnimationInterpolation::Step;
                        }
                        CaptureMaterialKey(track, 0, parameter.value);
                        clip.tracks.push_back(std::move(track));
                        document_.selected = static_cast<int>(clip.tracks.size()) - 1;
                        changed = true;
                    }
                }
                ImGui::EndMenu();
            }
        }
        for(const auto& [id, type] : context.types.Types()) {
            if(!entity.IsAlive() || !type.contains(entity)) {
                continue;
            }
            for(const auto& property : type.properties) {
                if(clip.kind == AnimationClipKind::Keyframe && !property.animatable) {
                    continue;
                }
                const auto value = property.get(entity);
                const auto numbers = value ? PropertyNumbers(*value) : std::vector<float>{};
                if(numbers.empty()) {
                    continue;
                }
                const auto label = id + "." + property.id;
                if(ImGui::Selectable(label.c_str())) {
                    AnimationTrack track;
                    track.component = id;
                    track.property = property.id;
                    if(property.kind == PropertyKind::Bool || property.kind == PropertyKind::Int) {
                        track.interpolation = AnimationInterpolation::Step;
                    }
                    track.keys.push_back({0, numbers, {}, {}});
                    clip.tracks.push_back(std::move(track));
                    document_.selected = static_cast<int>(clip.tracks.size()) - 1;
                    changed = true;
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if(ImGui::Button("イベント追加")) {
        clip.events.push_back({(std::min)(document_.time, clip.duration), "Event", ""});
        changed = true;
    }
    DrawKeys(clip, changed);
    if(!clip.tracks.empty()) {
        document_.selected = std::clamp(document_.selected, 0, static_cast<int>(clip.tracks.size())-1);
        auto& track = clip.tracks[document_.selected];
        ImGui::SeparatorText("Track / Key");
        if(track.component == "$node") {
            ImGui::TextWrapped("ボーン: %s", TrackLabel(track).c_str());
        } else {
            changed |= AnimationStudioWidgets::TextField("対象（空=自身、子は名前/子の名前）", track.target);
            ImGui::TextUnformatted(TrackLabel(track).c_str());
        }
        const char* modes[] = {"Step", "Linear", "CubicSpline"};
        int mode = static_cast<int>(track.interpolation);
        if (track.materialType == "Boolean" || track.materialType == "Texture2D") {
            ImGui::TextDisabled("Step");
        } else if (ImGui::Combo("補間", &mode, modes, 3)) {
            track.interpolation = static_cast<AnimationInterpolation>(mode);
            changed = true;
        }
        if(ImGui::Button("現在時刻へキー追加")) {
            InsertSampledKey(track, std::clamp(document_.time, 0.0f, clip.duration));
            changed = true;
        }
        ImGui::SameLine();
        if(ImGui::Button("選択Entityの現在値を記録")) {
            const auto* property = FindProperty(context.types, track);
            auto entity = context.session.GetSelectedEntity();
            if(entity.IsAlive() && !track.target.empty()) {
                entity = context.session.GetLevel()->Animations().Target(entity, track.target);
            }
            if (track.materialSlot && entity.IsAlive()) {
                const auto* renderer = entity.GetComponent<PrimitiveRenderComponent>();
                if (renderer && renderer->materialSlotName == *track.materialSlot) {
                    const auto definitions = MaterialBindings(*context.session.GetLevel(), document_.root, *renderer);
                    const auto found = std::ranges::find(definitions, track.property, &PublicMaterialValue::id);
                    if (found != definitions.end() && found->type == track.materialType) {
                        CaptureMaterialKey(track, std::clamp(document_.time, 0.f, clip.duration), found->value);
                        changed = true;
                    }
                }
            } else if(property && entity.IsAlive()) {
                auto current = property->get(entity);
                if(current) {
                    InsertKey(track, std::clamp(document_.time, 0.0f, clip.duration), PropertyNumbers(*current));
                    changed = true;
                }
            }
        }
        if(!track.keys.empty()) {
            document_.key = std::clamp(document_.key, 0, static_cast<int>(track.keys.size())-1);
            auto& key = track.keys[document_.key];
            ImGui::Text("Key %d / %zu", document_.key + 1, track.keys.size());
            const float minimum = document_.key == 0 ? 0 : track.keys[document_.key-1].time + .0001f;
            const float maximum = document_.key+1 == static_cast<int>(track.keys.size()) ? clip.duration : track.keys[document_.key+1].time - .0001f;
            changed |= ImGui::DragFloat("キー時刻", &key.time, .01f, minimum, maximum, "%.4f", ImGuiSliderFlags_AlwaysClamp);
            size_t channelBegin = 0, channelEnd = key.value.size();
            if (key.texture && context.assets) {
                PropertyValue value = *key.texture;
                PropertyDescriptor descriptor;
                descriptor.kind = PropertyKind::TextureAsset;
                context.assets->Draw({.label = "Texture"}, value, descriptor, context.text, {}, -1);
                if (const auto& reference = std::get<std::string>(value); reference != *key.texture) {
                    key.texture = reference;
                    changed = true;
                }
            } else if (track.materialType == "Boolean" && !key.value.empty()) {
                bool value = key.value[0] != 0.f;
                if (ImGui::Checkbox("Value", &value)) {
                    key.value[0] = value ? 1.f : 0.f;
                    changed = true;
                }
                channelEnd = 0;
            }
            if(track.component == "$node" && track.property == "weights") {
                ImGui::InputInt("先頭Morph channel", &morphChannelStart_, 4, 16);
                morphChannelStart_ = std::clamp(morphChannelStart_, 0, static_cast<int>(key.value.size()) - 1);
                channelBegin = static_cast<size_t>(morphChannelStart_);
                channelEnd = (std::min)(key.value.size(), channelBegin + 4);
            }
            for(size_t dimension = channelBegin; dimension < channelEnd; ++dimension) {
                ImGui::PushID(static_cast<int>(dimension));
                const char* names[] = {"X / R", "Y / G", "Z / B", "W / A"};
                const auto label = track.property == "weights" ? "Morph " + std::to_string(dimension) : std::string(names[dimension % 4]);
                changed |= ImGui::DragFloat(label.c_str(), &key.value[dimension], .01f);
                if(track.interpolation == AnimationInterpolation::CubicSpline) {
                    key.inTangent.resize(key.value.size());
                    key.outTangent.resize(key.value.size());
                    ImGui::SameLine();
                    changed |= ImGui::DragFloat("In", &key.inTangent[dimension], .01f);
                    ImGui::SameLine();
                    changed |= ImGui::DragFloat("Out", &key.outTangent[dimension], .01f);
                }
                ImGui::PopID();
            }
            if(track.keys.size() > 1 && ImGui::Button("キー削除")) {
                track.keys.erase(track.keys.begin() + document_.key);
                changed = true;
            }
        }
        DrawCurve(track, clip.duration);
        if(ImGui::Button("Track削除")) {
            clip.tracks.erase(clip.tracks.begin() + document_.selected);
            changed = true;
        }
    }
    for(size_t index = 0; index < clip.events.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        auto& event = clip.events[index];
        changed |= ImGui::DragFloat("Event time", &event.time, .01f, 0, clip.duration, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        changed |= AnimationStudioWidgets::TextField("イベント名", event.name);
        changed |= AnimationStudioWidgets::TextField("Payload", event.payload);
        if(ImGui::SmallButton("イベント削除")) {
            clip.events.erase(clip.events.begin() + index);
            changed = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawKeys(AnimationClipDocument& clip, bool& changed) {
    struct Row {
        int track = -1;
        std::string label, group;
    };
    std::map<std::string, std::vector<size_t>> groups;
    for(size_t index = 0; index < clip.tracks.size(); ++index) {
        const auto& track = clip.tracks[index];
        groups[(track.target.empty() ? "自身" : track.target) + " / " + track.component].push_back(index);
    }
    std::vector<Row> rows;
    for(const auto& [name, indices] : groups) {
        rows.push_back({-1, name, name});
        if(!collapsedTracks_.contains(name)) {
            for(size_t index : indices) {
                rows.push_back({static_cast<int>(index), "    " + clip.tracks[index].property, name});
            }
        }
    }
    const float labelWidth = 230, row = 29;
    const float height = std::clamp(row * (static_cast<float>(rows.size()) + 2), 150.0f, 380.0f);
    ImGui::BeginChild("KeyTimeline", {0, height}, ImGuiChildFlags_Borders);
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = (std::max)(100.0f, ImGui::GetContentRegionAvail().x - labelWidth - 12);
    const float duration = (std::max)(clip.duration, .001f);
    auto* draw = ImGui::GetWindowDrawList();
    const auto toTime = [&](float x) {
        return std::clamp((x - origin.x - labelWidth) / width * duration, 0.0f, duration);
    };
    ImGui::TextUnformatted("Component / Property");
    ImGui::SetCursorScreenPos({origin.x + labelWidth, origin.y});
    ImGui::InvisibleButton("ScrubRuler", {width, row});
    if(ImGui::IsItemActive()) {
        document_.time = toTime(ImGui::GetIO().MousePos.x);
        document_.preview = true;
    }
    const float bottom = origin.y + row * (static_cast<float>(rows.size()) + 1);
    for(int tick = 0; tick <= 10; ++tick) {
        const float x = origin.x + labelWidth + width * static_cast<float>(tick) / 10;
        draw->AddLine({x, origin.y}, {x, bottom}, IM_COL32(61, 67, 78, 255));
        char text[32];
        std::snprintf(text, sizeof(text), "%.2f", duration * static_cast<float>(tick) / 10);
        draw->AddText({x + 3, origin.y + 2}, IM_COL32(160, 170, 185, 255), text);
    }
    int deleteTrack = -1, deleteKey = -1;
    for(size_t rowIndex = 0; rowIndex < rows.size(); ++rowIndex) {
        const auto& item = rows[rowIndex];
        const float y = origin.y + row * (static_cast<float>(rowIndex) + 1);
        ImGui::PushID(static_cast<int>(rowIndex));
        ImGui::SetCursorScreenPos({origin.x, y});
        if(item.track < 0) {
            const auto label = std::string(collapsedTracks_.contains(item.group) ? "> " : "v ") + item.label;
            draw->AddRectFilled({origin.x, y}, {origin.x + labelWidth + width, y + row}, IM_COL32(38, 43, 52, 255));
            if(ImGui::Selectable(label.c_str(), false, 0, {labelWidth - 6, row})) {
                if(collapsedTracks_.contains(item.group)) {
                    collapsedTracks_.erase(item.group);
                } else {
                    collapsedTracks_.insert(item.group);
                }
            }
            ImGui::PopID();
            continue;
        }
        auto& track = clip.tracks[static_cast<size_t>(item.track)];
        if(ImGui::Selectable(item.label.c_str(), document_.selected == item.track, 0, {labelWidth - 6, row})) {
            document_.selected = item.track;
        }
        bool overKey = false;
        for(size_t keyIndex = 0; keyIndex < track.keys.size(); ++keyIndex) {
            auto& key = track.keys[keyIndex];
            const float x = origin.x + labelWidth + key.time / duration * width;
            const float cy = y + row / 2;
            const bool selected = document_.selected == item.track && document_.key == static_cast<int>(keyIndex);
            const ImU32 color = selected ? IM_COL32(255, 199, 80, 255) : IM_COL32(120, 190, 240, 255);
            draw->AddQuadFilled({x, cy - 6}, {x + 6, cy}, {x, cy + 6}, {x - 6, cy}, color);
            ImGui::SetCursorScreenPos({x - 7, y + 2});
            ImGui::PushID(static_cast<int>(keyIndex));
            ImGui::InvisibleButton("Key", {14, row - 4});
            overKey |= ImGui::IsItemHovered();
            if(ImGui::IsItemActivated() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                document_.selected = item.track;
                document_.key = static_cast<int>(keyIndex);
                document_.time = key.time;
            }
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                const float low = keyIndex == 0 ? 0 : track.keys[keyIndex - 1].time + .0001f;
                const float high = keyIndex + 1 == track.keys.size() ? duration : track.keys[keyIndex + 1].time - .0001f;
                key.time = std::clamp(key.time + ImGui::GetIO().MouseDelta.x / width * duration, low, high);
                document_.time = key.time;
                document_.preview = true;
                changed = true;
            }
            if(ImGui::BeginPopupContextItem("KeyMenu")) {
                if(ImGui::MenuItem("キーを削除")) {
                    deleteTrack = item.track;
                    deleteKey = static_cast<int>(keyIndex);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        const auto mouse = ImGui::GetIO().MousePos;
        if(!overKey && ImGui::IsWindowHovered() && mouse.x >= origin.x + labelWidth &&
            mouse.x <= origin.x + labelWidth + width && mouse.y >= y && mouse.y < y + row &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const float time = toTime(mouse.x);
            InsertSampledKey(track, time);
            document_.selected = item.track;
            document_.time = time;
            changed = true;
        }
        ImGui::PopID();
    }
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Delete) && document_.selected >= 0 && document_.selected < static_cast<int>(clip.tracks.size())) {
        deleteTrack = document_.selected;
        deleteKey = document_.key;
    }
    if(deleteTrack >= 0 && deleteKey >= 0 && deleteKey < static_cast<int>(clip.tracks[deleteTrack].keys.size())) {
        auto& keys = clip.tracks[deleteTrack].keys;
        keys.erase(keys.begin() + deleteKey);
        if(keys.empty()) {
            // 空trackは既存形式の制約に合わないため、最後のkeyと同時にtrackを除去する。
            clip.tracks.erase(clip.tracks.begin() + deleteTrack);
        }
        document_.key = 0;
        changed = true;
    }
    const float cursor = origin.x + labelWidth + std::clamp(document_.time / duration, 0.0f, 1.0f) * width;
    draw->AddLine({cursor, origin.y}, {cursor, bottom}, IM_COL32(255, 110, 80, 255), 2);
    ImGui::SetCursorScreenPos({origin.x, bottom});
    ImGui::Dummy({labelWidth + width, 2});
    ImGui::EndChild();
    ImGui::TextDisabled("上の目盛り: スクラブ / 行をダブルクリック: キー追加 / Delete: キー削除");
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawCurve(const AnimationTrack& track, float duration) {
    if(track.keys.empty() || track.materialType == "Texture2D") {
        return;
    }
    const ImVec2 size{(std::max)(100.0f, ImGui::GetContentRegionAvail().x), 150};
    const auto origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("Curve", size);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, {origin.x+size.x, origin.y+size.y}, IM_COL32(20,24,31,255));
    float low = 0, high = 1;
    for(const auto& key : track.keys) {
        for(float value : key.value) {
            low = (std::min)(low, value);
            high = (std::max)(high, value);
        }
    }
    const ImU32 colors[] = {IM_COL32(245,105,100,255), IM_COL32(100,220,140,255), IM_COL32(110,170,255,255), IM_COL32(220,210,140,255)};
    const size_t dimensions = track.keys.front().value.size();
    const size_t begin = dimensions > 4 ? static_cast<size_t>(std::clamp(morphChannelStart_, 0, static_cast<int>(dimensions) - 1)) : 0;
    for(size_t dimension = begin; dimension < (std::min)(dimensions, begin + 4); ++dimension) {
        ImVec2 previous;
        for(int sample = 0; sample <= 160; ++sample) {
            const float amount = static_cast<float>(sample) / 160;
            const auto value = SampleAnimationTrack(track, amount * duration);
            const ImVec2 point{origin.x + amount * size.x, origin.y + size.y - 8 - (value[dimension]-low)/(high-low)*(size.y-16)};
            if(sample > 0) {
                draw->AddLine(previous, point, colors[dimension % 4], 1.5f);
            }
            previous = point;
        }
    }
}
////////////////////////////////////////////////////////////////////////////////////////////
void AnimationStudioView::DrawTimeline(const EditorContext& context, TimelineDocument& timeline, bool& changed) {
    ImGui::SeparatorText("Timeline");
    changed |= ImGui::DragFloat("Timeline長さ（秒）", &timeline.duration, .1f, .1f, 100000, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= ImGui::Checkbox("Timeline loop", &timeline.loop);
    if(ImGui::Button("Animation Track追加")) {
        timeline.tracks.push_back({});
        document_.selected = static_cast<int>(timeline.tracks.size())-1;
        changed = true;
    }
    ImGui::SameLine();
    if(ImGui::Button("Activation Track追加")) {
        TimelineTrack track;
        track.type = "Activation";
        track.name = "Activation";
        timeline.tracks.push_back(track);
        changed = true;
    }
    ImGui::SliderFloat("表示倍率", &zoom_, 1, 5, "%.1f");
    ImGui::TextUnformatted("上の目盛りでスクラブ。区間をドラッグで移動、両端をドラッグで長さを変更。");
    ImGui::BeginChild("TimelineCanvas", {0, 240}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const auto origin = ImGui::GetCursorScreenPos();
    const float labelWidth = 170;
    const float width = (std::max)(200.0f, ImGui::GetContentRegionAvail().x-labelWidth-20) * zoom_;
    const float scale = width / (std::max)(timeline.duration, .1f);
    auto* draw = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos({origin.x+labelWidth, origin.y});
    ImGui::InvisibleButton("TimelineRuler", {width, 28});
    if(ImGui::IsItemActive()) {
        document_.time = std::clamp((ImGui::GetIO().MousePos.x-origin.x-labelWidth)/scale, 0.0f, timeline.duration);
        document_.preview = true;
    }
    for(int tick = 0; tick <= 20; ++tick) {
        const float amount = static_cast<float>(tick)/20;
        const float x = origin.x+labelWidth+amount*width;
        draw->AddLine({x,origin.y}, {x,origin.y+28+static_cast<float>(timeline.tracks.size())*42}, IM_COL32(70,75,85,255));
        char label[32];
        std::snprintf(label,sizeof(label),"%.1f",amount*timeline.duration);
        draw->AddText({x+2,origin.y},IM_COL32(170,180,195,255),label);
    }
    for(size_t index = 0; index < timeline.tracks.size(); ++index) {
        auto& track = timeline.tracks[index];
        const float y = origin.y+28+static_cast<float>(index)*42;
        ImGui::PushID(static_cast<int>(index));
        ImGui::SetCursorScreenPos({origin.x,y});
        if(ImGui::Selectable(track.name.c_str(), document_.selected == static_cast<int>(index), 0, {labelWidth-8,36})) {
            document_.selected = static_cast<int>(index);
        }
        for(size_t clipIndex = 0; clipIndex < track.clips.size(); ++clipIndex) {
            auto& clip = track.clips[clipIndex];
            const ImVec2 start{origin.x+labelWidth+clip.start*scale,y+2};
            const float clipWidth = (std::max)(14.0f,clip.duration*scale);
            draw->AddRectFilled(start, {start.x+clipWidth,y+36}, document_.selected == static_cast<int>(index) && document_.key == static_cast<int>(clipIndex) ? IM_COL32(65,133,175,255) : IM_COL32(50,87,112,255), 4);
            draw->AddText({start.x+6,start.y+6},IM_COL32(235,240,245,255),clip.asset.empty() ? "Active" : clip.asset.c_str());
            ImGui::SetCursorScreenPos(start);
            ImGui::PushID(static_cast<int>(clipIndex));
            ImGui::InvisibleButton("TimelineClip",{clipWidth,34});
            if(ImGui::IsItemActivated()) {
                document_.selected = static_cast<int>(index);
                document_.key = static_cast<int>(clipIndex);
            }
            if(ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
                const float delta = ImGui::GetIO().MouseDelta.x/scale;
                const float click = ImGui::GetIO().MouseClickedPos[0].x-start.x;
                if(click < 8) {
                    const float end = clip.start+clip.duration;
                    clip.start = std::clamp(clip.start+delta,0.0f,end-.01f);
                    clip.duration = end-clip.start;
                } else if(click > clipWidth-8) {
                    clip.duration = std::clamp(clip.duration+delta,.01f,(std::max)(.01f,timeline.duration-clip.start));
                } else {
                    clip.start = std::clamp(clip.start+delta,0.0f,(std::max)(0.0f,timeline.duration-clip.duration));
                }
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    const float cursor = origin.x+labelWidth+document_.time*scale;
    draw->AddLine({cursor,origin.y},{cursor,origin.y+28+static_cast<float>(timeline.tracks.size())*42},IM_COL32(255,120,80,255),2);
    ImGui::SetCursorScreenPos({origin.x,origin.y+30+static_cast<float>(timeline.tracks.size())*42});
    ImGui::Dummy({width+labelWidth,1});
    ImGui::EndChild();
    if(timeline.tracks.empty()) {
        return;
    }
    document_.selected = std::clamp(document_.selected,0,static_cast<int>(timeline.tracks.size())-1);
    auto& track = timeline.tracks[document_.selected];
    changed |= AnimationStudioWidgets::TextField("Track名",track.name);
    changed |= AnimationStudioWidgets::TextField("対象（空=自身、子の名前/子の名前）",track.target);
    changed |= ImGui::Checkbox("ミュート",&track.muted);
    if(ImGui::Button("区間追加")) {
        TimelineClip clip;
        clip.start = std::clamp(document_.time,0.0f,(std::max)(0.0f,timeline.duration-1));
        clip.duration = (std::min)(1.0f,timeline.duration);
        track.clips.push_back(clip);
        document_.key = static_cast<int>(track.clips.size())-1;
        changed = true;
    }
    if(!track.clips.empty()) {
        document_.key = std::clamp(document_.key,0,static_cast<int>(track.clips.size())-1);
        auto& clip = track.clips[document_.key];
        if(track.type == "Animation") {
            changed |= widgets_.AssetField(context, document_, "アニメーション",clip.asset,".nxanim");
        }
        changed |= ImGui::DragFloat("開始（秒）",&clip.start,.01f,0,timeline.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("区間長（秒）",&clip.duration,.01f,.01f,timeline.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Clip In（秒）",&clip.clipIn,.01f,0,100000,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("区間の速度",&clip.speed,.01f,0,100,"%.2f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Ease In（秒）",&clip.easeIn,.01f,0,clip.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::DragFloat("Ease Out（秒）",&clip.easeOut,.01f,0,clip.duration,"%.3f",ImGuiSliderFlags_AlwaysClamp);
        changed |= ImGui::Checkbox("区間内ループ",&clip.loop);
        if(ImGui::Button("区間削除")) {
            track.clips.erase(track.clips.begin()+document_.key);
            changed = true;
        }
    }
    if(ImGui::Button("Trackを削除")) {
        timeline.tracks.erase(timeline.tracks.begin()+document_.selected);
        changed = true;
    }
}
} // namespace NexusEngine
