struct CameraData { float4x4 viewProjection; };
struct DrawIndex { uint index; };
[[vk::binding(0, 0)]] ConstantBuffer<CameraData> camera;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> instances;
[[vk::binding(2, 0)]] StructuredBuffer<float4x4> transforms;
[[vk::push_constant]] ConstantBuffer<DrawIndex> EESG_draw;
struct SceneVertex
{
    float4 clipPosition : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD1;
    [[vk::location(2)]] float4 textureUV : TEXCOORD2;
};

[shader("vertex")]
SceneVertex SceneVS([[vk::location(0)]] float3 position : POSITION,
                    [[vk::location(1)]] float2 uv : TEXCOORD0,
                    [[vk::location(2)]] float4 textureUV : TEXCOORD2)
{
    uint4 instance = instances[EESG_draw.index];
    float4 world = mul(transforms[instance.y], float4(position, 1.0));
    SceneVertex result;
    result.clipPosition = mul(camera.viewProjection, world);
    result.uv = uv;
    result.textureUV = textureUV;
    result.worldPosition = world.xyz;
    return result;
}

#ifdef LIGHTHOUSE_GRAPH_FRAGMENT
[shader("fragment")]
float4 GraphPS([[vk::location(0)]] float2 uv : TEXCOORD0,
               [[vk::location(1)]] float3 worldPosition : TEXCOORD1,
               [[vk::location(2)]] float4 textureUV : TEXCOORD2) : SV_Target0
{
    SurfaceContext context;
    context.Position = worldPosition;
    context.UV = uv;
    UnlitMaterialResources resources;
    uint firstSlot = materialOffsets[EESG_draw.index];
    return EvaluateMaterial(context, ReadGpuMaterialParameters(resources, firstSlot, textureUV)).RGBA;
}
#endif
