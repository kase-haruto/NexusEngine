#include "ShadowConstants.hlsli"
#include "../Common/Bindless.hlsli"
#include "../Common/PBR.hlsli"

void main(DepthVertex input) {
    Texture2D<float4> map = NexusGetTexture2D(alphaTexture);
    SamplerState state = NexusGetSampler(alphaSampler);
    float alpha;
    if (materialProjection.x > 0) {
        const MaterialProjection projection = ProjectMaterial(input.worldPosition, SafeNormalize(input.normal, float3(0, 1, 0)),
            materialUV, materialProjection.xy);
        alpha = map.Sample(state, projection.x).a * projection.weights.x +
            map.Sample(state, projection.y).a * projection.weights.y +
            map.Sample(state, projection.z).a * projection.weights.z;
    } else {
        alpha = map.Sample(state, input.uv * materialUV.xy + materialUV.zw).a;
    }
    clip(alpha * input.alpha * alphaFactor - alphaCutoff);
}
