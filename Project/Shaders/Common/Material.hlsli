#ifndef NEXUS_MATERIAL
#define NEXUS_MATERIAL
// Raster supplies Sample values, DXR supplies SampleLevel values.
float2 MaterialMetallicRoughness(float2 factors, float4 texel, uint channels = 6) {
    return saturate(factors * float2(texel[channels & 3], texel[(channels >> 2) & 3]));
}
float MaterialOcclusion(float red, float strength) { return lerp(1, saturate(red), saturate(strength)); }
float3 MaterialNormal(float3 texel, float scale, float3 n, float3 t, float3 b) {
    float3 mapped = texel * 2 - 1; mapped.xy *= scale;
    return SafeNormalize(t * mapped.x + b * mapped.y + n * mapped.z, n);
}
// 正負の面で同じ座標を使うため、接する物体の境界でも投影位相が揃う。
struct MaterialProjection {
    float2 x;
    float2 y;
    float2 z;
    float3 weights;
};

MaterialProjection ProjectMaterial(float3 p, float3 n, float4 uvTransform, float2 settings) {
    MaterialProjection projection;
    p /= max(settings.x, 1e-4);
    projection.x = p.zy * uvTransform.xy + uvTransform.zw;
    projection.y = p.xz * uvTransform.xy + uvTransform.zw;
    projection.z = p.xy * uvTransform.xy + uvTransform.zw;
    // 最大成分で割ってから累乗し、鋭いブレンドでも重みの総和を保持する。
    float3 weights = abs(n);
    weights = pow(weights / max(max(weights.x, max(weights.y, weights.z)), 1e-6), clamp(settings.y, 1, 32));
    projection.weights = weights / max(dot(weights, 1.0.xxx), 1e-6);
    return projection;
}

float3 BlendProjectedNormals(float3 x, float3 y, float3 z, float3 n, float3 weights, float strength, float2 tiling) {
    // 各投影の接線勾配をワールド空間で合成する。フラットなマップは元の法線を維持する。
    float2 orientation = sign(tiling);
    x = x * 2 - 1;
    y = y * 2 - 1;
    z = z * 2 - 1;
    float2 gx = x.xy * orientation / max(x.z, 0.01);
    float2 gy = y.xy * orientation / max(y.z, 0.01);
    float2 gz = z.xy * orientation / max(z.z, 0.01);
    float3 slope = float3(0, gx.y, gx.x) * weights.x +
        float3(gy.x, 0, gy.y) * weights.y + float3(gz.x, gz.y, 0) * weights.z;
    return SafeNormalize(n + strength * (slope - n * dot(n, slope)), n);
}
#endif
