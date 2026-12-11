#ifndef NEXUS_PRIMITIVE_GRAPH_PROJECTION
#define NEXUS_PRIMITIVE_GRAPH_PROJECTION
#include "../Common/PBR.hlsli"

float4 NexusGraphProjectedSample(uint index, uint samplerIndex, float3 position, float3 normal,
    float tileSize, bool normalMap, float4 fallbackValue) {
    if (index == 0) return normalMap ? float4(normal, 0) : fallbackValue;
    Texture2D<float4> map = ResourceDescriptorHeap[NonUniformResourceIndex(index)];
    SamplerState state = SamplerDescriptorHeap[NonUniformResourceIndex(samplerIndex)];
    const MaterialProjection projection = ProjectMaterial(position, normal, float4(1, 1, 0, 0), float2(tileSize, 4));
#ifdef NEXUS_GRAPH_RAY
    const float4 x = map.SampleLevel(state, projection.x, 0);
    const float4 y = map.SampleLevel(state, projection.y, 0);
    const float4 z = map.SampleLevel(state, projection.z, 0);
#else
    const float4 x = map.Sample(state, projection.x);
    const float4 y = map.Sample(state, projection.y);
    const float4 z = map.Sample(state, projection.z);
#endif
    if (normalMap) {
        return float4(BlendProjectedNormals(x.xyz, y.xyz, z.xyz, normal, projection.weights, 1, 1.0.xx), 0);
    }
    return x * projection.weights.x + y * projection.weights.y + z * projection.weights.z;
}
#endif
