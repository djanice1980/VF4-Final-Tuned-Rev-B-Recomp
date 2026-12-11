// motion.frag's twin in DirectX's shader language (docs/design.md section 103).
// Motion vectors (docs/design.md section 117): for the pixels where this triangle is what the
// depth buffer holds (the scene's solid lists are drawn; a pixel a punch-through polygon left open
// holds what lies behind it, and is that one's), how far its point of the model has come since the
// frame before: where it was, less where it is, in the game's pixels.
Texture2D<float4> t_depth : register(t0, space2);
SamplerState s_depth : register(s0, space2);
cbuffer FU : register(b0, space3) {
    float4 fu_p;            // depth scale (1 / largest z); for a test's picture: steps of 255 a pixel (0: the numbers);
                            // the second target's depth scale, the same every frame
};

struct PIn {
    float3 v_was : TEXCOORD0;
    noperspective float v_z : TEXCOORD1;
    noperspective float2 v_at : TEXCOORD2;
    float4 pos : SV_Position;
};

struct POut {
    float4 o_mv : SV_Target0;
    // the same pixel's depth as an upscaler can lay one frame's against the next's (section 118): the
    // depth buffer's own is scaled by each frame's largest z. 1 at the nearest the game draws, 0 far off
    float o_depth : SV_Target1;
};

POut main(PIn i)
{
    // the depth scene.vert gave this point, against what was kept: the same to a few parts in a
    // hundred thousand (two shaders' sums, and a depth buffer of 24 bits)
    float kept = t_depth.Load(int3(int2(i.pos.xy), 0)).r;
    float mine = clamp(i.v_z * fu_p.x, 0.0, 1.0);
    if (abs(kept - mine) > kept * 3e-5 + 2e-7)
        discard;
    POut o;
    o.o_depth = clamp(i.v_z * fu_p.z, 0.0, 1.0);
    float2 mv = i.v_was.z > 1e-30 ? i.v_was.xy / i.v_was.z - i.v_at : float2(0, 0);
    if (fu_p.y < 0.0)           // a test's picture of the depth: red its 256ths, green what is left of one
        o.o_mv = float4(floor(o.o_depth * 255.0) / 255.0, frac(o.o_depth * 255.0), 1.0, 1.0);
    else if (fu_p.y != 0.0)
        o.o_mv =float4(clamp((128.0 + mv * fu_p.y) / 255.0, 0.0, 1.0), 1.0, 1.0);
    else if (fu_p.w != 0.0)     // section 152: and how far the point was then over how far it is now
        o.o_mv = float4(mv, i.v_was.z > 1e-30 ? i.v_was.z * i.v_z : 1.0, 1.0);
    else
        o.o_mv = float4(mv, 1.0, 1.0);
    return o;
}
