#pragma once
#include "Foundation/Reflection/ReflectionMarkers.h"
NEXUS_REFLECT_COMPONENT(PrimitiveRenderComponent, "PrimitiveRender", "component.primitive", tint, enabled, nodeIndex, staticLighting, meshAsset, baseColorTexture, material, shape, uvScale, uvOffset, worldTileSize, projectionSharpness, materialAsset, materialSlotName, nodePivotOffset, useModelNodePivot)
NEXUS_COMPONENT_EDITOR(PrimitiveRenderComponent, "Rendering", "componentBrowser.description.renderer", "details.Rendering")

// c++
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include "Graphics/Material/MaterialOverride.h"
#include "Graphics/Model/PrimitiveShape.h"

namespace NexusEngine {

	/*-----------------------------------------------------------------------------------------
	 * PrimitiveRenderComponent
	 * - Entityを組み込みPrimitiveの描画対象にするRuntime設定を保持する
	 * - Mesh、Pipeline、GPU Resourceの所有はRenderer側が担当する
	 *---------------------------------------------------------------------------------------*/
	struct PrimitiveRenderComponent {
		static constexpr uint32_t kAllNodes = UINT32_MAX;
		std::array<float, 4> tint { 1.0f, 1.0f, 1.0f, 1.0f }; //< RGBA色倍率
		bool enabled = true;                                   //< 描画抽出の対象か
		uint32_t nodeIndex = kAllNodes; //< 接続されたModelの描画対象Node。既定ではModel全体
		bool staticLighting = true; //< 静的背景としてベイクに含める。動く物体はfalse
        // Model-space recentering applied before the editable entity transform.
        std::array<float, 3> nodePivotOffset {};
        bool useModelNodePivot = false;
        std::string meshAsset; //< Assetルートからの相対パス。空ならメッシュ未設定で描画しない
        std::string baseColorTexture; //< 空ならモデル付属の材質を使用
        std::array<float, 2> uvScale {1, 1}; //< UVの繰り返し倍率。Transformとは独立
        std::array<float, 2> uvOffset {}; //< 拡大後のUVへ加える移動量
        float worldTileSize = 0; //< 0はMesh UV。正値はワールド投影のテクスチャ1枚分
        float projectionSharpness = 4; //< 軸ブレンドの指数
        std::string materialSlotName; //< 再インポート後も元モデルの材質名を解決する
        std::string materialAsset; //< Slot 0に適用する共有マテリアル参照
        SubmeshMaterials submeshMaterials; //< Entityごとの部分的な材質参照
        MaterialSlotValues materialSlotOverrides; //< 元のSlot名で保存された差分
        MaterialSlotValues animatedMaterialSlots; //< 評価フレームだけの値。保存やPlay変更の取り込みには含めない。
        MaterialOverride material; //< Entity固有の材質設定。共有Assetは変更しない
        PrimitiveShape shape = PrimitiveShape::Asset; //< 組み込み形状はmeshAssetなしで生成。大きさはTransformで指定
        /** 各Slotの最新ハンドルを有効に保つ。空の名前はRendererの共有材質スロットを示す。 */
        uint64_t CreateDynamicMaterial(std::string_view slot = {});
        const DynamicMaterialValues* GetDynamicMaterial(uint64_t token = 0) const;
        bool SetDynamicMaterial(uint64_t token, const DynamicMaterialValues& values);
        bool ReleaseDynamicMaterial(uint64_t token);
        struct RuntimeMaterial {
            uint64_t token;
            std::string asset, mesh, slot;
            PrimitiveShape shape;
            DynamicMaterialValues values;
            std::string target;
        };
        std::optional<RuntimeMaterial> dynamicMaterial;
        std::vector<RuntimeMaterial> dynamicSlots;
	};

} // namespace NexusEngine
