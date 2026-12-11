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
Texture2D<float4> t_reach : register(t4, space2);       // traced, read only with t_ahead: g: how far a mirrored point lies; 0: no mirror
SamplerState s_color : register(s0, space2);
SamplerState s_light : register(s1, space2);
SamplerState s_refl : register(s2, space2);
SamplerState s_ahead : register(s3, space2);
SamplerState s_reach : register(s4, space2);
cbuffer FU : register(b0, space3) {
    float4 fu_p;            // picture pixels a game pixel where t_ahead is to be read; 0: the pixel's own place;
                            // y: not 0: cam is known
    float4 fu_proj;         // sx, cx, sy, cy: x = cx + sx X / Z in the game's pixels
    float4 fu_cam0, fu_cam1, fu_cam2;   // a point before the frame's eye, before this picture's: (cam.xyz . P) + cam.w each
};
// Section 156: what the water mirrors does not move with the water when the camera does. The mirrored
// scene is the stage once more under the water's plane, and each of its points moves across the picture as
// a point that far off does. t_reach's second number says how far (along the eye's ray, both rays' lengths),
// and fu_cam where a point before the frame's eye is before this picture's: the mirror's color is read at the
// place in the frame from where the mirrored point comes to this pixel. Found in three steps, each from
// where the last one's point landed. The light on the water itself stays the surface's.

float4 main(float4 pos : SV_Position) : SV_Target0
{
    int2 px = int2(pos.xy);
    float3 c = t_color.Load(int3(px, 0)).rgb;
    int2 q = px;
    uint sw, sh;
    t_light.GetDimensions(sw, sh);
    if (fu_p.x != 0.0) {
        q = clamp(px + int2(round(t_ahead.Load(int3(px, 0)).xy * fu_p.x)), int2(0, 0), int2(sw, sh) - 1);
    }
    float3 ratio = t_light.Load(int3(q, 0)).rgb * 4.0;
    float4 r = t_refl.Load(int3(q, 0));
    float v = 0.0;
    if (fu_p.x != 0.0 && fu_p.y != 0.0)
        v = t_reach.Load(int3(q, 0)).g;
    if (v > 0.0) {
        int2 size = int2(sw, sh);
        float2 x = float2(q) + 0.5, here = float2(px) + 0.5;
        for (int i = 0; i < 3; i++) {
            float2 g = x / fu_p.x;
            float3 ray = float3((g.x - fu_proj.y) / fu_proj.x, (g.y - fu_proj.w) / fu_proj.z, 1.0);
            float3 P = ray * (v / length(ray));
            float3 H = float3(dot(fu_cam0.xyz, P) + fu_cam0.w, dot(fu_cam1.xyz, P) + fu_cam1.w, dot(fu_cam2.xyz, P) + fu_cam2.w);
            if (!(H.z > 1e-6))
                break;
            x += here - float2(fu_proj.y + fu_proj.x * H.x / H.z, fu_proj.w + fu_proj.z * H.y / H.z) * fu_p.x;
            float v2 = t_reach.Load(int3(clamp(int2(floor(x)), int2(0, 0), size - 1), 0)).g;
            if (v2 > 0.0)
                v = v2;
        }
        int2 m = clamp(int2(floor(x)), int2(0, 0), size - 1);
        if (t_reach.Load(int3(m, 0)).g > 0.0)
            r = t_refl.Load(int3(m, 0));
    }
    return float4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
