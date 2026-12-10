struct CardMatrices { float4x4 mvp[4]; };
struct DrawIndex { uint index; };
[[vk::binding(0, 0)]] ConstantBuffer<CardMatrices> cards;
[[vk::push_constant]] ConstantBuffer<DrawIndex> EESG_draw;
[[vk::binding(1, 0)]] Sampler2D<float4> overlay;

[shader("vertex")]
float4 CardVS(uint vertex : SV_VertexID) : SV_Position
{
    float2 corners[6] = {float2(-.5, -.5), float2(.5, -.5), float2(.5, .5),
                         float2(-.5, -.5), float2(.5, .5), float2(-.5, .5)};
    return mul(cards.mvp[EESG_draw.index], float4(corners[vertex], 0.0, 1.0));
}

[shader("fragment")]
float MaskPS() : SV_Target0
{
    return 0.0;
}

[shader("fragment")]
float4 CompositePS(float4 position : SV_Position) : SV_Target0
{
    return overlay.Load(int3(int2(position.xy), 0));
}

struct TimingVertex
{
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

TimingVertex MakeTimingVertex(uint vertex, float verticalDirection)
{
    float2 corners[6] = {float2(0, 0), float2(1, 0), float2(1, 1),
                         float2(0, 0), float2(1, 1), float2(0, 1)};
    float2 corner = corners[vertex];
    TimingVertex result;
    result.position = mul(cards.mvp[EESG_draw.index], float4(corner - 0.5, 0, 1));
    result.uv = float2(corner.x, 0.5 + (corner.y - 0.5) * verticalDirection);
    return result;
}

[shader("vertex")]
TimingVertex TimingVSOpenGL(uint vertex : SV_VertexID)
{
    return MakeTimingVertex(vertex, 1);
}

[shader("vertex")]
TimingVertex TimingVSVulkan(uint vertex : SV_VertexID)
{
    return MakeTimingVertex(vertex, -1);
}

[shader("fragment")]
float4 TimingPS([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0
{
    return overlay.Sample(uv);
}
