// rt_apply.frag's twin in DirectX's shader language (docs/design.md section 103).
// The traced light into the picture, where the stencil says the 3D scene is (docs/design.md
// section 74): the picture's color times the light's ratio (the tracer's first output, a quarter
// of the ratio in 10 bits a channel), less the glass's share, plus what the glass mirrors (its
// second output: the mirrored color times the share, and the share).
// Section 152: in a picture between two frames the traced pictures are the frame's own, and a
// pixel takes the light of where its point is in them (t_ahead: that place less this one, in the
// game's pixels).
Texture2D<float4> t_color : register(t0, space2);
Texture2D<float4> t_light : register(t1, space2);
Texture2D<float4> t_refl : register(t2, space2);
Texture2D<float4> t_ahead : register(t3, space2);
SamplerState s_color : register(s0, space2);
SamplerState s_light : register(s1, space2);
SamplerState s_refl : register(s2, space2);
SamplerState s_ahead : register(s3, space2);
cbuffer FU : register(b0, space3) {
    float4 fu_p;            // picture pixels a game pixel where t_ahead is to be read; 0: the pixel's own place
};

float4 main(float4 pos : SV_Position) : SV_Target0
{
    int2 px = int2(pos.xy);
    float3 c = t_color.Load(int3(px, 0)).rgb;
    int2 q = px;
    if (fu_p.x != 0.0) {
        uint sw, sh;
        t_light.GetDimensions(sw, sh);
        q = clamp(px + int2(round(t_ahead.Load(int3(px, 0)).xy * fu_p.x)), int2(0, 0), int2(sw, sh) - 1);
    }
    float3 ratio = t_light.Load(int3(q, 0)).rgb * 4.0;
    float4 r = t_refl.Load(int3(q, 0));
    return float4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
