[[vk::binding(3, 0)]] StructuredBuffer<uint4> materialStorage;
[[vk::binding(5, 0)]] StructuredBuffer<uint> materialOffsets;
[[vk::binding(0, 1)]] Texture2D<float4> materialImages[];
[[vk::binding(1, 1)]] SamplerState materialSamplers[];

struct MaterialResources : IMaterialGpuResources
{
    uint4 ReadSlot(uint index) { return materialStorage[index]; }
    float4 SampleTexture(uint2 reference, float2 uv)
    {
        return materialImages[NonUniformResourceIndex(reference.x)]
            .Sample(materialSamplers[NonUniformResourceIndex(reference.y)], uv);
    }
}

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


struct GBuffer
{
    float4 position : SV_Target0;
    float4 normal : SV_Target1;
    float4 parameters0 : SV_Target2;
    float4 parameters1 : SV_Target3;
    float4 emission : SV_Target4;
}

[shader("fragment")]
GBuffer GeometryPS(SceneVertex vertex)
{
    SurfaceContext context;
    context.Position = vertex.position;
    context.UV = vertex.uv;
    MaterialResources resources;
    uint firstSlot = materialOffsets[EESG_draw.index];
    let surface = EvaluateMaterial(context, ReadGpuMaterialParameters(resources, firstSlot, vertex.textureUV));

    GBuffer result = {};
#ifdef LIGHTHOUSE_DEFERRED_LIT
    float3 faceNormal = cross(ddx(vertex.position), ddy(vertex.position));
    if (dot(faceNormal, camera.position.xyz - vertex.position) < 0.0)
        faceNormal = -faceNormal;
    float3 normal = normalize(dot(vertex.normal, vertex.normal) > 0.0 ? vertex.normal : faceNormal);
    float2 normalUV = vertex.textureUV.xy;
#ifdef LIGHTHOUSE_DEFERRED_NORMAL_SLOT
    normalUV = ReadMaterialTextureUV(resources, firstSlot, LIGHTHOUSE_DEFERRED_NORMAL_SLOT, vertex.textureUV);
#endif
    // Keep the model payload intact. Spare channels store the original tangent-space normal.
    result.normal = float4(ApplyNormalMap(normal, surface.TangentNormal, vertex.position, normalUV), surface.TangentNormal.y);
    result.parameters0 = surface.Parameters0;
    result.parameters1 = surface.Parameters1;
    result.emission = float4(surface.Emissive, surface.TangentNormal.z);
    result.position = float4(vertex.position, surface.TangentNormal.x);
#else
    result.emission = surface.RGBA;
#endif
    return result;
}
