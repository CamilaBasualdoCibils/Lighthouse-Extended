// The selected model writes this payload and interprets it in EvaluateLight.
// The consumer treats the two parameter registers as opaque.
public struct SurfaceLitResult
{
    public float4 Parameters0;
    public float4 Parameters1;
    public float3 TangentNormal;
    public float3 Emissive;
}

public static const float LitPi = 3.14159265358979323846;
