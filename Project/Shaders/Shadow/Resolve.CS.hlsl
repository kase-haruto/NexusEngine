#include "ShadowMapVisibility.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID)
{
    if (any(thread.xy >= shadowDimensions.xy)) return;
    Texture2D<float> surfaceDepth = ResourceDescriptorHeap[shadowIndices.x];
    Texture2D<float> lightDepth = ResourceDescriptorHeap[shadowIndices.y];
    RWTexture2D<float> mask = ResourceDescriptorHeap[shadowIndices.z];
    const float depth = surfaceDepth.Load(int3(thread.xy, 0));
    mask[thread.xy] = depth < 1.0f ? ResolveShadowMapVisibility(surfaceDepth, lightDepth, thread.xy, depth, false) : 1.0f;
}
