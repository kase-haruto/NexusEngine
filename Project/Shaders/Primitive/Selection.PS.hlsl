#include "../Common/Bindless.hlsli"
#include "PrimitiveDrawData.hlsli"
#include "../Common/PBR.hlsli"
#include "PrimitiveMaterialSampling.hlsli"

struct SelectionInput {
    float4 position : SV_POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
    float3 worldPosition : TEXCOORD3;
    float4 tangent : TANGENT;
    float2 lightmapUV : TEXCOORD4;
};

float4 main(SelectionInput input) : SV_TARGET {
    if (drawDataPadding >= 0) {
        const MaterialProjection projection = ResolvePrimitiveProjection(input.worldPosition, input.normal);
        const float2 transformedUV = input.uv * uvTransform.xy + uvTransform.zw;
        ApplyPrimitiveAlphaClip(SamplePrimitiveAlbedo(input.color, transformedUV, projection).a);
    }
    return 1;
}
