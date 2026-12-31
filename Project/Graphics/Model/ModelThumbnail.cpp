#include "ModelThumbnail.h"
#include "ModelInstance.h"
#include "Graphics/Color/ColorSpace.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>

namespace NexusEngine {
namespace {
constexpr uint32_t size = 160;
constexpr size_t maxTriangles = 400000;
constexpr size_t maxDecodedMaps = 64;
using Pixel = std::array<float, 4>;
using Clock = std::chrono::steady_clock;

DecodedImage Background() {
    DecodedImage image{size, size, std::vector<uint8_t>(size * size * 4)};
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            auto* pixel = image.rgbaPixels.data() + (y * size + x) * 4;
            pixel[0] = pixel[1] = pixel[2] = ((x / 10 + y / 10) % 2) ? 35 : 43;
            pixel[3] = 255;
        }
    }
    return image;
}

bool IsFinite(Vector3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

Vector3 TransformPoint(Vector3 p, const Matrix4x4& m) {
    return {p.x*m.At(0,0)+p.y*m.At(1,0)+p.z*m.At(2,0)+m.At(3,0),
        p.x*m.At(0,1)+p.y*m.At(1,1)+p.z*m.At(2,1)+m.At(3,1),
        p.x*m.At(0,2)+p.y*m.At(1,2)+p.z*m.At(2,2)+m.At(3,2)};
}

// With Nexus's row-vector convention, the inverse transpose transforms the
// imported normal independently of translation and nonuniform object scaling.
Vector3 TransformNormal(Vector3 n, const Matrix4x4& inverse) {
    return {n.x*inverse.At(0,0)+n.y*inverse.At(0,1)+n.z*inverse.At(0,2),
        n.x*inverse.At(1,0)+n.y*inverse.At(1,1)+n.z*inverse.At(1,2),
        n.x*inverse.At(2,0)+n.y*inverse.At(2,1)+n.z*inverse.At(2,2)};
}

Vector3 View(Vector3 p) {
    return {(p.x-p.z)*.707107f, p.y*.866025f-(p.x+p.z)*.353553f, p.y*.5f+(p.x+p.z)*.612372f};
}

float Edge(Vector3 a, Vector3 b, Vector3 p) {
    return (b.x-a.x)*(p.y-a.y)-(b.y-a.y)*(p.x-a.x);
}

float Unit(float value, float fallback = 0.f) {
    return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : fallback;
}

float Wrap(float value, TextureAddressMode mode) {
    if (!std::isfinite(value)) {
        return 0.f;
    }
    if (mode == TextureAddressMode::Clamp) {
        return Unit(value);
    }
    if (mode == TextureAddressMode::Mirror) {
        const float repeat = value - std::floor(value * .5f) * 2.f;
        return repeat > 1.f ? 2.f - repeat : repeat;
    }
    return value - std::floor(value);
}

int Address(int index, int extent, TextureAddressMode mode) {
    if (mode != TextureAddressMode::Repeat) {
        return std::clamp(index, 0, extent - 1);
    }
    return (index % extent + extent) % extent;
}

struct Map {
    const DecodedImage* image = nullptr;
    SamplerDesc sampler{};
};

Pixel Sample(const Map& map, float u, float v, const Pixel& fallback, bool srgb = false) {
    if (!map.image) {
        return fallback;
    }
    const auto& image = *map.image;
    const int width = static_cast<int>(image.width);
    const int height = static_cast<int>(image.height);
    u = Wrap(u, map.sampler.addressU);
    v = Wrap(v, map.sampler.addressV);
    const auto texel = [&](int x, int y) {
        const size_t offset = (static_cast<size_t>(Address(y, height, map.sampler.addressV)) * width +
            Address(x, width, map.sampler.addressU)) * 4;
        Pixel color{};
        for (size_t c = 0; c < color.size(); ++c) {
            const float raw = image.rgbaPixels[offset + c] / 255.f;
            color[c] = srgb && c < 3 ? ColorSpace::SrgbToLinear(raw) : raw;
        }
        return color;
    };
    if (map.sampler.filter == TextureFilter::Nearest) {
        return texel(static_cast<int>(u * width), static_cast<int>(v * height));
    }
    const float x = u * width - .5f;
    const float y = v * height - .5f;
    const int ix = static_cast<int>(std::floor(x));
    const int iy = static_cast<int>(std::floor(y));
    const float tx = x - ix, ty = y - iy;
    const Pixel a = texel(ix, iy), b = texel(ix + 1, iy);
    const Pixel c = texel(ix, iy + 1), d = texel(ix + 1, iy + 1);
    Pixel result{};
    for (size_t channel = 0; channel < 4; ++channel) {
        result[channel] = (a[channel] * (1.f - tx) + b[channel] * tx) * (1.f - ty) +
            (c[channel] * (1.f - tx) + d[channel] * tx) * ty;
    }
    return result;
}

struct ThumbnailMaterial {
    Pixel base{.7f, .75f, .8f, 1.f};
    float metallic = 0.f, roughness = 1.f, normalScale = 1.f, occlusionStrength = 1.f, alphaCutoff = -1.f;
    std::array<float, 3> emissive{};
    uint8_t channels = 6;
    Map baseMap, metallicRoughnessMap, normalMap, emissiveMap, occlusionMap;
};

// Each job owns its decoded data; no renderer or loaded scene state is touched.
// The same embedded image ID is decoded at most once, including failed decoding.
class ThumbnailMaterials {
public:
    explicit ThumbnailMaterials(Clock::time_point deadline) : deadline_(deadline) {
    }

    const ThumbnailMaterial& Get(const ModelMaterialAssetData* source) {
        if (!source) {
            return default_;
        }
        if (auto found = materials_.find(source); found != materials_.end()) {
            return found->second;
        }
        ThumbnailMaterial material;
        material.base = source->baseColorFactor;
        material.metallic = source->metallicFactor;
        material.roughness = source->roughnessFactor;
        material.normalScale = source->normalScale;
        material.occlusionStrength = source->occlusionStrength;
        material.alphaCutoff = source->alphaCutoff;
        material.emissive = source->emissiveFactor;
        material.channels = source->textureChannels;
        material.baseMap = Load(source->baseColorImageId, source->baseColorImageData, source->sampler);
        material.metallicRoughnessMap = Load(source->metallicRoughnessImageId,
            source->metallicRoughnessImageData, source->metallicRoughnessSampler);
        material.normalMap = Load(source->normalImageId, source->normalImageData, source->normalSampler);
        material.emissiveMap = Load(source->emissiveImageId, source->emissiveImageData, source->emissiveSampler);
        material.occlusionMap = Load(source->occlusionImageId, source->occlusionImageData, source->occlusionSampler);
        return materials_.emplace(source, std::move(material)).first->second;
    }

private:
    Map Load(uint64_t id, const std::vector<uint8_t>& bytes, const SamplerDesc& sampler) {
        if (bytes.empty()) {
            return {};
        }
        if (auto found = images_.find(id); found != images_.end()) {
            return {found->second.width ? &found->second : nullptr, sampler};
        }
        if (images_.size() >= maxDecodedMaps || Clock::now() > deadline_) {
            return {};
        }
        auto decoded = WicImageDecoder{}.DecodePreview(bytes);
        auto& entry = images_[id];
        if (!decoded) {
            return {};
        }
        entry = std::move(*decoded);
        return {&entry, sampler};
    }
    Clock::time_point deadline_;
    ThumbnailMaterial default_;
    std::map<uint64_t, DecodedImage> images_;
    std::map<const ModelMaterialAssetData*, ThumbnailMaterial> materials_;
};

struct Corner {
    Vector3 p, n;
    std::array<float, 2> uv{};
    Pixel color{};
};

struct Triangle {
    Corner corners[3];
    const ThumbnailMaterial* material = nullptr;
};

Result<DecodedImage> BudgetExceeded() {
    return std::unexpected(Error(ErrorCategory::Resource, 130, "Model exceeds the content thumbnail budget."));
}

// A small, deterministic studio light: diffuse and roughness-dependent Fresnel
// highlights are a CPU approximation, not the production PBR/IBL renderer.
Pixel Shade(const Triangle& triangle, const Vector3& face, Vector3 tangent, Vector3 bitangent, float a, float b, float c) {
    const auto& material = *triangle.material;
    const auto* q = triangle.corners;
    const float u = a*q[0].uv[0] + b*q[1].uv[0] + c*q[2].uv[0];
    const float v = a*q[0].uv[1] + b*q[1].uv[1] + c*q[2].uv[1];
    auto base = Sample(material.baseMap, u, v, {1.f, 1.f, 1.f, 1.f}, true);
    for (size_t channel = 0; channel < 4; ++channel) {
        const float color = a*q[0].color[channel] + b*q[1].color[channel] + c*q[2].color[channel];
        base[channel] = Unit(base[channel] * material.base[channel] * color);
    }
    if (material.alphaCutoff >= 0.f && base[3] < material.alphaCutoff) {
        return {0, 0, 0, 0};
    }
    // MASK must be rejected before depth writes. Opaque material alpha is ignored.
    Vector3 normal = (q[0].n*a + q[1].n*b + q[2].n*c).Normalized();
    if (!IsFinite(normal) || normal.LengthSquared() < .5f) {
        normal = face;
    }
    if (normal.z > 0.f) {
        normal = normal * -1.f;
    }
    if (material.normalMap.image && tangent.LengthSquared() > .01f && bitangent.LengthSquared() > .01f) {
        tangent = (tangent - normal * Vector3::Dot(normal, tangent)).Normalized();
        const float handedness = Vector3::Dot(Vector3::Cross(normal, tangent), bitangent) < 0.f ? -1.f : 1.f;
        bitangent = Vector3::Cross(normal, tangent) * handedness;
        const auto texel = Sample(material.normalMap, u, v, {.5f, .5f, 1.f, 1.f});
        const float strength = std::isfinite(material.normalScale) ? material.normalScale : 1.f;
        const auto mapped = (tangent*((texel[0]*2.f-1.f)*strength) +
            bitangent*((texel[1]*2.f-1.f)*strength) + normal*(texel[2]*2.f-1.f)).Normalized();
        if (IsFinite(mapped) && mapped.LengthSquared() > .5f) {
            normal = mapped;
        }
    }
    const auto mr = Sample(material.metallicRoughnessMap, u, v, {1.f, 1.f, 1.f, 1.f});
    const float metallic = Unit(material.metallic * mr[material.channels & 3]);
    const float roughness = (std::max)(.08f, Unit(material.roughness * mr[(material.channels >> 2) & 3], 1.f));
    const auto occlusion = Sample(material.occlusionMap, u, v, {1.f, 1.f, 1.f, 1.f});
    const float ao = 1.f - Unit(material.occlusionStrength) * (1.f - occlusion[(material.channels >> 4) & 3]);
    const auto emission = Sample(material.emissiveMap, u, v, {1.f, 1.f, 1.f, 1.f}, true);
    const Vector3 light = Vector3{-.35f, .5f, -.8f}.Normalized();
    const Vector3 view{0.f, 0.f, -1.f};
    const Vector3 half = (light + view).Normalized();
    const float direct = (std::max)(0.f, Vector3::Dot(normal, light));
    const float nh = (std::max)(0.f, Vector3::Dot(normal, half));
    const float fresnel = std::pow(1.f - Unit(Vector3::Dot(normal, view)), 5.f);
    const float specular = std::pow(nh, 2.f + 80.f*(1.f-roughness)*(1.f-roughness)) * (.25f + .65f*(1.f-roughness));
    for (size_t channel = 0; channel < 3; ++channel) {
        const float f0 = .04f*(1.f-metallic) + base[channel]*metallic;
        const float diffuse = base[channel]*(1.f-metallic)*(.39f*ao + .68f*direct);
        const float reflected = (f0 + (1.f-f0)*fresnel) * (.22f*ao + specular);
        const float e = material.emissive[channel] * emission[channel];
        base[channel] = Unit(ColorSpace::LinearToSrgb(diffuse + reflected + (std::isfinite(e) ? e : 0.f)));
    }
    base[3] = 1.f;
    return base;
}
}

DecodedImage CreateImageThumbnail(const DecodedImage& source) {
    auto result = Background();
    if (!source.width || !source.height ||
        source.width > source.rgbaPixels.size() / 4 / source.height) {
        return result;
    }
    const float scale = std::min(static_cast<float>(size)/source.width, static_cast<float>(size)/source.height);
    const auto width = std::max(1U, static_cast<uint32_t>(source.width*scale));
    const auto height = std::max(1U, static_cast<uint32_t>(source.height*scale));
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const auto sx = std::min(source.width-1, static_cast<uint32_t>(x/scale));
            const auto sy = std::min(source.height-1, static_cast<uint32_t>(y/scale));
            const auto* pixel = source.rgbaPixels.data()+(static_cast<size_t>(sy)*source.width+sx)*4;
            auto* target = result.rgbaPixels.data()+((y+(size-height)/2)*size+x+(size-width)/2)*4;
            for (size_t c = 0; c < 3; ++c) {
                target[c]=static_cast<uint8_t>((pixel[c]*pixel[3]+target[c]*(255-pixel[3]))/255);
            }
        }
    }
    return result;
}

Result<DecodedImage> CreateModelThumbnail(const ModelAssetData& asset, int selectedNode) {
    const ModelThumbnailPart part{&asset, selectedNode, Matrix4x4::Identity(), {1, 1, 1, 1}};
    return CreateModelThumbnail(std::span(&part, 1));
}

Result<DecodedImage> CreateModelThumbnail(std::span<const ModelThumbnailPart> parts) {
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    ThumbnailMaterials materials(deadline);
    std::vector<Triangle> triangles;
    Vector3 low{1e30f,1e30f,1e30f}, high{-1e30f,-1e30f,-1e30f};
    size_t processed = 0;
    // Orthographic framing is calculated for the same combined bind-pose geometry,
    // including all enabled prefab parts; normals and UVs follow their actual vertices.
    for (const auto& source : parts) {
        if (!source.asset) {
            continue;
        }
        const auto& asset = *source.asset;
        ModelInstance pose;
        auto initialized = pose.Initialize(asset);
        if (!initialized) {
            return std::unexpected(initialized.error());
        }
        for (size_t node = 0; node < asset.nodes.size(); ++node) {
            if (source.node >= 0 && node != static_cast<size_t>(source.node)) {
                continue;
            }
            const auto world = Multiply(pose.GetNodeWorldTransforms()[node], source.transform);
            const auto inverse = TryInverse(world);
            for (auto meshIndex : asset.nodes[node].meshIndices) {
                if (meshIndex >= asset.meshes.size()) {
                    continue;
                }
                const auto& mesh = asset.meshes[meshIndex];
                if (mesh.vertexStride != sizeof(ModelVertex)) {
                    continue;
                }
                const size_t stride = mesh.indexFormat == IndexFormat::UInt16 ? 2 : 4;
                const size_t vertexCount = mesh.vertexData.size() / mesh.vertexStride;
                const size_t indexCount = mesh.indexData.size() / stride;
                for (const auto& part : mesh.submeshes) {
                    const auto* material = &materials.Get(part.materialSlot < asset.materials.size()
                        ? &asset.materials[part.materialSlot] : nullptr);
                    if (Clock::now() > deadline) {
                        return BudgetExceeded();
                    }
                    if (part.firstIndex > indexCount || part.indexCount > indexCount - part.firstIndex) {
                        continue;
                    }
                    for (size_t first = 0; first + 2 < part.indexCount; first += 3) {
                        if (++processed > maxTriangles || ((processed & 1023) == 0 && Clock::now() > deadline)) {
                            return BudgetExceeded();
                        }
                        Triangle triangle{};
                        triangle.material = material;
                        bool valid = true;
                        for (size_t corner = 0; corner < 3; ++corner) {
                            const size_t index = static_cast<size_t>(part.firstIndex) + first + corner;
                            uint32_t vertex = 0;
                            if (stride == 2) {
                                uint16_t value = 0;
                                std::memcpy(&value, mesh.indexData.data()+index*2, 2);
                                vertex = value;
                            } else {
                                std::memcpy(&vertex, mesh.indexData.data()+index*4, 4);
                            }
                            const int64_t offset = static_cast<int64_t>(vertex) + part.vertexOffset;
                            if (offset < 0 || static_cast<size_t>(offset) >= vertexCount) {
                                valid = false;
                                break;
                            }
                            ModelVertex input;
                            std::memcpy(&input, mesh.vertexData.data()+static_cast<size_t>(offset)*mesh.vertexStride, sizeof(input));
                            Vector3 p{input.position[0], input.position[1], input.position[2]};
                            Vector3 normal{};
                            if (mesh.skinIndex != MeshAssetData::kNoSkin) {
                                if (const auto* palette = pose.GetSkinPalette(mesh.skinIndex)) {
                                    Vector3 skinned{};
                                    for (size_t joint = 0; joint < 4; ++joint) {
                                        const auto id = input.jointIndices[joint];
                                        if (id >= 0.f && id < static_cast<float>(palette->size())) {
                                            skinned = skinned + TransformPoint(p, (*palette)[static_cast<size_t>(id)])*input.jointWeights[joint];
                                        }
                                    }
                                    p = skinned;
                                }
                                // Bind-pose skinned triangles use their geometric normal;
                                // the selected GPU inspection uses the actual vertex shader.
                                p = TransformPoint(p, source.transform);
                            } else {
                                p = TransformPoint(p, world);
                                if (inverse) {
                                    normal = View(TransformNormal({input.normal[0], input.normal[1], input.normal[2]}, *inverse));
                                }
                            }
                            p = View(p);
                            if (!IsFinite(p)) {
                                valid = false;
                                break;
                            }
                            auto& out = triangle.corners[corner];
                            out.p = p;
                            out.n = normal;
                            out.uv = {input.texcoord[0], input.texcoord[1]};
                            for (size_t channel = 0; channel < 4; ++channel) {
                                out.color[channel] = Unit(input.color[channel] * source.tint[channel], 1.f);
                            }
                        }
                        if (valid) {
                            for (const auto& corner : triangle.corners) {
                                const auto& p = corner.p;
                                low = {std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
                                high = {std::max(high.x,p.x),std::max(high.y,p.y),std::max(high.z,p.z)};
                            }
                            triangles.push_back(triangle);
                        }
                    }
                }
            }
        }
    }
    auto image = Background();
    if (triangles.empty()) {
        return image;
    }
    const auto center = low + (high-low)*.5f;
    const float scale = 140/std::max({high.x-low.x,high.y-low.y,1e-6f});
    if (!IsFinite(center) || !std::isfinite(scale) || scale <= 0.f) {
        return BudgetExceeded();
    }
    std::vector<float> depth(size*size, std::numeric_limits<float>::max());
    processed = 0;
    size_t samples = 0;
    for (const auto& triangle : triangles) {
        if ((++processed & 1023) == 0 && Clock::now() > deadline) {
            return BudgetExceeded();
        }
        const auto* q = triangle.corners;
        const auto a = q[1].p-q[0].p, b = q[2].p-q[0].p;
        const auto face = Vector3::Cross(a, b).Normalized();
        const float du1 = q[1].uv[0]-q[0].uv[0], dv1 = q[1].uv[1]-q[0].uv[1];
        const float du2 = q[2].uv[0]-q[0].uv[0], dv2 = q[2].uv[1]-q[0].uv[1];
        const float determinant = du1*dv2-du2*dv1;
        Vector3 tangent{}, bitangent{};
        if (triangle.material->normalMap.image && std::isfinite(determinant) && std::abs(determinant) > 1e-8f) {
            tangent = ((a*dv2-b*dv1)/determinant).Normalized();
            bitangent = ((b*du1-a*du2)/determinant).Normalized();
        }
        Vector3 p[3]{};
        for (size_t i = 0; i < 3; ++i) {
            p[i] = {(q[i].p.x-center.x)*scale+80, 80-(q[i].p.y-center.y)*scale, q[i].p.z};
        }
        const float area = Edge(p[0],p[1],p[2]);
        if (!std::isfinite(area) || std::abs(area) < 1e-8f) {
            continue;
        }
        const int x0 = std::clamp(static_cast<int>(std::floor(std::min({p[0].x,p[1].x,p[2].x}))),0,159);
        const int x1 = std::clamp(static_cast<int>(std::ceil(std::max({p[0].x,p[1].x,p[2].x}))),0,159);
        const int y0 = std::clamp(static_cast<int>(std::floor(std::min({p[0].y,p[1].y,p[2].y}))),0,159);
        const int y1 = std::clamp(static_cast<int>(std::ceil(std::max({p[0].y,p[1].y,p[2].y}))),0,159);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                if ((++samples & 4095) == 0 && Clock::now() > deadline) {
                    return BudgetExceeded();
                }
                Vector3 point{static_cast<float>(x)+.5f,static_cast<float>(y)+.5f,0};
                const float u = Edge(p[1],p[2],point)/area, v = Edge(p[2],p[0],point)/area, w = 1-u-v;
                if (u < 0 || v < 0 || w < 0) {
                    continue;
                }
                const float z = u*p[0].z+v*p[1].z+w*p[2].z;
                const size_t index = static_cast<size_t>(y)*size+x;
                if (z >= depth[index]) {
                    continue;
                }
                const auto color = Shade(triangle, face, tangent, bitangent, u, v, w);
                if (color[3] <= 0.f) {
                    continue;
                }
                depth[index] = z;
                for (size_t channel = 0; channel < 3; ++channel) {
                    image.rgbaPixels[index*4+channel] = static_cast<uint8_t>(color[channel]*255.f+.5f);
                }
            }
        }
    }
    return image;
}
}
