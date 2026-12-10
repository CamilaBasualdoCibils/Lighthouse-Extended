public SurfaceLitResult BuildCookTorrance(CookTorranceInputs inputs)
{
    SurfaceLitResult surface;
    surface.Parameters0 = float4(inputs.BaseColor, saturate(inputs.Metallic));
    surface.Parameters1 = float4(clamp(inputs.Roughness, 0.045, 1.0), 0.0, 0.0, 0.0);
    surface.TangentNormal = inputs.Normal;
    surface.Emissive = inputs.Emissive;
    return surface;
}

float SmithGGX(float cosine, float alphaSquared)
{
    return 2.0 * cosine / (cosine + sqrt(alphaSquared + (1.0 - alphaSquared) * cosine * cosine));
}

public float3 EvaluateLight(SurfaceLitResult surface, float3 normal, float3 toView, float3 toLight)
{
    float nl = saturate(dot(normal, toLight));
    float nv = saturate(dot(normal, toView));
    if (nl <= 0.0 || nv <= 0.0)
        return float3(0.0);

    float3 halfVector = normalize(toView + toLight);
    float nh = saturate(dot(normal, halfVector));
    float vh = saturate(dot(toView, halfVector));
    float roughness = surface.Parameters1.x;
    float alphaSquared = roughness * roughness * roughness * roughness;
    float distributionTerm = nh * nh * (alphaSquared - 1.0) + 1.0;
    float distribution = alphaSquared / (LitPi * distributionTerm * distributionTerm);
    float visibility = SmithGGX(nl, alphaSquared) * SmithGGX(nv, alphaSquared);
    float3 baseColor = surface.Parameters0.rgb;
    float metallic = surface.Parameters0.w;
    float3 f0 = lerp(float3(0.04), baseColor, metallic);
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    float3 specular = distribution * visibility * fresnel / max(4.0 * nl * nv, 1e-5);
    float3 diffuse = (1.0 - fresnel) * (1.0 - metallic) * baseColor / LitPi;
    return (diffuse + specular) * nl;
}
