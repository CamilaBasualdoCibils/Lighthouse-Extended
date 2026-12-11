struct CameraData
{
    float4x4 viewProjection;
    float4 position;
}
struct DrawIndex { uint index; };
[[vk::binding(0, 0)]] ConstantBuffer<CameraData> camera;
[[vk::binding(1, 0)]] StructuredBuffer<uint4> instances;
[[vk::binding(2, 0)]] StructuredBuffer<float4x4> transforms;
[[vk::push_constant]] ConstantBuffer<DrawIndex> EESG_draw;

struct SceneVertex
{
    float4 clipPosition : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float3 position : TEXCOORD1;
    [[vk::location(2)]] float3 normal : TEXCOORD2;
    [[vk::location(3)]] float4 textureUV : TEXCOORD3;
}

[shader("vertex")]
SceneVertex ForwardVS([[vk::location(0)]] float3 position : POSITION,
                      [[vk::location(1)]] float2 uv : TEXCOORD0,
                      [[vk::location(2)]] float3 normal : NORMAL,
                      [[vk::location(3)]] float4 textureUV : TEXCOORD3)
{
    uint transform = instances[EESG_draw.index].y;
    float4x4 model = transforms[transform];
    float4 world = mul(model, float4(position, 1.0));

    // Cofactors give the inverse-transpose direction after normalization.
    float3 x = mul(model, float4(1.0, 0.0, 0.0, 0.0)).xyz;
    float3 y = mul(model, float4(0.0, 1.0, 0.0, 0.0)).xyz;
    float3 z = mul(model, float4(0.0, 0.0, 1.0, 0.0)).xyz;
    float3 cofactorX = cross(y, z);
    float determinant = dot(x, cofactorX);
    float3 worldNormal = normal.x * cofactorX + normal.y * cross(z, x) + normal.z * cross(x, y);
    SceneVertex vertex;
    vertex.clipPosition = mul(camera.viewProjection, world);
    vertex.position = world.xyz;
    vertex.uv = uv;
    vertex.textureUV = textureUV;
    vertex.normal = sign(determinant) * worldNormal;
    return vertex;
}

#ifdef LIGHTHOUSE_FORWARD_FRAGMENT
#if LIGHTHOUSE_FORWARD_LIGHT_COUNT > 0
struct ForwardLights { float4 values[LIGHTHOUSE_FORWARD_LIGHT_REGISTERS]; };
[[vk::binding(4, 0)]] ConstantBuffer<ForwardLights> lights;

float3 ApplyNormalMap(float3 normal, float3 tangentNormal, float3 position, float2 uv)
{
    // Use the same UV channel and transform as the normal map sample.
    float3 dx = ddx(position);
    float3 dy = ddy(position);
    float2 duvX = ddx(uv);
    float2 duvY = ddy(uv);
    float determinant = duvX.x * duvY.y - duvX.y * duvY.x;
    float3 tangent = sign(determinant) * (dx * duvY.y - dy * duvX.y);
    tangent -= normal * dot(normal, tangent);
    float tangentLength = dot(tangent, tangent);
    if (abs(determinant) < 1e-12 || tangentLength < 1e-20)
        return normal;

    tangent *= rsqrt(tangentLength);
    float3 bitangentDirection = sign(determinant) * (dy * duvX.x - dx * duvY.x);
    float3 bitangent = cross(normal, tangent);
    if (dot(bitangent, bitangentDirection) < 0.0)
        bitangent = -bitangent;
    float3 mapped = tangent * tangentNormal.x + bitangent * tangentNormal.y + normal * tangentNormal.z;
    float mappedLength = dot(mapped, mapped);
    return mappedLength > 1e-12 ? mapped * rsqrt(mappedLength) : normal;
}
#endif

[shader("fragment")]
float4 ForwardPS([[vk::location(0)]] float2 uv : TEXCOORD0,
                 [[vk::location(1)]] float3 position : TEXCOORD1,
                 [[vk::location(2)]] float3 vertexNormal : TEXCOORD2,
                 [[vk::location(3)]] float4 textureUV : TEXCOORD3) : SV_Target0
{
    SurfaceContext context;
    context.Position = position;
    context.UV = uv;
    ForwardMaterialResources resources;
    uint firstSlot = materialOffsets[EESG_draw.index];
    SurfaceLitResult surface = EvaluateMaterial(context, ReadGpuMaterialParameters(resources, firstSlot, textureUV));
    float3 color = surface.Emissive;
#if LIGHTHOUSE_FORWARD_LIGHT_COUNT > 0
    float3 toView = normalize(camera.position.xyz - position);
    float3 faceNormal = cross(ddx(position), ddy(position));
    if (dot(faceNormal, toView) < 0.0)
        faceNormal = -faceNormal;
    float3 normal = normalize(dot(vertexNormal, vertexNormal) > 0.0 ? vertexNormal : faceNormal);

    float2 normalUV = textureUV.xy;
#ifdef LIGHTHOUSE_FORWARD_NORMAL_SLOT
    normalUV = ReadMaterialTextureUV(resources, firstSlot, LIGHTHOUSE_FORWARD_NORMAL_SLOT, textureUV);
#endif
    normal = ApplyNormalMap(normal, surface.TangentNormal, position, normalUV);

    for (uint i = 0; i < LIGHTHOUSE_FORWARD_LIGHT_COUNT; ++i)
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
    return float4(color, 1.0);
}
#endif
