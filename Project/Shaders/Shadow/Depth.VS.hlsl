#include "ShadowConstants.hlsli"

struct VertexInput
{
    float3 position : POSITION;
    float4 jointIndices : BLENDINDICES;
    float4 jointWeights : BLENDWEIGHT;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};
DepthVertex main(VertexInput input, uint vertex : SV_VertexID)
{
    float3 position = input.position;
    float3 normal = input.normal, tangent = 0;
    ApplyMorph(deformation, vertex, position, normal, tangent);
    float4 local = float4(position, 1.0f);
    if (deformation.jointCount != 0)
    {
        const uint4 joints = (uint4)input.jointIndices;
        local = mul(local, DeformationJoint(deformation, joints.x)) * input.jointWeights.x +
            mul(float4(position, 1.0f), DeformationJoint(deformation, joints.y)) * input.jointWeights.y +
            mul(float4(position, 1.0f), DeformationJoint(deformation, joints.z)) * input.jointWeights.z +
            mul(float4(position, 1.0f), DeformationJoint(deformation, joints.w)) * input.jointWeights.w;
        if (alphaCutoff >= 0) {
            normal = mul(normal, (float3x3)DeformationJoint(deformation, joints.x)) * input.jointWeights.x +
                mul(normal, (float3x3)DeformationJoint(deformation, joints.y)) * input.jointWeights.y +
                mul(normal, (float3x3)DeformationJoint(deformation, joints.z)) * input.jointWeights.z +
                mul(normal, (float3x3)DeformationJoint(deformation, joints.w)) * input.jointWeights.w;
        }
    }
    DepthVertex result = (DepthVertex)0;
    result.position = mul(local, worldViewProjection);
    if (alphaCutoff >= 0) {
        result.normal = materialProjection.z > 0 ? normal : normalize(mul(normal, (float3x3)lightViewProjection));
        result.uv = input.uv;
        result.alpha = input.color.a;
        result.worldPosition = materialProjection.z > 0 ? local.xyz : mul(local, inverseViewProjection).xyz;
    }
    return result;
}
