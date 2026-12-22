// ShadowBackend の行列配列と同じ長さ、同じ行ベクトル規約を使う。
cbuffer ShadowInstanceConstants : register(b0)
{
    row_major float4x4 worldViewProjection[128];
};

float4 main(float3 position : POSITION, uint instance : SV_InstanceID) : SV_POSITION
{
    return mul(float4(position, 1.0f), worldViewProjection[instance]);
}
