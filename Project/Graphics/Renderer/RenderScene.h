#pragma once
#include "Graphics/Model/ModelAnimation.h"

// c++
#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include <string>

// engine
#include "Foundation/Math/Matrix4x4.h"
#include "Foundation/Math/DebugDrawLine.h"
#include "Graphics/Shadow/ShadowTypes.h"
#include "Graphics/Material/MaterialAsset.h"
#include "Graphics/Model/PrimitiveShape.h"
#include "Graphics/Fog/FogSettings.h"
#include "Graphics/Lighting/GlobalIlluminationSettings.h"
#include "Graphics/Lighting/BakedLightingData.h"
#include "Graphics/Lighting/DDGISettings.h"
#include "Graphics/Environment/EnvironmentLightingData.h"
#include "Graphics/PostProcess/ScreenEffect.h"
#include "Graphics/Grid/GridSettings.h"

namespace NexusEngine {

	/*-----------------------------------------------------------------------------------------
	 * RenderObjectId
	 * - Renderer入力とPicking結果を対応付ける不透明な識別値
	 * - Entity indexやgenerationなど上位層の識別方式をGraphicsへ公開しない
	 *---------------------------------------------------------------------------------------*/
	struct RenderObjectId {
		uint64_t value = 0;

		[[nodiscard]] constexpr bool IsValid() const noexcept { return value != 0; }
		[[nodiscard]] friend constexpr bool operator==(RenderObjectId, RenderObjectId) noexcept = default;
	};

	/*-----------------------------------------------------------------------------------------
	 * RenderCamera
	 * - 1 frameの描画に必要なCamera Matrixを保持するRenderer入力値
	 * - Camera選択やMatrix計算は担当しない
	 *---------------------------------------------------------------------------------------*/
	struct RenderCamera {
		RenderObjectId sourceObject;       //< Pickingや診断に使う生成元Object
		Matrix4x4 viewMatrix;              //< World空間からView空間への変換
		Matrix4x4 projectionMatrix;        //< View空間からClip空間への変換
		Matrix4x4 viewProjectionMatrix;    //< view * projection
	};

	/*-----------------------------------------------------------------------------------------
	 * PrimitiveRenderItem
	 * - 組み込みPrimitive 1個分のRenderer入力を保持する
	 * - Scene ComponentやGPU Resourceへの参照は保持しない
	 *---------------------------------------------------------------------------------------*/
	struct PrimitiveRenderItem {
		static constexpr uint32_t kAllNodes = UINT32_MAX;
		RenderObjectId sourceObject;                            //< Pickingや診断に使う生成元Object
		Matrix4x4 worldMatrix;                                  //< 抽出時点のWorld変換
		std::array<float, 4> tint { 1.0f, 1.0f, 1.0f, 1.0f }; //< RGBA色倍率
		uint32_t nodeIndex = kAllNodes; //< Model全体または指定Nodeのみを描画する
        bool staticLighting = true; //< falseの物体はベイクから除外し、プローブで受光
        uint64_t lightingId = 0; //< 再ロード後も変わらないベイク照合ID。0はsourceObjectを使用
        bool selected = false; //< 上位層が指定するシルエット強調
        uint32_t meshBegin = 0;
        std::optional<SubmeshKey> selectedSubmesh;
        SubmeshMaterials submeshMaterials;
        std::shared_ptr<const ResolvedSubmeshMaterials> resolvedSubmeshes;
        std::string meshAsset, baseColorTexture; //< 永続Asset参照。Hostが描画前に解決する
        uint32_t nodeBegin = 0, nodeEnd = UINT32_MAX; //< 解決済みモデルのNode範囲
        std::array<float, 4> uvTransform {1, 1, 0, 0}; //< xy:倍率、zw:オフセット
        std::array<float, 4> textureProjection {}; //< x: ワールド単位のタイル寸法 (0 = Mesh UV)、y: ブレンド強度
        std::string materialAsset, materialSlotName;
        bool assetUnlit = false;
        bool assetAlphaBlend = false;
        float assetAlphaCutoff = -1;
        std::array<float, 4> assetProjection {}; //< 共有材質をバインドしたSlotの投影設定
        MaterialTextureMaps assetTextureMaps;
        uint32_t assetTextureMapsSlot = UINT32_MAX;
        uint32_t assetTextureSlot = UINT32_MAX; //< 元の全Slot共通Texture上書きとは別の範囲
        std::shared_ptr<const MaterialGraphProgram> graphProgram;
        MaterialOverride assetSurface; //< 共有材質から解決したSlotの基準値
        MaterialOverride material; //< 描画Instanceの材質値
        MaterialSlotValues namedMaterialOverrides;
        std::map<uint32_t, DynamicMaterialValues> slotMaterialOverrides;
        std::optional<DynamicMaterialValues> dynamicMaterial;
        uint32_t materialBegin = 0; //< Source Slotから統合Slotへのoffset
        PrimitiveShape shape = PrimitiveShape::Asset;
        struct AnimationSample {
            uint32_t index = 0;
            float time = 0;
            bool loop = true;
            uint32_t blendIndex = 0;
            float blendTime = 0;
            bool blendLoop = true;
            float blendWeight = 0;
            std::string asset;
            std::string blendAsset;
            std::vector<AnimationPoseSample> layers;
        };
        std::optional<AnimationSample> animation;
	};

	/*-----------------------------------------------------------------------------------------
	 * RenderScene
	 * - 上位Runtimeから受け取る1 frame分のRenderer入力を所有する
	 * - Scene、Entity、Component Storageの型とLifetimeには依存しない
	 *---------------------------------------------------------------------------------------*/
	struct RenderScene {
        std::optional<float> materialTime; //< Editorのプレビューだけが時間を指定する。
        std::vector<DebugDrawLine> debugLines; //< 所有Sceneから抽出した診断値。Sceneを借用しない
        std::vector<ScreenEffect> screenEffects;
        GridSettings grid;
        std::optional<float> skyIntensity; //< Present only when an enabled SkyRenderer component was extracted.
        AtmosphereSettings atmosphere;
        std::optional<SkyLightSettings> skyLight;
        [[nodiscard]] EnvironmentLightingData GetEnvironmentLighting() const {
            auto settings = environment;
            if(skyLight) {
                settings.enabled = skyLight->enabled;
                settings.intensity = skyLight->intensity;
                if(skyLight->useAtmosphere) {
                    settings.atmosphere = atmosphere;
                    if(!atmosphere.enabled) settings.enabled = false;
                }
            }
            return settings;
        }
		DirectionalLightData directionalLight; //< API非依存Lightingと影の共通入力
		std::array<float, 3> ambientIrradiance {0.03f, 0.03f, 0.03f};
		float fallbackEnvironmentIntensity = .05f; //< Editor・Runtime共通。GI未選択時の未遮蔽環境光倍率
		FogSettings fog;
		BakedLightingSettings bakedLighting; //< 保存済みのライトマップ・プローブ設定
		DDGISettings ddgi; //< 動的な照度フィールド。GPU参照は保持しない
        GlobalIlluminationSettings globalIllumination; //< 拡散RTGIの品質設定
		EnvironmentLightingData environment; //< CPU settings only
		std::optional<RenderCamera> camera;          //< Camera未配置のSceneでは空
		std::vector<PrimitiveRenderItem> primitives; //< 組み込みPrimitive描画項目
        std::optional<Matrix4x4> meshletDebugGameViewProjection; //< 編集中の可視判定専用。描画用の camera とは独立。
	};

} // namespace NexusEngine
