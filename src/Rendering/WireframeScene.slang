struct CameraData { float4x4 viewProjection; };
struct DrawIndex { uint index; };

[[vk::binding(0, 0)]] ConstantBuffer<CameraData> camera;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> instances;
[[vk::binding(2, 0)]] StructuredBuffer<float4x4> transforms;
[[vk::push_constant]] ConstantBuffer<DrawIndex> drawIndex;

[shader("vertex")]
float4 WireframeVS([[vk::location(0)]] float3 position : POSITION) : SV_Position
{
    uint transformIndex = instances[drawIndex.index].y;
    return mul(camera.viewProjection, mul(transforms[transformIndex], float4(position, 1.0)));
}

[shader("fragment")]
float4 WireframePS() : SV_Target0
{
    return float4(0.32, 0.68, 0.95, 1.0);
}
