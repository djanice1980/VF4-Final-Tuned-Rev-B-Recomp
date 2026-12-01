// upscale.frag's twin in DirectX's shader language (docs/design.md section 103).
// A picture drawn smaller, onto the target the size it is shown at (docs/design.md section 119): each
// pixel takes the smaller picture where it lies, between its four texels (the sampler's doing).
Texture2D<float4> t_color : register(t0, space2);
SamplerState s_color : register(s0, space2);
cbuffer FU : register(b0, space3)
{
    float4 p;           // 1 over the target's width and height
};

float4 main(float4 pos : SV_Position) : SV_Target0
{
    return float4(t_color.SampleLevel(s_color, pos.xy * p.xy, 0.0).rgb, 1.0);
}
