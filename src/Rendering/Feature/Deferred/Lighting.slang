[shader("vertex")]
float4 FullscreenVS(uint vertex : SV_VertexID) : SV_Position
{
    float2 coordinate = float2((vertex << 1) & 2, vertex & 2);
    return float4(coordinate * 2.0 - 1.0, 0.0, 1.0);
}

#ifdef LIGHTHOUSE_DEFERRED_FRAGMENT
struct CameraData { float4x4 viewProjection; float4 position; };
[[vk::binding(0, 0)]] ConstantBuffer<CameraData> camera;
[[vk::binding(1, 0)]] Sampler2D<float4> positions;
[[vk::binding(2, 0)]] Sampler2D<float4> normals;
[[vk::binding(3, 0)]] Sampler2D<float4> parameters0;
[[vk::binding(4, 0)]] Sampler2D<float4> parameters1;
[[vk::binding(5, 0)]] Sampler2D<float4> emission;
#if defined(LIGHTHOUSE_DEFERRED_LIT) && LIGHTHOUSE_DEFERRED_LIGHT_COUNT > 0
struct SceneLights { float4 values[LIGHTHOUSE_DEFERRED_LIGHT_REGISTERS]; };
[[vk::binding(6, 0)]] ConstantBuffer<SceneLights> lights;
#endif

[shader("fragment")]
float4 LightingPS(float4 pixel : SV_Position) : SV_Target0
{
    int3 texel = int3(int2(pixel.xy), 0);
    float4 emissive = emission.Load(texel);
    float3 color = emissive.rgb;
#if defined(LIGHTHOUSE_DEFERRED_LIT) && LIGHTHOUSE_DEFERRED_LIGHT_COUNT > 0
    float4 positionPayload = positions.Load(texel);
    float4 normalPayload = normals.Load(texel);
    float3 position = positionPayload.xyz;
    float3 normal = normalize(normalPayload.xyz);
    float3 toView = normalize(camera.position.xyz - position);
    SurfaceLitResult surface;
    surface.Parameters0 = parameters0.Load(texel);
    surface.Parameters1 = parameters1.Load(texel);
    surface.Emissive = emissive.rgb;
    surface.TangentNormal = float3(positionPayload.w, normalPayload.w, emissive.a);
    for (uint i = 0; i < LIGHTHOUSE_DEFERRED_LIGHT_COUNT; ++i)
    {
        float4 positionAndRange = lights.values[4 * i];
        float4 directionAndType = lights.values[4 * i + 1];
        float3 radiance = lights.values[4 * i + 2].rgb;
        if (all(radiance == 0.0))
            continue;
        float2 cone = lights.values[4 * i + 3].xy;
        uint type = uint(directionAndType.w);
        float3 toLight = -directionAndType.xyz;
        float attenuation = 1.0;
        if (type != 0)
        {
            float3 offset = positionAndRange.xyz - position;
            float squaredDistance = dot(offset, offset);
            float range = positionAndRange.w;
            if (squaredDistance < 1e-6 || squaredDistance >= range * range)
                continue;
            toLight = offset * rsqrt(squaredDistance);
            attenuation = 1.0 / squaredDistance;
            if (type == 2)
            {
                float outerCos = cone.y;
                float cosAngle = dot(-toLight, directionAndType.xyz);
                if (cosAngle < outerCos)
                    continue;
                attenuation *= saturate((cosAngle - outerCos) / max(cone.x - outerCos, 1e-5));
            }
        }
        color += EvaluateLight(surface, normal, toView, toLight) * radiance * attenuation;
    }
#endif
#ifdef LIGHTHOUSE_DEFERRED_LIT
    return float4(color, 1.0);
#else
    return float4(color, emissive.a);
#endif
}
#endif
