public SurfaceLitResult BuildPhong(PhongInputs inputs)
{
    SurfaceLitResult surface;
    surface.Parameters0 = float4(inputs.DiffuseColor, 0.0);
    surface.Parameters1 = float4(inputs.SpecularColor, max(inputs.Shininess, 1.0));
    surface.TangentNormal = inputs.Normal;
    surface.Emissive = inputs.Emissive;
    return surface;
}

public float3 EvaluateLight(SurfaceLitResult surface, float3 normal, float3 toView, float3 toLight)
{
    float cosine = saturate(dot(normal, toLight));
    if (cosine <= 0.0)
        return float3(0.0);
    float highlight = pow(saturate(dot(reflect(-toLight, normal), toView)), surface.Parameters1.w);
    return surface.Parameters0.rgb * cosine / LitPi + surface.Parameters1.rgb * highlight;
}
