public SurfaceUnlitResult ShadeUnlit(StandardUnlitInputs inputs)
{
    SurfaceUnlitResult result;
    result.RGBA = float4(inputs.Color, inputs.Opacity);
    return result;
}
