#include "ModelAssetLibrary.h"
#include <charconv>
#include "ModelLoader.h"
#include "Graphics/Renderer/RenderScene.h"
#include "PrimitiveMeshBuilder.h"
#include "Graphics/Resource/WicImageDecoder.h"
#include <fstream>
#include <algorithm>
#include <cctype>
#include <set>
#include <type_traits>
#include "ThirdParty/nlohmann/json.hpp"
#include "Runtime/Animation/AnimationDocument.h"
#include "Runtime/Animation/RetargetProfile.h"
#include "Runtime/Animation/AnimationPoseAssets.h"
#include "Platform/FileSystem/AssetIdentity.h"
#include "Platform/FileSystem/AtomicFile.h"

namespace NexusEngine {
namespace {
Error Invalid(const char *message);
std::filesystem::path Path(const std::string &text);
Result<std::shared_ptr<const AnimationAsset>> AuthoredAnimation(const std::string &reference,
                                                                const AnimationClipDocument &definition) {
    auto authored = BuildAuthoredAnimation(reference, definition);
    if (!authored) {
        return std::unexpected(authored.error());
    }
    return std::make_shared<const AnimationAsset>(std::move(*authored));
}
Error Invalid(const char *message) {
    return Error(ErrorCategory::Resource, 130, message);
}
std::string Utf8(const std::filesystem::path &path) {
    auto text = path.generic_u8string();
    return {reinterpret_cast<const char *>(text.data()), text.size()};
}
std::filesystem::path Path(const std::string &text) {
    return std::filesystem::path(reinterpret_cast<const char8_t *>(text.c_str()));
}
std::string MeshKey(PrimitiveShape shape, const std::string &mesh) {
    return shape == PrimitiveShape::Asset ? mesh : ModelAssetLibrary::PrimitiveReference(shape);
}
} // namespace
ModelAssetLibrary::ModelAssetLibrary(std::filesystem::path root, const ModelAssetData& initial)
    : ModelAssetLibrary(std::make_shared<ModelAssetData>(initial), std::move(root)) {}
ModelAssetLibrary::ModelAssetLibrary(std::shared_ptr<ModelAssetData> initial, std::filesystem::path root,
                                     ReloadStartup reloadStartup, std::filesystem::path engineContent)
    : root_(std::filesystem::weakly_canonical(root)), engineContent_(std::move(engineContent)),
      aggregate_(std::move(initial)),
      reloadStartup_(std::move(reloadStartup)) {
    if (!aggregate_->nodes.empty() || !reloadStartup_) {
        std::promise<ModelResult> initialModel;
        initialModel.set_value(aggregate_);
        sources_->models.emplace(kStartupModelAssetReference, initialModel.get_future().share());
    }
    ranges_[{kStartupModelAssetReference, "", UINT32_MAX, {}, UINT32_MAX, {}}] = {0, static_cast<uint32_t>(aggregate_->nodes.size()), 0, 0,
                                                  static_cast<uint32_t>(aggregate_->animations.size())};
    ranges_.at({kStartupModelAssetReference, "", UINT32_MAX, {}, UINT32_MAX, {}}).nodePaths = SkeletonNodePaths(*aggregate_);
}
ModelAssetLibrary::Request ModelAssetLibrary::Request::FromItem(const PrimitiveRenderItem& item) {
    Request request{item.shape, item.meshAsset, item.baseColorTexture};
    request.materialAsset = item.materialAsset;
    request.submeshMaterials = item.submeshMaterials;
    request.materialSlotName = item.materialSlotName;
    request.textureMaps = item.assetTextureMaps;
    request.textureMapsSlot = item.assetTextureMapsSlot;
    request.baseTextureSlot = item.assetTextureSlot;
    if(item.animation && item.shape == PrimitiveShape::Asset) {
        if(item.animation->layers.empty()) {
            request.animationAsset = item.animation->asset;
            request.blendAnimationAsset = item.animation->blendAsset;
        }
        for(const auto& layer : item.animation->layers) {
            if(!layer.asset.empty()) {
                request.layers.push_back(layer.asset);
            }
        }
        std::ranges::sort(request.layers);
        request.layers.erase(std::unique(request.layers.begin(), request.layers.end()), request.layers.end());
    }
    return request;
}
void ModelAssetLibrary::Range::ResolveAnimation(PrimitiveRenderItem &item) const {
    if (!item.animation) {
        return;
    }
    if (item.shape != PrimitiveShape::Asset) {
        item.animation.reset();
        return;
    }
    auto &sample = *item.animation;
    // Asset参照を実行時indexへ変換する。毎フレームの描画処理ではI/Oを行わない。
    const auto resolve = [&](const std::string &asset, uint32_t &index) {
        if (!asset.empty()) {
            const auto found = animationAssets.find(asset);
            if (found == animationAssets.end()) {
                return false;
            }
            index = found->second;
            return true;
        }
        if (index >= animationCount) {
            return false;
        }
        index += animationBegin;
        return true;
    };
    if (!sample.layers.empty()) {
        for (auto &layer : sample.layers) {
            if (!resolve(layer.asset, layer.index)) {
                item.animation.reset();
                return;
            }
            layer.masked = !layer.maskPaths.empty();
            layer.rootMotionNode = UINT32_MAX;
            if (!layer.rootMotionJoint.empty()) {
                const auto root = std::ranges::find(nodePaths, layer.rootMotionJoint);
                if (root != nodePaths.end() && std::ranges::count(nodePaths, layer.rootMotionJoint) == 1) {
                    layer.rootMotionNode = begin + static_cast<uint32_t>(root - nodePaths.begin());
                }
            }
            layer.maskNodes.clear();
            for (size_t node = 0; node < nodePaths.size(); ++node) {
                if (std::ranges::any_of(layer.maskPaths, [&](const std::string &path) {
                        return nodePaths[node].starts_with(path);
                    })) {
                    layer.maskNodes.push_back(begin + static_cast<uint32_t>(node));
                }
            }
        }
        return;
    }
    if (item.shape != PrimitiveShape::Asset || !resolve(sample.asset, sample.index) ||
        (sample.blendWeight > 0 && !resolve(sample.blendAsset, sample.blendIndex))) {
        item.animation.reset();
    }
}
const std::string& ModelAssetLibrary::EffectiveTexture(const Request& request) const {
    const auto material = materials_.find(request.materialAsset);
    return !request.texture.empty() || material == materials_.end() ? request.texture : material->second.baseColorTexture;
}
std::optional<uint32_t> ModelAssetLibrary::MaterialSlot(PrimitiveShape shape, const std::string& mesh,
    const std::string& name) const {
    if (name.empty()) {
        return 0;
    }
    const auto* model = FindModel(MeshKey(shape, mesh));
    if (!model || std::ranges::count(model->materials, name, &ModelMaterialAssetData::name) != 1) {
        return std::nullopt;
    }
    const auto slot = std::ranges::find(model->materials, name, &ModelMaterialAssetData::name);
    return static_cast<uint32_t>(slot - model->materials.begin());
}
uint32_t ModelAssetLibrary::TextureSlot(const Request& request) const {
    if (!request.texture.empty() || EffectiveTexture(request).empty()) {
        return request.baseTextureSlot;
    }
    return MaterialSlot(request.shape, request.mesh, request.materialSlotName).value_or(UINT32_MAX);
}
const MaterialTextureMaps& ModelAssetLibrary::EffectiveTextureMaps(const Request& request) const {
    const auto material = materials_.find(request.materialAsset);
    return material == materials_.end() ? request.textureMaps : material->second.textureMaps;
}
uint32_t ModelAssetLibrary::TextureMapsSlot(const Request& request) const {
    if (request.materialAsset.empty()) {
        return request.textureMapsSlot;
    }
    const auto& maps = EffectiveTextureMaps(request);
    if (maps.channels != 6 || std::ranges::any_of(maps.references, [](const auto& texture) { return !texture.empty(); })) {
        return MaterialSlot(request.shape, request.mesh, request.materialSlotName).value_or(UINT32_MAX);
    }
    return UINT32_MAX;
}
void ModelAssetLibrary::Retain(std::span<const Request> requests) {
    std::set<RangeKey> active;
    std::set<std::string> textures, materials;
    for (const auto &request : requests) {
        if (!IsValidPrimitiveShape(request.shape)) {
            continue;
        }
        auto mesh = MeshKey(request.shape, request.mesh);
        if (mesh.empty()) {
            continue;
        }
        materials.insert(request.materialAsset);
        for (const auto& [part, reference] : request.submeshMaterials) {
            materials.insert(reference);
            const auto found = materials_.find(reference);
            if (found != materials_.end()) {
                textures.insert(found->second.baseColorTexture);
                const auto& images = found->second.textureMaps.references;
                textures.insert(images.begin(), images.end());
            }
        }
        const auto& texture = EffectiveTexture(request);
        const auto& maps = EffectiveTextureMaps(request);
        active.emplace(mesh, texture, TextureSlot(request), maps, TextureMapsSlot(request), request.submeshMaterials);
        for (const auto& map : maps.references) {
            if (!map.empty()) {
                textures.insert(map);
            }
        }
        if (!texture.empty()) {
            textures.insert(texture);
        }
    }
    if (std::ranges::any_of(ranges_, [&](const auto &entry) {
            return !active.contains(entry.first);
        })) {
        // Rebuild ranges before the caller resolves them; offsets cannot be compacted mid-frame.
        aggregate_ = std::make_shared<ModelAssetData>();
        ranges_.clear();
        ++revision_;
    }
    std::erase_if(materials_, [&](const auto& entry) {
        return !materials.contains(entry.first);
    });
    // Only upload variants are compacted. Immutable sources survive detach/reattach.
    std::erase_if(textures_, [&](const auto &entry) {
        return !textures.contains(entry.first);
    });
    std::erase_if(textureIds_, [&](const auto &entry) {
        return !textures.contains(entry.first);
    });
}
Result<std::string> ModelAssetLibrary::Reference(const std::filesystem::path &path) const {
    const auto encoded = path.u8string();
    const std::string reference(reinterpret_cast<const char *>(encoded.data()), encoded.size());
    if (IsAssetIdentity(reference)) {
        auto resolved = ResolveFileWithinRoot(root_, reference);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        return Utf8(resolved->lexically_relative(root_));
    }
    std::error_code error;
    auto relativeReference = path.is_absolute() ? Utf8(path.lexically_relative(root_)) : reference;
    auto assetPath = ResolveAssetReference(root_, relativeReference);
    if (!assetPath) {
        return std::unexpected(assetPath.error());
    }
    auto resolved = std::filesystem::weakly_canonical(*assetPath, error);
    if (error) {
        return std::unexpected(Invalid("Asset path cannot be resolved."));
    }
    auto relative = resolved.lexically_relative(root_);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." ||
        !std::filesystem::is_regular_file(resolved, error) || error) {
        return std::unexpected(Invalid("Choose a file inside the project Asset folder."));
    }
    return Utf8(relative);
}
Result<std::string> ModelAssetLibrary::TextureReference(const std::filesystem::path& path) const {
    const auto encoded = path.u8string();
    const std::string reference(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    if (!path.is_absolute()) {
        const auto resolved = ResolveRuntimeAssetReference(root_, engineContent_, reference);
        std::error_code error;
        if (resolved && std::filesystem::is_regular_file(*resolved, error)) {
            return reference;
        }
        return std::unexpected(Invalid("Texture asset is unavailable."));
    }
    if (!engineContent_.empty()) {
        std::error_code error;
        const auto root = std::filesystem::weakly_canonical(engineContent_, error);
        if (!error) {
            const auto physical = ResolveFileWithinRoot(root, Utf8(path.lexically_relative(root)));
            if (physical && std::filesystem::is_regular_file(*physical, error)) {
                const auto id = ReadAssetIdentity(root, *physical);
                if (!id.empty()) {
                    return "engine://" + id;
                }
            }
        }
    }
    return Reference(path);
}
bool ModelAssetLibrary::MatchesRequests(std::span<const Request> requests) const {
    std::set<RangeKey> keys;
    for (const auto &request : requests) {
        if (!IsValidPrimitiveShape(request.shape)) {
            return false;
        }
        const auto mesh = MeshKey(request.shape, request.mesh);
        if (!mesh.empty()) {
            if (!request.materialAsset.empty() && !materials_.contains(request.materialAsset)) {
                return false;
            }
            const auto& texture = EffectiveTexture(request);
            if (!request.materialAsset.empty() && !MaterialSlot(request.shape, request.mesh, request.materialSlotName)) {
                return false;
            }
            keys.emplace(mesh, texture, TextureSlot(request), EffectiveTextureMaps(request), TextureMapsSlot(request), request.submeshMaterials);
        }
    }
    for (const auto &request : requests) {
        const auto& texture = EffectiveTexture(request);
        const auto found = ranges_.find({MeshKey(request.shape, request.mesh), texture, TextureSlot(request), EffectiveTextureMaps(request), TextureMapsSlot(request), request.submeshMaterials});
        if (found == ranges_.end()) {
            continue;
        }
        for (const auto &layer : request.layers) {
            if (!found->second.animationAssets.contains(layer)) {
                return false;
            }
        }
        if ((!request.animationAsset.empty() && !found->second.animationAssets.contains(request.animationAsset)) ||
            (!request.blendAnimationAsset.empty() &&
             !found->second.animationAssets.contains(request.blendAnimationAsset))) {
            return false;
        }
    }
    if (keys.size() != ranges_.size()) {
        return false;
    }
    for (const auto &key : keys) {
        if (!ranges_.contains(key)) {
            return false;
        }
    }
    return true;
}
std::string ModelAssetLibrary::PrimitiveReference(PrimitiveShape shape) {
    return ":primitive/" + std::to_string(static_cast<uint32_t>(shape));
}

Result<const ModelAssetData *> ModelAssetLibrary::Model(const std::string &reference) {
    constexpr std::string_view prefix = ":primitive/";
    if (reference.starts_with(prefix)) {
        const auto digits = std::string_view(reference).substr(prefix.size());
        uint32_t value = 0;
        const auto converted = std::from_chars(digits.data(), digits.data() + digits.size(), value);
        const auto shape = static_cast<PrimitiveShape>(value);
        if (converted.ec != std::errc{} || converted.ptr != digits.data() + digits.size() ||
            shape == PrimitiveShape::Asset || !IsValidPrimitiveShape(shape) || reference != PrimitiveReference(shape)) {
            return std::unexpected(Invalid("Invalid built-in mesh reference."));
        }
        // 描画とTriangle Mesh Colliderが同じ単位メッシュを共有する。
        return CachedModel(reference, [shape] { return PrimitiveMeshBuilder::Build(shape); });
    }
    if (reference.empty()) {
        return std::unexpected(Invalid("No mesh is assigned."));
    }
    return CachedModel(reference, [&]() -> Result<ModelAssetData> {
        if (reference == kStartupModelAssetReference && reloadStartup_) {
            return reloadStartup_();
        }
        auto canonical = Reference(Path(reference));
        if (!canonical) {
            return std::unexpected(canonical.error());
        }
        auto extension = Utf8(Path(*canonical).extension());
        std::ranges::transform(extension, extension.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (extension != ".gltf" && extension != ".glb" && extension != ".obj") {
            return std::unexpected(Invalid("Supported meshes: glTF, GLB, OBJ."));
        }
        auto loaded = extension == ".obj" ? ModelLoader{}.LoadObj(root_ / Path(*canonical))
                                          : ModelLoader{}.LoadGltf(root_ / Path(*canonical));
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        if (loaded->nodes.empty() || loaded->meshes.empty()) {
            return std::unexpected(Invalid("Model contains no meshes."));
        }
        // OBJのように材質を持たないSourceにも、Variantを適用できる既定slotを用意する。
        if (loaded->materials.empty()) {
            loaded->materials.emplace_back();
        }
        return std::move(*loaded);
    });
}
void ModelAssetLibrary::SetMaterialDrafts(std::shared_ptr<const MaterialDrafts> drafts) {
    if (!UsesMaterialDrafts(drafts)) {
        // 部分材質とその親のいずれも変わらないなら統合メッシュはそのまま使える。
        const auto lookup = [](const auto& values, const auto& path) -> std::optional<std::string_view> {
            if(values) {
                for(const auto& [file, contents] : *values) {
                    if(SameFilePath(file, path)) {
                        return contents;
                    }
                }
            }
            return std::nullopt;
        };
        const auto changed = [&](const auto& material) {
            return std::ranges::any_of(material.draftSources, [&](const auto& path) {
                return lookup(materialDrafts_, path) != lookup(drafts, path);
            });
        };
        const bool rebuild = std::ranges::any_of(ranges_, [&](const auto& entry) {
            const auto& parts = entry.second.resolvedSubmeshes;
            return parts && std::ranges::any_of(*parts, [&](const auto& part) {
                return changed(part.second);
            });
        });
        if(rebuild) {
            ReloadMaterialSources();
        } else {
            // 同じ部分材質を次のResolveでも再解析しない。継承元を編集した場合のみ失効する。
            std::erase_if(materials_, [&](const auto& entry) {
                return changed(entry.second);
            });
        }
        materialDrafts_ = std::move(drafts);
    }
}
bool ModelAssetLibrary::UsesMaterialDrafts(const std::shared_ptr<const MaterialDrafts>& drafts) const {
    return materialDrafts_ == drafts;
}

bool ModelAssetLibrary::PollMaterialSources() {
    bool changed = false;
    for (auto& [path, previous] : materialSources_) {
        std::error_code error;
        const auto latest = std::filesystem::last_write_time(path, error);
        if (latest != previous) {
            previous = latest;
            changed = true;
        }
    }
    return changed;
}

void ModelAssetLibrary::ReloadMaterialSources() {
    // 読み込みに失敗しても、次回の外部変更を検出できるよう依存の監視は継続する。
    materials_.clear();
    // 部分指定の画像や係数は統合データに含まれるため、同じ参照の再保存でも再構築する。
    if (std::ranges::any_of(ranges_, [](const auto& entry) {
        return entry.second.resolvedSubmeshes != nullptr;
    })) {
        ranges_.clear();
        aggregate_ = std::make_shared<ModelAssetData>();
        ++revision_;
    }
}

void ModelAssetLibrary::InvalidateContent() {
    auto replacement = std::make_shared<SourceCache>();
    {
        std::lock_guard lock(sources_->mutex);
        // 起動時のsynthetic modelはディスク上のAssetではないため保持する。
        if (!reloadStartup_) {
            if (const auto startup = sources_->models.find(kStartupModelAssetReference);
                startup != sources_->models.end()) {
                replacement->models.emplace(startup->first, startup->second);
            }
        }
    }
    // 実行中workerは旧cacheとimmutable modelを所有し、GPU公開は既存世代判定へ通す。
    sources_ = std::move(replacement);
    materials_.clear();
    textures_.clear();
    textureIds_.clear();
    InvalidateAnimations();
}
void ModelAssetLibrary::InvalidateAnimations() {
    animations_.clear();
    animationOverrides_.clear();
    aggregate_ = std::make_shared<ModelAssetData>();
    ranges_.clear();
    ++revision_;
}
Result<void> ModelAssetLibrary::PreviewAnimation(const std::string& reference, const AnimationClipDocument& definition) {
    Result<std::shared_ptr<const AnimationAsset>> asset;
    if(definition.source.empty()) {
        asset = AuthoredAnimation(reference, definition);
    } else {
        asset = Animation(definition.source + "#animation/" + definition.clip);
    }
    if(!asset) {
        return std::unexpected(asset.error());
    }
    // インポート元のsubassetとClipの設定を分け、共有元を変更せずに補正を保持する。
    auto preview = **asset;
    preview.retargetProfile = definition.retargetProfile;
    animationOverrides_[reference] = std::make_shared<const AnimationAsset>(std::move(preview));
    aggregate_ = std::make_shared<ModelAssetData>();
    ranges_.clear();
    ++revision_;
    return {};
}
Result<std::shared_ptr<const AnimationAsset>> ModelAssetLibrary::Animation(const std::string &reference) {
    if (const auto preview = animationOverrides_.find(reference); preview != animationOverrides_.end()) {
        return preview->second;
    }
    if (const auto found = animations_.find(reference); found != animations_.end()) {
        return found->second;
    }
    std::string source;
    std::string clipName;
    std::string retargetReference;
    const auto separator = reference.find("#animation/");
    if (separator != std::string::npos) {
        source = reference.substr(0, separator);
        clipName = reference.substr(separator + 11);
    } else {
        auto path = Reference(Path(reference));
        if (!path) {
            return std::unexpected(path.error());
        }
        if (Path(*path).extension() != ".nxanim") {
            return std::unexpected(Invalid("Animation assets require .nxanim or model#animation/clip references."));
        }
        auto definition = LoadAnimationClipDocument(root_ / Path(*path));
        if (!definition) {
            return std::unexpected(definition.error());
        }
        if (definition->source.empty()) {
            auto built = AuthoredAnimation(reference, *definition);
            if (built && !definition->skeletonSource.empty()) {
                auto sourcePath = Reference(Path(definition->skeletonSource));
                if (!sourcePath) {
                    return std::unexpected(sourcePath.error());
                }
                auto skeleton = CachedModel(":skeleton/" + *sourcePath, [&]() {
                    return ModelLoader{}.LoadGltf(root_ / Path(*sourcePath), false, false);
                });
                if (!skeleton) {
                    return std::unexpected(skeleton.error());
                }
                auto authored = **built;
                auto metadata = AttachSkeletonMetadata(authored, **skeleton);
                if (!metadata) {
                    return std::unexpected(metadata.error());
                }
                built = std::make_shared<const AnimationAsset>(std::move(authored));
            }
            if (built) {
                animations_.emplace(reference, *built);
            }
            return built;
        }
        source = definition->source;
        clipName = definition->clip;
        retargetReference = definition->retargetProfile;
    }
    auto model = Model(source);
    if (!model) {
        // Meshを持たないアニメーション専用glTFも、描画モデルとは別に取り込む。
        model = CachedModel(":animation/" + source, [&]() -> Result<ModelAssetData> {
            auto canonical = Reference(Path(source));
            if (!canonical) {
                return std::unexpected(canonical.error());
            }
            return ModelLoader{}.LoadGltf(root_ / Path(*canonical), false);
        });
        if (!model) {
            return std::unexpected(model.error());
        }
    }
    const AnimationClip *selected = nullptr;
    for (const auto &clip : (*model)->animations) {
        if (clip.name == clipName) {
            if (selected) {
                return std::unexpected(Invalid("Animation clip name is ambiguous; give source clips unique names."));
            }
            selected = &clip;
        }
    }
    if (!selected) {
        return std::unexpected(Invalid("Animation asset clip was not found in its source."));
    }
    auto asset = std::make_shared<AnimationAsset>();
    asset->reference = reference;
    asset->source = source;
    asset->clip = *selected;
    asset->nodePaths = SkeletonNodePaths(**model);
    for (const auto &node : (*model)->nodes) {
        asset->sourceRestPose.push_back(node.localTransform);
    }
    asset->sourceSkins = (*model)->skins;
    asset->skeletonSignature = SkeletonSignature(**model);
    asset->retargetProfile = retargetReference;
    std::shared_ptr<const AnimationAsset> immutable = std::move(asset);
    animations_.emplace(reference, immutable);
    return immutable;
}
Result<ModelAssetLibrary::Range> ModelAssetLibrary::Resolve(const Request &request) {
    // すべての材質依存をWorkerで解決し、描画中はI/Oを行わない。
    const auto prepare = [&](const std::string& reference) -> Result<void> {
        if (reference.empty() || materials_.contains(reference)) {
            return {};
        }
        auto loaded = LoadMaterialAsset(root_, engineContent_, reference, materialDrafts_.get());
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        if (loaded->graphProgram) {
            for (const auto& [path, timestamp] : loaded->graphProgram->externalSources) {
                materialSources_.insert_or_assign(path, timestamp);
            }
        }
        materials_.emplace(reference, std::move(*loaded));
        return {};
    };
    if (auto result = prepare(request.materialAsset); !result) {
        return std::unexpected(result.error());
    }
    if(!request.submeshMaterials.empty() && IsValidPrimitiveShape(request.shape) && !MeshKey(request.shape, request.mesh).empty()) {
        const auto model = Model(MeshKey(request.shape, request.mesh));
        if(!model) {
            return std::unexpected(model.error());
        }
        for(const auto& [part, reference] : request.submeshMaterials) {
            const auto& meshes = (*model)->meshes;
            if(part.first >= meshes.size() || part.second >= meshes[part.first].submeshes.size()) {
                continue;
            }
            if(auto result = prepare(reference); !result) {
                return std::unexpected(result.error());
            }
        }
    }
    const auto& texture = EffectiveTexture(request);
    if (!request.materialAsset.empty() && !request.materialSlotName.empty()) {
        const auto model = Model(MeshKey(request.shape, request.mesh));
        if (!model) {
            return std::unexpected(model.error());
        }
        if (!MaterialSlot(request.shape, request.mesh, request.materialSlotName)) {
            return std::unexpected(Invalid("The imported material slot name is missing or ambiguous."));
        }
    }
    const auto textureSlot = TextureSlot(request);
    if (!IsValidPrimitiveShape(request.shape)) {
        return std::unexpected(Invalid("Invalid primitive shape."));
    }
    const RangeKey key{MeshKey(request.shape, request.mesh), texture, textureSlot,
        EffectiveTextureMaps(request), TextureMapsSlot(request), request.submeshMaterials};
    auto range = ResolveVariant(key);
    if (!range) {
        return range;
    }
    if (request.animationAsset.empty() && request.blendAnimationAsset.empty() && request.layers.empty()) {
        return range;
    }
    if (request.shape != PrimitiveShape::Asset || request.mesh.empty()) {
        return std::unexpected(Invalid("Animation assets require a model."));
    }
    auto target = Model(request.mesh);
    if (!target) {
        return std::unexpected(target.error());
    }

    auto references = request.layers;
    references.push_back(request.animationAsset);
    references.push_back(request.blendAnimationAsset);
    for (const auto &reference : references) {
        if (reference.empty() || range->animationAssets.contains(reference)) {
            continue;
        }
        auto asset = Animation(reference);
        if (!asset) {
            return std::unexpected(asset.error());
        }
        AnimationClip bound = (*asset)->clip;
        if (!(*asset)->retargetProfile.empty()) {
            auto profilePath = Reference(Path((*asset)->retargetProfile));
            if (!profilePath) {
                return std::unexpected(profilePath.error());
            }
            auto profile = LoadRetargetProfile(root_ / Path(*profilePath));
            if (!profile) {
                return std::unexpected(profile.error());
            }
            auto targetReference = Reference(Path(profile->targetModel));
            auto requestedTarget = Reference(Path(request.mesh));
            auto sourceReference = Reference(Path(profile->sourceModel));
            if (!targetReference || !requestedTarget || !sourceReference) {
                return std::unexpected(Invalid("Retarget profile model references do not match the target."));
            }
            if (*targetReference != *requestedTarget) {
                return std::unexpected(Error(ErrorCategory::Resource, kIncompatibleAnimationTarget,
                    "Retarget profile model references do not match the target."));
            }
            auto sourceAsset = **asset;
            if (!sourceAsset.source.empty()) {
                auto actualSource = Reference(Path(sourceAsset.source));
                if (!actualSource || *actualSource != *sourceReference) {
                    return std::unexpected(Invalid("Retarget profile source model does not match the clip."));
                }
            } else {
                // authored $nodeにも明示sourceモデルのrest/bindを補い、推測で補正しない。
                auto sourceModel = Model(*sourceReference);
                if (!sourceModel) {
                    return std::unexpected(sourceModel.error());
                }
                auto metadata = AttachSkeletonMetadata(sourceAsset, **sourceModel);
                if (!metadata) {
                    return std::unexpected(metadata.error());
                }
            }
            auto retargeted = RetargetAnimation(sourceAsset, **target, *profile);
            if (!retargeted) {
                return std::unexpected(retargeted.error());
            }
            bound = std::move(*retargeted);
            for (auto &channel : bound.channels) {
                channel.nodeIndex += range->begin;
            }
        } else {
            auto compatible = BindCompatibleAnimation(**asset, **target);
            if (!compatible) {
                return std::unexpected(compatible.error());
            }
            bound = std::move(*compatible);
            for (auto &channel : bound.channels) {
                channel.nodeIndex += range->begin;
            }
        }
        if (aggregate_.use_count() != 1) {
            aggregate_ = std::make_shared<ModelAssetData>(*aggregate_);
        }
        const auto index = static_cast<uint32_t>(aggregate_->animations.size());
        aggregate_->animations.push_back(std::move(bound));
        range->animationAssets.emplace(reference, index);
        ranges_.at(key) = *range;
        ++revision_;
    }
    return range;
}
Result<const ModelAssetData *> ModelAssetLibrary::CachedModel(const std::string &key, const ReloadStartup &load) {
    std::promise<ModelResult> promise;
    std::shared_future<ModelResult> future;
    bool producer = false;
    {
        std::lock_guard lock(sources_->mutex);
        auto [entry, inserted] = sources_->models.try_emplace(key);
        if (inserted) {
            entry->second = promise.get_future().share();
        }
        future = entry->second;
        producer = inserted;
    }
    if (producer) {
        // No cache lock during file I/O, parsing or a wait on another worker.
        ModelResult result;
        try {
            auto loaded = load();
            if (loaded) {
                result = std::make_shared<ModelAssetData>(std::move(*loaded));
            } else {
                result = std::unexpected(std::move(loaded.error()));
            }
        } catch (const std::exception &exception) {
            result = std::unexpected(Error(ErrorCategory::Resource, 131, exception.what()));
        } catch (...) {
            result = std::unexpected(Invalid("Model loading failed with an unknown exception."));
        }
        const bool success = result.has_value();
        promise.set_value(std::move(result));
        if (!success) {
            // Existing waiters see the failure; a later request can retry.
            std::lock_guard lock(sources_->mutex);
            sources_->models.erase(key);
        }
    }
    const auto &result = future.get();
    if (!result) {
        return std::unexpected(result.error());
    }
    return result->get();
}
const ModelAssetData *ModelAssetLibrary::FindModel(const std::string &reference) const {
    std::shared_future<ModelResult> future;
    {
        std::lock_guard lock(sources_->mutex);
        auto found = sources_->models.find(reference);
        if (found == sources_->models.end()) {
            return nullptr;
        }
        future = found->second;
    }
    if (future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return nullptr;
    }
    const auto &result = future.get();
    return result ? result->get() : nullptr;
}
std::optional<ModelAssetLibrary::Range> ModelAssetLibrary::FindRange(PrimitiveShape shape, const std::string &mesh,
                                                                     const std::string &texture, uint32_t textureSlot) const {
    if (!IsValidPrimitiveShape(shape)) {
        return std::nullopt;
    }
    const auto key = MeshKey(shape, mesh);
    if (key.empty()) {
        return Range{};
    }
    auto found = ranges_.find({key, texture, textureSlot, {}, UINT32_MAX, {}});
    return found == ranges_.end() ? std::nullopt : std::optional{found->second};
}
std::optional<ModelAssetLibrary::Range> ModelAssetLibrary::FindRange(const PrimitiveRenderItem& item) const {
    if (!IsValidPrimitiveShape(item.shape)) {
        return std::nullopt;
    }
    const auto key = MeshKey(item.shape, item.meshAsset);
    if (key.empty()) {
        return Range{};
    }
    const auto found = ranges_.find({key, item.baseColorTexture, item.assetTextureSlot,
        item.assetTextureMaps, item.assetTextureMapsSlot, item.submeshMaterials});
    return found == ranges_.end() ? std::nullopt : std::optional{found->second};
}
bool ModelAssetLibrary::ApplyMaterial(PrimitiveRenderItem& item) const {
    item.slotMaterialOverrides.clear();
    for (const auto& [name, values] : item.namedMaterialOverrides) {
        if (const auto index = MaterialSlot(item.shape, item.meshAsset, name)) {
            auto [slot, inserted] = item.slotMaterialOverrides.try_emplace(*index, values);
            if (!inserted) {
                // 空名とモデルの先頭Slot名が同じ描画Slotを指す場合も、後段の値を優先する。
                MergeMaterialValues(slot->second, values);
            }
        }
    }
    if (item.materialAsset.empty()) {
        return true;
    }
    const auto material = materials_.find(item.materialAsset);
    if (material == materials_.end()) {
        return false;
    }
    const auto slot = MaterialSlot(item.shape, item.meshAsset, item.materialSlotName);
    if (!slot) {
        return false;
    }
    const auto& value = material->second;
    if (item.baseColorTexture.empty()) {
        item.baseColorTexture = value.baseColorTexture;
        item.assetTextureSlot = item.baseColorTexture.empty() ? UINT32_MAX : *slot;
    }
    item.assetTextureMaps = value.textureMaps;
    item.assetTextureMapsSlot = (value.textureMaps.channels != 6 || std::ranges::any_of(value.textureMaps.references,
        [](const auto& texture) { return !texture.empty(); })) ? *slot : UINT32_MAX;
    item.assetSurface = value.surface;
    item.graphProgram = value.graphProgram;
    item.assetSurface.slot = static_cast<int>(*slot);
    item.assetUnlit = value.unlit;
    item.assetAlphaBlend = value.alphaBlend;
    item.assetAlphaCutoff = value.alphaCutoff;
    if (item.textureProjection[0] <= 0) {
        item.assetProjection = {value.worldTileSize, value.projectionSharpness, value.objectAligned ? 1.f : 0.f, 0};
    }
    return true;
}
Result<const std::vector<uint8_t> *> ModelAssetLibrary::Texture(const std::string &reference) {
    if (auto found = textures_.find(reference); found != textures_.end()) {
        return &found->second;
    }
    auto canonical = ResolveRuntimeAssetReference(root_, engineContent_, reference);
    if (!canonical) {
        return std::unexpected(canonical.error());
    }
    std::ifstream input(NativeFilePath(*canonical), std::ios::binary | std::ios::ate);
    auto length = input.tellg();
    if (!input || length <= 0 || length > 128 * 1024 * 1024) {
        return std::unexpected(Invalid("Image is empty or exceeds 128 MiB."));
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    input.seekg(0);
    input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!input) {
        return std::unexpected(Invalid("Cannot read image."));
    }
    auto decoded = WicImageDecoder{}.Decode(bytes);
    if (!decoded) {
        return std::unexpected(decoded.error());
    }
    textureIds_.emplace(reference, NextModelResourceIdentity());
    return &textures_.emplace(reference, std::move(bytes)).first->second;
}
Result<ModelAssetLibrary::Range> ModelAssetLibrary::Resolve(const std::string &mesh, const std::string &texture, uint32_t textureSlot) {
    return ResolveVariant({mesh, texture, textureSlot, {}, UINT32_MAX, {}});
}
Result<ModelAssetLibrary::Range> ModelAssetLibrary::ResolveVariant(const RangeKey& key) {
    const auto& [mesh, texture, textureSlot, maps, mapsSlot, bindings] = key;
    // モデルが未割当ならテクスチャだけを準備する必要はない。
    if (mesh.empty()) {
        return Range{};
    }
    if (auto found = ranges_.find(key); found != ranges_.end()) {
        return found->second;
    }
    auto source = Model(mesh);
    if (!source) {
        return std::unexpected(source.error());
    }
    ModelAssetData addition = **source;
    if (!texture.empty()) {
        auto image = Texture(texture);
        if (!image) {
            return std::unexpected(image.error());
        }
        for (size_t slot = 0; slot < addition.materials.size(); ++slot) {
            if (textureSlot != UINT32_MAX && slot != textureSlot) {
                continue;
            }
            auto& material = addition.materials[slot];
            material.baseColorImageData = **image;
            material.baseColorImageId = textureIds_.at(texture);
        }
    }
    // Base Colorの全Slot上書きと共有マテリアルの追加Mapは異なるSlot規則を持つ。
    constexpr std::array imageFields{&ModelMaterialAssetData::metallicRoughnessImageData,
        &ModelMaterialAssetData::normalImageData, &ModelMaterialAssetData::emissiveImageData,
        &ModelMaterialAssetData::occlusionImageData};
    constexpr std::array idFields{&ModelMaterialAssetData::metallicRoughnessImageId,
        &ModelMaterialAssetData::normalImageId, &ModelMaterialAssetData::emissiveImageId,
        &ModelMaterialAssetData::occlusionImageId};
    for (size_t index = 0; index < maps.references.size(); ++index) {
        if (maps.references[index].empty()) {
            continue;
        }
        const auto image = Texture(maps.references[index]);
        if (!image) {
            return std::unexpected(image.error());
        }
        for (size_t slot = 0; slot < addition.materials.size(); ++slot) {
            if (mapsSlot == UINT32_MAX || slot == mapsSlot) {
                auto& material = addition.materials[slot];
                material.*imageFields[index] = **image;
                material.*idFields[index] = textureIds_.at(maps.references[index]);
            }
        }
    }
    if (maps.channels != 6 || mapsSlot != UINT32_MAX) {
        for (size_t slot = 0; slot < addition.materials.size(); ++slot) {
            if (mapsSlot == UINT32_MAX || slot == mapsSlot) {
                addition.materials[slot].textureChannels = maps.channels;
            }
        }
    }
    // 元Slotを共有する別の範囲や別Entityへ変更が波及しないよう、指定分だけSlotを追加する。
    std::shared_ptr<ResolvedSubmeshMaterials> resolved;
    std::map<std::string, uint32_t> slotsByReference;
    for (const auto& [part, reference] : bindings) {
        const auto [meshIndex, index] = part;
        if (meshIndex >= addition.meshes.size() || index >= addition.meshes[meshIndex].submeshes.size()) {
            // 再インポートで削除された範囲は無視し、他の範囲を描画可能に保つ。
            continue;
        }
        const auto& asset = materials_.at(reference);
        auto& sub = addition.meshes[meshIndex].submeshes[index];
        const auto [slot, inserted] = slotsByReference.emplace(reference, static_cast<uint32_t>(addition.materials.size()));
        sub.materialSlot = slot->second;
        if (!inserted) continue; // Identical assets share a GPU slot within the variant.
        auto& material = addition.materials.emplace_back();
        const auto& surface = asset.surface;
        material.baseColorFactor = surface.baseColor;
        material.metallicFactor = surface.metallic;
        material.roughnessFactor = surface.roughness;
        material.normalScale = surface.normalScale;
        material.emissiveFactor = surface.emissive;
        material.occlusionStrength = surface.occlusionStrength;
        material.textureChannels = asset.textureMaps.channels;
        const auto bind = [&](const std::string& path, auto& data, auto& id) -> Result<void> {
            if (path.empty()) {
                return {};
            }
            auto image = Texture(path);
            if (!image) {
                return std::unexpected(image.error());
            }
            data = **image;
            id = textureIds_.at(path);
            return {};
        };
        if (auto result = bind(asset.baseColorTexture, material.baseColorImageData, material.baseColorImageId); !result) {
            return std::unexpected(result.error());
        }
        for (size_t i = 0; i < imageFields.size(); ++i) {
            if (auto result = bind(asset.textureMaps.references[i], material.*imageFields[i], material.*idFields[i]); !result) {
                return std::unexpected(result.error());
            }
        }
        if (!resolved) {
            resolved = std::make_shared<ResolvedSubmeshMaterials>();
        }
        resolved->emplace(sub.materialSlot, asset);
    }
    const auto nodeOffset = static_cast<uint32_t>(aggregate_->nodes.size());
    const auto meshOffset = static_cast<uint32_t>(aggregate_->meshes.size());
    const auto skinOffset = static_cast<uint32_t>(aggregate_->skins.size());
    const auto materialOffset = static_cast<uint32_t>(aggregate_->materials.size());
    for (auto &node : addition.nodes) {
        if (node.parentIndex != ModelNodeAssetData::kNoParent) {
            node.parentIndex += nodeOffset;
        }
        for (auto &index : node.meshIndices) {
            index += meshOffset;
        }
    }
    for (auto &data : addition.meshes) {
        if (data.skinIndex != MeshAssetData::kNoSkin) {
            data.skinIndex += skinOffset;
        }
        for (auto &part : data.submeshes) {
            part.materialSlot += materialOffset;
        }
    }
    for (auto &skin : addition.skins) {
        for (auto &joint : skin.joints) {
            joint += nodeOffset;
        }
    }
    for (auto &clip : addition.animations) {
        for (auto &channel : clip.channels) {
            channel.nodeIndex += nodeOffset;
        }
    }
    // Only published snapshots require a copy. Reserve every destination before committing
    // so an allocation failure cannot expose a partly appended range.
    if (aggregate_.use_count() != 1) {
        aggregate_ = std::make_shared<ModelAssetData>(*aggregate_);
    }
    auto &next = *aggregate_;
    next.nodes.reserve(next.nodes.size() + addition.nodes.size());
    next.meshes.reserve(next.meshes.size() + addition.meshes.size());
    next.skins.reserve(next.skins.size() + addition.skins.size());
    next.materials.reserve(next.materials.size() + addition.materials.size());
    next.animations.reserve(next.animations.size() + addition.animations.size());
    Range range{nodeOffset, nodeOffset + static_cast<uint32_t>(addition.nodes.size()), materialOffset,
                static_cast<uint32_t>(next.animations.size()), static_cast<uint32_t>(addition.animations.size())};
    range.meshBegin = meshOffset;
    range.resolvedSubmeshes = std::move(resolved);
    range.nodePaths = SkeletonNodePaths(**source);
    ranges_.emplace(key, range);
    const auto append = [](auto &target, auto &values) {
        static_assert(std::is_nothrow_move_constructible_v<typename std::decay_t<decltype(target)>::value_type>);
        target.insert(target.end(), std::make_move_iterator(values.begin()), std::make_move_iterator(values.end()));
    };
    append(next.nodes, addition.nodes);
    append(next.meshes, addition.meshes);
    append(next.skins, addition.skins);
    append(next.materials, addition.materials);
    append(next.animations, addition.animations);
    ++revision_;
    return range;
}
Result<ModelAssetLibrary::Range> ModelAssetLibrary::Resolve(PrimitiveShape shape, const std::string &mesh,
                                                            const std::string &texture, uint32_t textureSlot) {
    if (!IsValidPrimitiveShape(shape)) {
        return std::unexpected(Invalid("Invalid primitive shape."));
    }
    if (shape == PrimitiveShape::Asset) {
        return Resolve(mesh, texture, textureSlot);
    }
    const auto key = MeshKey(shape, mesh);
    return Resolve(key, texture, textureSlot);
}
} // namespace NexusEngine
