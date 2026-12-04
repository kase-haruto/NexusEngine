#pragma once
#include "ModelAssetData.h"
#include <span>
#include "Graphics/Resource/WicImageDecoder.h"
namespace NexusEngine {
/** \brief Bind姿勢の実Geometryを深度付きで縮小描画する。GPUやEditor状態を使用しない */
Result<DecodedImage> CreateModelThumbnail(const ModelAssetData& asset, int node = -1);
struct ModelThumbnailPart {
    const ModelAssetData* asset;
    int node;
    Matrix4x4 transform;
    std::array<float, 4> tint;
};
/** \brief 複数のモデルを共通の画角と深度で縮小描画する。 */
Result<DecodedImage> CreateModelThumbnail(std::span<const ModelThumbnailPart> parts);
/** \brief Aspectを維持し正方形のchecker背景へ縮小する */
DecodedImage CreateImageThumbnail(const DecodedImage& image);
}
