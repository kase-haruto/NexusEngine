#include "../Common/Bindless.hlsli"
#include "PrimitiveDrawData.hlsli"
#include "../Common/PBR.hlsli"
#include "../Common/Fog.hlsli"

#include "PrimitiveMaterialSampling.hlsli"

struct PSInput
{
    float4 position : SV_POSITION;
    float3 worldNormal : NORMAL;
    float2 texcoord : TEXCOORD;
    float4 color : COLOR;
    float3 worldPosition : TEXCOORD3;
    float4 worldTangent : TANGENT;
    float2 lightmapUV : TEXCOORD4;
};

float3 SurfaceNormal(PSInput input, MaterialProjection projection) {
    float3 n = SafeNormalize(input.worldNormal, float3(0, 1, 0));
    if(normalTextureIndex == 0) return n;
    Texture2D<float4> map = NexusGetTexture2D(normalTextureIndex);
    SamplerState sampleState = NexusGetSampler(normalSamplerIndex);
    if (textureProjection.x > 0) {
        const bool objectAligned = textureProjection.z > 0;
        const float3 basisNormal = objectAligned ? ObjectProjectionNormal(n) : n;
        const float3 mapped = BlendProjectedNormals(map.Sample(sampleState, projection.x).xyz,
            map.Sample(sampleState, projection.y).xyz, map.Sample(sampleState, projection.z).xyz,
            basisNormal, projection.weights, pbrParameters.z, uvTransform.xy);
        return objectAligned ? SafeNormalize(mul(mapped, (float3x3)worldInverseTranspose), n) : mapped;
    }
    float3 normalTexel = map.Sample(sampleState, input.texcoord).xyz;
    float3 t, b;
    if(abs(input.worldTangent.w) > 0.5 && dot(input.worldTangent.xyz, input.worldTangent.xyz) > 1e-12) {
        t = SafeNormalize(input.worldTangent.xyz - n * dot(n, input.worldTangent.xyz), float3(1, 0, 0));
        b = cross(n, t) * input.worldTangent.w;
    } else {
        // Tangent-free assets: signed UV derivatives also handle mirrored islands.
        float3 dpdx = ddx(input.worldPosition), dpdy = ddy(input.worldPosition);
        float2 duvdx = ddx(input.texcoord), duvdy = ddy(input.texcoord);
        float det = duvdx.x * duvdy.y - duvdx.y * duvdy.x;
        if(abs(det) < 1e-10) return n;
        t = (dpdx * duvdy.y - dpdy * duvdx.y) / det;
        b = (dpdy * duvdx.x - dpdx * duvdy.x) / det;
        t = SafeNormalize(t - n * dot(n, t), float3(1, 0, 0));
        b = cross(n, t) * (dot(cross(n, t), b) < 0 ? -1 : 1);
    }
    return MaterialNormal(normalTexel, pbrParameters.z, n, t, b);
}

float4 main(PSInput input) : SV_TARGET
{
    // 共通PSで適用し、通常描画とMesh Shaderの全材質Mapを揃える。
    input.texcoord = input.texcoord * uvTransform.xy + uvTransform.zw;
#ifdef NEXUS_GRAPH_PIXEL
    const float2 graphUv = input.texcoord;
    const float3 graphNormal = SafeNormalize(input.worldNormal, float3(0, 1, 0));
    const float3 graphView = SafeNormalize(cameraPosition.xyz - input.worldPosition, graphNormal);
    const float3 graphObjectPosition = world[3].xyz;
    const float3 graphLocalPosition = mul(input.worldPosition - graphObjectPosition,
        transpose((float3x3)worldInverseTranspose));
#define EVAL_GRAPH(id) NexusEvaluateMaterial(id, graphBaseColor, graphPbr.x, graphPbr.y, graphEmissive.rgb, graphUv, graphNormal, graphView, graphEmissive.w, graphParameters.x, graphParameters.y, input.worldPosition, graphLocalPosition, graphObjectPosition, input.color, cameraPosition.xyz, uint4(textureIndex, normalTextureIndex, metallicRoughnessTextureIndex, extraMaps.x), uint4(samplerIndex, normalSamplerIndex, metallicRoughnessSamplerIndex, extraMaps.y), extraMaps.zw)
    const float2 graphOffset = EVAL_GRAPH(4).xy;
    input.texcoord += graphOffset;
#endif
    MaterialProjection projection = ResolvePrimitiveProjection(input.worldPosition, input.worldNormal);
#ifdef NEXUS_GRAPH_PIXEL
    projection.x += graphOffset;
    projection.y += graphOffset;
    projection.z += graphOffset;
#endif
    float4 albedo = SamplePrimitiveAlbedo(input.color, input.texcoord, projection);
#ifdef NEXUS_GRAPH_PIXEL
    const uint graphMask = (uint)graphPbr.w;
    if (graphMask & 1) {
        const float4 color = EVAL_GRAPH(0);
        const Texture2D<float4> map = NexusGetTexture2D(textureIndex);
        const SamplerState state = NexusGetSampler(samplerIndex);
        albedo = input.color * saturate(color) * graphTint;
        if (!(graphMask & 128)) albedo *= SampleMaterial(map, state, input.texcoord, projection);
    }
#endif
#ifdef NEXUS_GRAPH_PIXEL
    if (graphMask & 16) albedo.a *= saturate(EVAL_GRAPH(5).x) * saturate(EVAL_GRAPH(8).x);
#endif
    ApplyPrimitiveAlphaClip(albedo.a);
#ifdef NEXUS_GRAPH_PIXEL
    if (graphPbr.z > 0) return 1;
#endif
    const float3 lightDirection = SafeNormalize(lightDirectionIntensity.xyz, float3(0, 1, 0));
    if (environment.options.z == 12) {
        const int2 tiles = int2(floor(input.texcoord * 8.0));
        const float checker = ((tiles.x + tiles.y) & 1) ? .18 : .82;
        return float4(checker.xxx, albedo.a);
    }
    float visibility = 1.0f;
    if (shadowMaskIndex != 0)
    {
        // Lighting consumes visibility only; it never branches on RT vs Shadow Map.
        Texture2D<float> shadowMask = ResourceDescriptorHeap[shadowMaskIndex];
        visibility = shadowMask.Load(int3(uint2(input.position.xy), 0));
    }
    float4 mr = 1;
    if(metallicRoughnessTextureIndex != 0) {
        Texture2D<float4> map = NexusGetTexture2D(metallicRoughnessTextureIndex);
        SamplerState sampleState = NexusGetSampler(metallicRoughnessSamplerIndex);
        mr = SampleMaterial(map, sampleState, input.texcoord, projection);
    }
    float2 factors = pbrParameters.xy;
#ifdef NEXUS_GRAPH_PIXEL
    if (graphMask & 2) factors.x = EVAL_GRAPH(1).x;
    if (graphMask & 4) factors.y = EVAL_GRAPH(2).x;
#endif
    float2 metallicRoughness = MaterialMetallicRoughness(factors, mr, (uint)pbrParameters.w);
    float3 n = SurfaceNormal(input, projection);
#ifdef NEXUS_GRAPH_PIXEL
    if (graphMask & 32) n = SafeNormalize(EVAL_GRAPH(6).xyz, n);
#endif
    float3 v = SafeNormalize(cameraPosition.xyz - input.worldPosition, n);
    float3 emission = emissiveOcclusion.rgb;
#ifdef NEXUS_GRAPH_PIXEL
    if (graphMask & 8) emission = max(0, EVAL_GRAPH(3).rgb);
#endif
    float ao = 1;
    if(extraMaps.x != 0) {
        Texture2D<float4> map = NexusGetTexture2D(extraMaps.x);
        SamplerState state = NexusGetSampler(extraMaps.y);
        emission *= SampleMaterial(map, state, input.texcoord, projection).rgb;
    }
    if(extraMaps.z != 0) {
        Texture2D<float4> map = NexusGetTexture2D(extraMaps.z);
        SamplerState state = NexusGetSampler(extraMaps.w);
        ao = MaterialOcclusion(SampleMaterial(map, state, input.texcoord, projection)[((uint)pbrParameters.w >> 4) & 3], emissiveOcclusion.w);
    }
#ifdef NEXUS_GRAPH_PIXEL
    if (graphMask & 64) ao *= saturate(EVAL_GRAPH(7).x);
#endif
    // Unlitでも材質チャンネルを調べる際は照明方式に依存しない値を返す。
    if (opticalPadding.x != 0 && environment.options.z >= 5 && environment.options.z <= 10) {
        switch (environment.options.z) {
        case 5: return float4(albedo.rgb, albedo.a);
        case 6: return float4(metallicRoughness.xxx, albedo.a);
        case 7: return float4(metallicRoughness.yyy, albedo.a);
        case 8: return float4(n * .5 + .5, albedo.a);
        case 9: return float4(ao.xxx, albedo.a);
        case 10: return float4(emission, albedo.a);
        }
    }
    if (opticalPadding.x != 0) {
        const float3 unlit = albedo.rgb + emission;
        return float4(clamp(ApplyDistanceFog(unlit, input.worldPosition), 0, 65504), albedo.a);
    }
    SurfaceData surface = MakeSurface(albedo.rgb, metallicRoughness.x, metallicRoughness.y, n, ao, emission);
    // Evaluate derivatives before the per-pixel optical return diverges the quad.
    // N-H varies even on a flat surface under a perspective camera. Filtering
    // only N misses subpixel highlights caused by changes in the view direction.
    float3 halfVector = SafeNormalize(v + lightDirection, n);
    float3 lobeOffset = n - halfVector;
    float directRoughness = FilterDirectSpecularRoughness(surface.roughness, ddx(lobeOffset), ddy(lobeOffset));
    if (opticalPadding.y == 0 && opticalRadianceIndex != 0 && (environment.options.z == 0 || environment.options.z == 2))
    {
        Texture2D<float4> opticalTexture = ResourceDescriptorHeap[opticalRadianceIndex];
        const float4 optical = opticalTexture.Load(int3(uint2(input.position.xy), 0));
        if (optical.a > 0.5) return float4(clamp(environment.options.z == 0 ? ApplyDistanceFog(optical.rgb, input.worldPosition) : optical.rgb, 0, 65504), 1);
    }
    float4 diffuseGI = 0;
    // 材質検査や直接光だけの表示では、8点のプローブ参照を省略する。
    if(environment.options.z == 0 || environment.options.z == 2 || environment.options.z == 11) {
        diffuseGI = EvaluateBakedLighting(surface,v,input.worldPosition,input.lightmapUV,bakedLighting,environment);
        float4 dynamicGI = EvaluateDDGILighting(surface,v,input.worldPosition,ddgi,environment);
        if(dynamicGI.a>.5) diffuseGI=dynamicGI;
    }
    if(diffuseGIIndex != 0) {
        Texture2D<float4> map = ResourceDescriptorHeap[diffuseGIIndex];
        diffuseGI = map.Load(int3(uint2(input.position.xy), 0));
    }
    float3 radiance = EvaluatePBRLighting(surface, v, lightDirection,
        lightColor.rgb * max(lightDirectionIntensity.w, 0), visibility, environment, ambientIrradiance.rgb, diffuseGI, directRoughness);
    if(environment.options.z != 0) return float4(clamp(radiance, 0, 65504), albedo.a);
    // Preserve HDR values above 1 while avoiding half-float overflow in the scene target.
    return float4(clamp(ApplyDistanceFog(radiance, input.worldPosition), 0, 65504), albedo.a);
}
