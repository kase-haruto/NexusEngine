#include "../Shadow/ShadowMapVisibility.hlsli"
#ifdef NEXUS_SHADOW_ALPHA_LIBRARY
#include "../Common/PBR.hlsli"
#endif

RaytracingAccelerationStructure sceneAcceleration : register(t0);
struct ShadowPayload { uint visible; };

#ifdef NEXUS_SHADOW_ALPHA_LIBRARY
// These local root arguments exist only on the MASK hit group. The immutable
// buffers are the same ones retained by the corresponding BLAS.
ByteAddressBuffer shadowAlphaVertices : register(t1);
ByteAddressBuffer shadowAlphaIndices : register(t2);
cbuffer ShadowAlphaConstants : register(b1)
{
    uint4 shadowAlphaLayout; // first index, base vertex, index stride, vertex stride
    uint2 shadowAlphaViews;  // bindless base-color texture, sampler
    float shadowAlphaCutoff, shadowAlphaFactor;
    float4 shadowAlphaUV, shadowAlphaProjection;
};

uint ShadowIndexAt(uint index)
{
    uint offset = index * shadowAlphaLayout.z;
    uint packed = shadowAlphaIndices.Load(offset & ~3u);
    // IndexBufferUploader pads the final odd UInt16 to a whole dword.
    return shadowAlphaLayout.z == 4u ? packed : ((packed >> ((offset & 2u) * 8u)) & 0xffffu);
}
float3 ShadowProjectedNormal(uint vertex, bool objectAligned)
{
    const float3 normal = asfloat(shadowAlphaVertices.Load3(vertex + 12));
    if (objectAligned) return normal;
    return SafeNormalize(mul(normal, (float3x3)WorldToObject3x4()), float3(0, 1, 0));
}

[shader("anyhit")]
void ShadowAlphaAnyHit(inout ShadowPayload payload, BuiltInTriangleIntersectionAttributes attr)
{
    const uint first = shadowAlphaLayout.x + PrimitiveIndex() * 3u;
    const uint3 vi = uint3(ShadowIndexAt(first), ShadowIndexAt(first + 1u), ShadowIndexAt(first + 2u));
    const uint3 v = (vi + shadowAlphaLayout.y) * shadowAlphaLayout.w;
    const float3 w = float3(1.0f - attr.barycentrics.x - attr.barycentrics.y, attr.barycentrics);
    const float vertexAlpha = dot(w, float3(asfloat(shadowAlphaVertices.Load(v.x + 44)),
        asfloat(shadowAlphaVertices.Load(v.y + 44)), asfloat(shadowAlphaVertices.Load(v.z + 44))));
    Texture2D<float4> alphaMap = ResourceDescriptorHeap[NonUniformResourceIndex(shadowAlphaViews.x)];
    SamplerState sampleState = SamplerDescriptorHeap[NonUniformResourceIndex(shadowAlphaViews.y)];
    float alpha;
    // As in Optics hit sampling, a secondary ray has no raster UV derivatives.
    if (shadowAlphaProjection.x > 0)
    {
        const bool localSpace = shadowAlphaProjection.z > 0;
        const float3 position = localSpace ? ObjectRayOrigin() + ObjectRayDirection() * RayTCurrent()
            : WorldRayOrigin() + WorldRayDirection() * RayTCurrent();
        const float3 normal = ShadowProjectedNormal(v.x, localSpace) * w.x +
            ShadowProjectedNormal(v.y, localSpace) * w.y + ShadowProjectedNormal(v.z, localSpace) * w.z;
        const MaterialProjection projection = ProjectMaterial(position, SafeNormalize(normal, float3(0, 1, 0)),
            shadowAlphaUV, shadowAlphaProjection.xy);
        alpha = alphaMap.SampleLevel(sampleState, projection.x, 0).a * projection.weights.x +
            alphaMap.SampleLevel(sampleState, projection.y, 0).a * projection.weights.y +
            alphaMap.SampleLevel(sampleState, projection.z, 0).a * projection.weights.z;
    }
    else
    {
        const float2 uv = asfloat(shadowAlphaVertices.Load2(v.x + 24)) * w.x +
            asfloat(shadowAlphaVertices.Load2(v.y + 24)) * w.y + asfloat(shadowAlphaVertices.Load2(v.z + 24)) * w.z;
        alpha = alphaMap.SampleLevel(sampleState, uv * shadowAlphaUV.xy + shadowAlphaUV.zw, 0).a;
    }
    if (alpha * vertexAlpha * shadowAlphaFactor < shadowAlphaCutoff) IgnoreHit();
}
#endif

// Stateless spatial samples keep the hard-shadow baseline deterministic. Temporal accumulation
// and denoising are separate future passes; no frame-history resource is implicitly required.
uint ShadowHash(uint value)
{
    value ^= value >> 16; value *= 0x7feb352d;
    value ^= value >> 15; value *= 0x846ca68b;
    return value ^ (value >> 16);
}
float3 ShadowDirection(uint2 pixel, uint sampleIndex)
{
    const float3 direction = lightDirectionAngularRadius.xyz;
    const float radius = lightDirectionAngularRadius.w;
    if (radius == 0.0f) return direction;
    const uint seed = ShadowHash(pixel.x + pixel.y * shadowDimensions.x + sampleIndex * 0x9e3779b9);
    const float u = float(seed & 0xffff) / 65536.0f;
    const float v = float(seed >> 16) / 65536.0f;
    const float3 axis = abs(direction.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    const float3 tangent = normalize(cross(axis, direction));
    const float3 bitangent = cross(direction, tangent);
    const float cosine = lerp(1.0f, cos(radius), u);
    const float sine = sqrt(max(0.0f, 1.0f - cosine * cosine));
    const float angle = v * 6.28318530718f;
    return direction * cosine + (tangent * cos(angle) + bitangent * sin(angle)) * sine;
}

[shader("raygeneration")]
void ShadowRaygen()
{
    const uint2 pixel = DispatchRaysIndex().xy;
    Texture2D<float> depthTexture = ResourceDescriptorHeap[shadowIndices.x];
    RWTexture2D<float> mask = ResourceDescriptorHeap[shadowIndices.z];
    const float depth = depthTexture.Load(int3(pixel, 0));
    // DXR and hybrid receiver use reversed Z; depth zero is the background.
    if (depth <= 0.0f) { mask[pixel] = 1.0f; return; }
    const float cameraSideDepth = asfloat(min(asuint(depth) + 2u, asuint(1.0f)));
    float3 position = ReconstructShadowSurface(pixel, cameraSideDepth);
    // The inverse projection's depth row is the homogeneous derivative.
    // Offset toward the visible side even when a grazing light ray adds almost
    // no perpendicular bias. It works for both perspective and orthographic views.
    const float4 depthRow = inverseViewProjection[2];
    const float3 towardCamera = depthRow.xyz - position * depthRow.w;
    const float lengthSq = dot(towardCamera, towardCamera);
    if (lengthSq > 1.0e-12f)
        position += towardCamera * (4.0f * shadowBiases.x * rsqrt(lengthSq));
    float visibility = 0.0f;
    for (uint sampleIndex = 0; sampleIndex < shadowIndices.w; ++sampleIndex)
    {
        const float3 direction = ShadowDirection(pixel, sampleIndex);
        RayDesc ray;
        // Bias is in world units and uses the Light direction, independent of material normals.
        // TMin adds an explicit configurable exclusion interval rather than a hidden epsilon.
        ray.Origin = position + direction * shadowBiases.x;
        ray.Direction = direction;
        ray.TMin = shadowBiases.y; ray.TMax = shadowBiases.z;
        ShadowPayload payload;
        payload.visible = 0;
        const uint flags = RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER
#ifndef NEXUS_SHADOW_ALPHA_LIBRARY
            | RAY_FLAG_FORCE_OPAQUE
#endif
            ;
        // Geometry multiplier zero preserves the shared opaque record. Each supported
        // MASK primitive has one geometry and its own non-opaque instance hit record.
        TraceRay(sceneAcceleration, flags, 0xff, 0, 0, 0, ray, payload);
        visibility += float(payload.visible);
    }
    visibility /= float(shadowIndices.w);
    if ((shadowDimensions.w & 1u) != 0 && visibility > 0.0f)
    {
        // Opaque blocker rays and the unchanged masked-caster PCF both contribute.
        // Use the darker visibility instead of multiplying overlapping penumbrae.
        Texture2D<float> cutoutDepth = ResourceDescriptorHeap[shadowIndices.y];
        visibility = min(visibility, ResolveShadowMapVisibility(depthTexture, cutoutDepth, pixel, depth, true));
    }
    mask[pixel] = visibility;
}
[shader("miss")]
void ShadowMiss(inout ShadowPayload payload) { payload.visible = 1; }
[shader("closesthit")]
void ShadowClosestHit(inout ShadowPayload payload, BuiltInTriangleIntersectionAttributes attributes)
{
    payload.visible = 0;
}
