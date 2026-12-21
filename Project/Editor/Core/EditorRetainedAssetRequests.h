#pragma once
#include "Graphics/Model/ModelAssetLibrary.h"
#include "Graphics/Renderer/RenderScene.h"

#include <algorithm>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <ranges>
#include <span>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace NexusEngine {
    struct EditorAssetRequestLess {
        using Request = ModelAssetLibrary::Request;
        using is_transparent = void;
        [[nodiscard]] bool operator()(const Request& a, const Request& b) const noexcept {
            return std::tie(a.shape, a.mesh, a.texture, a.materialAsset, a.materialSlotName, a.animationAsset,
                a.blendAnimationAsset, a.layers, a.textureMaps, a.textureMapsSlot, a.baseTextureSlot, a.submeshMaterials) <
                std::tie(b.shape, b.mesh, b.texture, b.materialAsset, b.materialSlotName, b.animationAsset,
                b.blendAnimationAsset, b.layers, b.textureMaps, b.textureMapsSlot, b.baseTextureSlot, b.submeshMaterials);
        }
        [[nodiscard]] bool operator()(const std::shared_ptr<const Request>& a, const Request& b) const noexcept {
            return (*this)(*a, b);
        }
        [[nodiscard]] bool operator()(const Request& a, const std::shared_ptr<const Request>& b) const noexcept {
            return (*this)(a, *b);
        }
        [[nodiscard]] bool operator()(const std::shared_ptr<const Request>& a, const std::shared_ptr<const Request>& b) const noexcept {
            return (*this)(*a, *b);
        }
    };

    [[nodiscard]] inline bool HasEditorAssetRequest(const ModelAssetLibrary::Request& request) noexcept {
        return request.shape != PrimitiveShape::Asset || !request.mesh.empty();
    }

    inline void NormalizeEditorAssetRequest(ModelAssetLibrary::Request& request) noexcept {
        if (request.shape != PrimitiveShape::Asset) request.mesh.clear();
    }

    inline void CanonicalizeEditorAssetRequests(std::vector<ModelAssetLibrary::Request>& requests) {
        std::erase_if(requests, [](const auto& request) { return !HasEditorAssetRequest(request); });
        for (auto& request : requests) NormalizeEditorAssetRequest(request);
        std::ranges::sort(requests, EditorAssetRequestLess{});
        requests.erase(std::unique(requests.begin(), requests.end()), requests.end());
    }

    // Independent of resolved GPU ranges and publication. An exact canonical dependency may
    // be cold, failed, already resident or pending; the loader remains authoritative in all cases.
    class EditorRetainedAssetRequests final {
    public:
        using Request = ModelAssetLibrary::Request;
        using List = std::vector<Request>;
        using Snapshot = std::shared_ptr<const List>;
        struct Statistics {
            size_t observed = 0, reused = 0, authored = 0, removed = 0, distinct = 0;
            bool membershipChanged = false, bypassed = false;
        };

        [[nodiscard]] Snapshot Observe(std::span<const PrimitiveRenderItem> items) {
            stats_ = {};
            if (std::ranges::any_of(items, [](const auto& item) {
                    return !item.sourceObject.IsValid();
                })) {
                // Reject complex input before accumulating any partial retained work.
                stats_.observed = items.size();
                stats_.bypassed = true;
                Clear();
                return {};
            }
            if (frame_ == (std::numeric_limits<uint64_t>::max)()) Clear();
            ++frame_;
            bool crossedZero = false;
            for (const auto& item : items) {
                ++stats_.observed;
                if (item.shape == PrimitiveShape::Asset && item.meshAsset.empty()) continue;
                auto owner = owners_.find(item.sourceObject.value);
                if (owner != owners_.end() && owner->second.seen == frame_) {
                    stats_.bypassed = true;
                    Clear();
                    return {}; // unsupported duplicate source identity
                }
                if (owner != owners_.end() && !item.animation && ExactStaticInput(*owner->second.request, item)) {
                    owner->second.seen = frame_;
                    ++stats_.reused;
                    continue;
                }
                // レイヤーの順序や再生時刻が変わっても、参照アセットの集合が同じなら所有権を保つ。
                auto request = Request::FromItem(item);
                NormalizeEditorAssetRequest(request);
                if (owner != owners_.end()) {
                    if (item.animation && *owner->second.request == request) {
                        owner->second.seen = frame_;
                        ++stats_.reused;
                        continue;
                    }
                    Release(owner->second.request, crossedZero);
                }
                auto current = counted_.find(request);
                if (current == counted_.end()) {
                    current = counted_.emplace(std::make_shared<const Request>(std::move(request)), size_t{0}).first;
                    crossedZero = true;
                }
                ++current->second;
                owners_.insert_or_assign(item.sourceObject.value, Owner{current->first, frame_});
                ++stats_.authored;
            }
            for (auto current = owners_.begin(); current != owners_.end();) {
                if (current->second.seen == frame_) { ++current; continue; }
                Release(current->second.request, crossedZero);
                current = owners_.erase(current);
                ++stats_.removed;
            }
            if (crossedZero || !snapshot_) {
                List current;
                current.reserve(counted_.size());
                for (const auto& [request, count] : counted_) {
                    if (count) current.push_back(*request);
                }
                if (!snapshot_ || *snapshot_ != current) {
                    snapshot_ = std::make_shared<const List>(std::move(current));
                    stats_.membershipChanged = true;
                }
            }
            stats_.distinct = counted_.size();
            return snapshot_;
        }

        void Clear() noexcept {
            owners_.clear();
            counted_.clear();
            snapshot_.reset();
            frame_ = 0;
        }

        [[nodiscard]] const Statistics& GetStatistics() const noexcept { return stats_; }

    private:
        using Key = std::shared_ptr<const Request>;
        struct Owner { Key request; uint64_t seen; };
        [[nodiscard]] static bool ExactStaticInput(const Request& key, const PrimitiveRenderItem& item) {
            // サンプルが消えた場合は、旧Clipへの依存を解放するため再構築へ進む。
            return key.animationAsset.empty() && key.blendAnimationAsset.empty() && key.layers.empty() &&
                key.shape == item.shape &&
                (item.shape != PrimitiveShape::Asset || key.mesh == item.meshAsset) &&
                key.texture == item.baseColorTexture && key.baseTextureSlot == item.assetTextureSlot &&
                key.materialAsset == item.materialAsset && key.materialSlotName == item.materialSlotName &&
                key.textureMaps == item.assetTextureMaps && key.textureMapsSlot == item.assetTextureMapsSlot &&
                key.submeshMaterials == item.submeshMaterials;
        }
        void Release(const Key& key, bool& crossedZero) {
            auto found = counted_.find(key);
            if (--found->second == 0) {
                counted_.erase(found);
                crossedZero = true;
            }
        }

        std::unordered_map<uint64_t, Owner> owners_;
        std::map<Key, size_t, EditorAssetRequestLess> counted_;
        Snapshot snapshot_;
        uint64_t frame_ = 0;
        Statistics stats_;
    };

    class EditorAssetRequestUnion final {
    public:
        using List = EditorRetainedAssetRequests::List;
        using Snapshot = EditorRetainedAssetRequests::Snapshot;
        [[nodiscard]] const List& Observe(Snapshot required, List preview) {
            CanonicalizeEditorAssetRequests(preview);
            // Pointer equality is lifetime/ownership of an immutable list; its producer has
            // already compared typed exact values, and preview is independently exact every frame.
            if (required_ == required && preview_ == preview) return combined_;
            required_ = std::move(required);
            preview_ = std::move(preview);
            combined_.clear();
            combined_.reserve(required_->size() + preview_.size());
            std::ranges::set_union(*required_, preview_, std::back_inserter(combined_), EditorAssetRequestLess{});
            return combined_;
        }

        void Clear() noexcept { required_.reset(); preview_.clear(); combined_.clear(); }
    private:
        Snapshot required_;
        List preview_, combined_;
    };
}
