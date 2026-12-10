public SurfaceLitResult BuildLambert(LambertInputs inputs)
{
    SurfaceLitResult surface;
    surface.Parameters0 = float4(inputs.Color, 0.0);
    surface.Parameters1 = float4(0.0);
    surface.TangentNormal = inputs.Normal;
    surface.Emissive = inputs.Emissive;
    return surface;
}

public float3 EvaluateLight(SurfaceLitResult surface, float3 normal, float3 toView, float3 toLight)
{
    return surface.Parameters0.rgb * saturate(dot(normal, toLight)) / LitPi;
}
