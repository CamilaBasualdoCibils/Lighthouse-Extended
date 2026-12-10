import lighthouse_surface;
import LIGHTHOUSE_MATERIAL_MODULE;

#ifdef LIGHTHOUSE_EXAMPLE_RASTER_CONTRACT

// This example consumer owns both its binding and its output location.
struct ProbeInputs { float3 tint; };
[[vk::binding(7, 2)]] ConstantBuffer<ProbeInputs> probe;

[shader("fragment")]
float4 ProbeMaterial([[vk::location(4)]] float2 uv : TEXCOORD0) : SV_Target2
{
    SurfaceContext context;
    context.Position = float3(uv, 0);
    context.UV = uv;
    MaterialParameters parameters;
    parameters.Color = probe.tint;
    return EvaluateMaterial(context, parameters).RGBA;
}

#else

uniform StructuredBuffer<float4> input;
uniform RWStructuredBuffer<float4> output;

[shader("compute")]
[numthreads(1, 1, 1)]
void EvaluateExample()
{
    SurfaceContext context;
    context.Position = float3(0);
    context.UV = float2(0);
    MaterialParameters parameters;
    parameters.Color = input[0].rgb;
    output[0] = EvaluateMaterial(context, parameters).RGBA;
}

#endif
