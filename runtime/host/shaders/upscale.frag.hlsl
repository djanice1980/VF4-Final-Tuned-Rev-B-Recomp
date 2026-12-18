// upscale.frag's twin in DirectX's shader language (docs/design.md section 103).
// A picture drawn smaller, onto the target the size it is shown at (docs/design.md section 119): each
// pixel takes the smaller picture where it lies, between its four texels (the sampler's doing).
// Section 184: p.z 1: the picture is folded for an upscaler (colors over 0.75 into the rest under 1);
// p.z 2: the upscaler's picture is unfolded again. The rule is upscale.frag's.
Texture2D<float4> t_color : register(t0, space2);
SamplerState s_color : register(s0, space2);
cbuffer FU : register(b0, space3)
{
    float4 p;           // 1 over the target's width and height; z: 0 as it is, 1 folded, 2 unfolded
};

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float3 c = t_color.SampleLevel(s_color, pos.xy * p.xy, 0.0).rgb;
    if (p.z == 1.0) {
        float3 x = max(c - 0.75, 0.0);
        c = min(c, 0.75) + 0.25 * x / (x + 0.25);
    } else if (p.z == 2.0) {
        float3 y = clamp((c - 0.75) * 4.0, 0.0, 0.97);
        c = min(c, 0.75) + 0.25 * y / (1.0 - y);
    }
    return float4(c, 1.0);
}
