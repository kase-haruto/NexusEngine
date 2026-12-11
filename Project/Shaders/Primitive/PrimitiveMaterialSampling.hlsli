#ifndef NEXUS_PRIMITIVE_MATERIAL_SAMPLING
#define NEXUS_PRIMITIVE_MATERIAL_SAMPLING
float4 SampleMaterial(Texture2D<float4> map, SamplerState state, float2 uv, MaterialProjection projection) {
    if (textureProjection.x <= 0) {
        return map.Sample(state, uv);
    }
    return map.Sample(state, projection.x) * projection.weights.x +
        map.Sample(state, projection.y) * projection.weights.y +
        map.Sample(state, projection.z) * projection.weights.z;
}


float3 ObjectProjectionNormal(float3 normal) {
    return SafeNormalize(mul(normal, transpose((float3x3)world)), float3(0, 1, 0));
}

MaterialProjection ResolvePrimitiveProjection(float3 position, float3 normal) {
    if (textureProjection.x > 0) {
        if (textureProjection.z > 0) {
            const float3 origin = world[3].xyz;
            position = mul(position - origin, transpose((float3x3)worldInverseTranspose));
            normal = ObjectProjectionNormal(normal);
        }
        return ProjectMaterial(position, SafeNormalize(normal, float3(0, 1, 0)), uvTransform, textureProjection.xy);
    }
    return (MaterialProjection)0;
}

float4 SamplePrimitiveAlbedo(float4 vertexColor, float2 uv, MaterialProjection projection) {
    const Texture2D<float4> map = NexusGetTexture2D(textureIndex);
    const SamplerState state = NexusGetSampler(samplerIndex);
    return vertexColor * SampleMaterial(map, state, uv, projection) * materialTint;
}

void ApplyPrimitiveAlphaClip(float alpha) {
    if (drawDataPadding >= 0) {
        clip(alpha - drawDataPadding);
    }
}
#endif
