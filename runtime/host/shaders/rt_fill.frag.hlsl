// rt_fill.frag's twin in DirectX's shader language (docs/design.md section 103).
// The traced light into the picture when fewer pixels were traced than the picture has (Ray
// tracing quality, docs/design.md section 76). rt_apply.frag's sum, with the traced pictures read
// between their pixels: each picture pixel takes the traced pixels around it by how near they
// lie, but only those whose eye ray went about as far as this pixel's surface is, so that a
// fighter's light does not run over its outline onto the floor behind. The picture's own depth
// buffer tells how far that is (zs / Z, as ssao.frag reads it). A pixel where nothing is drawn
// keeps its color, and the pass after this one puts the flat parts of the picture back.
Texture2D<float4> t_color : register(t0, space2);
Texture2D<float4> t_light : register(t1, space2);       // traced: a quarter of the light's ratio
Texture2D<float4> t_refl : register(t2, space2);        // traced: the mirrored color times the glass's share; the share
Texture2D<float4> t_reach : register(t3, space2);       // traced: how far the eye's ray went; 0: it met nothing;
                                                        // and how far a mirrored point lies; 0: no mirror there
Texture2D<float4> t_depth : register(t4, space2);
// section 152, a picture between two frames: where this pixel's point is in the traced pictures (the
// frame's own), less where it is here, in the game's pixels; z: how far it is there over how far here
Texture2D<float4> t_ahead : register(t5, space2);
SamplerState s_color : register(s0, space2);
SamplerState s_light : register(s1, space2);
SamplerState s_refl : register(s2, space2);
SamplerState s_reach : register(s3, space2);
SamplerState s_depth : register(s4, space2);
SamplerState s_ahead : register(s5, space2);
cbuffer FU : register(b0, space3) {
    float4 fu_proj;         // sx, cx, sy, cy: x = cx + sx X / Z in the game's pixels
    float4 fu_p;            // render scale, zs, traced pixels a picture pixel across and down
    float4 fu_q;            // x: not 0: t_ahead is to be read; y: not 0: cam is known
    float4 fu_cam0, fu_cam1, fu_cam2;   // a point before the frame's eye, before this picture's: (cam.xyz . P) + cam.w each
};
// Section 156: what the water mirrors does not move with the water when the camera does. The mirrored
// scene is the stage once more under the water's plane, and each of its points moves across the picture as
// a point that far off does. t_reach's second number says how far (along the eye's ray, both rays' lengths),
// and fu_cam where a point before the frame's eye is before this picture's: the mirror's color is read at the
// place in the frame from where the mirrored point comes to this pixel. Found in three steps, each from
// where the last one's point landed. The light on the water itself stays the surface's.

// where in the frame (picture pixels) the mirrored point is that this picture has at `here`: begun at
// `x` with a point v far, each step moves x by how far its point misses
float2 mirror_from(float2 x, float2 here, float v, int2 size)
{
    for (int i = 0; i < 3; i++) {
        float2 g = x / fu_p.x;
        float3 ray = float3((g.x - fu_proj.y) / fu_proj.x, (g.y - fu_proj.w) / fu_proj.z, 1.0);
        float3 P = ray * (v / length(ray));
        float3 H = float3(dot(fu_cam0.xyz, P) + fu_cam0.w, dot(fu_cam1.xyz, P) + fu_cam1.w, dot(fu_cam2.xyz, P) + fu_cam2.w);
        if (!(H.z > 1e-6))
            break;
        x += here - float2(fu_proj.y + fu_proj.x * H.x / H.z, fu_proj.w + fu_proj.z * H.y / H.z) * fu_p.x;
        float v2 = t_reach.Load(int3(clamp(int2(floor(x * fu_p.zw)), int2(0, 0), size - 1), 0)).g;
        if (v2 > 0.0)
            v = v2;
    }
    return x;
}

float4 main(float4 pos : SV_Position) : SV_Target0
{
    int2 px = int2(pos.xy);
    float3 c = t_color.Load(int3(px, 0)).rgb;
    float4 own = float4(c, 1.0);
    float zb = t_depth.Load(int3(px, 0)).r;
    if (!(zb > 0.0))
        return own;
    // how far along its eye ray this pixel's surface is, as the tracer measures it
    float2 at = float2(px) + 0.5;
    float deep = 1.0;
    if (fu_q.x != 0.0) {
        float4 a = t_ahead.Load(int3(px, 0));
        at += a.xy * fu_p.x;
        deep = a.z > 0.0 ? a.z : 1.0;
    }
    zb /= deep;
    float2 g = at / fu_p.x;
    float2 e = float2((g.x - fu_proj.y) / fu_proj.x, (g.y - fu_proj.w) / fu_proj.z);
    float away = fu_p.y / zb * sqrt(1.0 + dot(e, e));
    float tol = 0.04 * away + 0.01;     // the filter's measure of "about as far"
    uint sw, sh;
    t_light.GetDimensions(sw, sh);
    int2 size = int2(sw, sh);
    float2 u = at * fu_p.zw - 0.5;
    int2 i0 = int2(floor(u));
    float2 fr = u - float2(i0);
    float3 lsum = float3(0, 0, 0);
    float4 rsum = float4(0, 0, 0, 0);
    float wsum = 0.0, vsum = 0.0, vw = 0.0;
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
            int2 q = clamp(i0 + int2(x, y), int2(0, 0), size - 1);
            float2 tv = t_reach.Load(int3(q, 0)).rg;
            float t = tv.r;
            if (!(t > 0.0) || abs(t - away) > tol)
                continue;
            float w = (x == 0 ? 1.0 - fr.x : fr.x) * (y == 0 ? 1.0 - fr.y : fr.y) + 1e-3;
            lsum += w * t_light.Load(int3(q, 0)).rgb;
            rsum += w * t_refl.Load(int3(q, 0));
            wsum += w;
            if (tv.g > 0.0) {
                vsum += w * tv.g;
                vw += w;
            }
        }
    if (wsum == 0.0) {
        // none of the four is of this surface (something thin, or an outline the tracer drew a
        // pixel aside): of the sixteen around, the one whose ray went nearest to as far
        float best = 1e30;
        int2 bq = int2(-1, -1);
        for (int y2 = -1; y2 < 3; y2++)
            for (int x2 = -1; x2 < 3; x2++) {
                int2 q = clamp(i0 + int2(x2, y2), int2(0, 0), size - 1);
                float t = t_reach.Load(int3(q, 0)).r;
                if (t > 0.0 && abs(t - away) < best) {
                    best = abs(t - away);
                    bq = q;
                }
            }
        if (bq.x < 0)
            return own;     // nothing traced anywhere near: the game's own light
        lsum = t_light.Load(int3(bq, 0)).rgb;
        rsum = t_refl.Load(int3(bq, 0));
        wsum = 1.0;
        vsum = t_reach.Load(int3(bq, 0)).g;
        vw = vsum > 0.0 ? 1.0 : 0.0;
    }
    if (fu_q.x != 0.0 && fu_q.y != 0.0 && vw > 0.5 * wsum) {
        // section 156: the mirror's color from where the mirrored point is in the frame, of the traced
        // pixels around that place that show the mirror
        float2 m = mirror_from(at, float2(px) + 0.5, vsum / vw, size) * fu_p.zw - 0.5;
        int2 m0 = int2(floor(m));
        float2 mf = m - float2(m0);
        float4 ms = float4(0, 0, 0, 0);
        float mw = 0.0;
        for (int y3 = 0; y3 < 2; y3++)
            for (int x3 = 0; x3 < 2; x3++) {
                int2 q = clamp(m0 + int2(x3, y3), int2(0, 0), size - 1);
                if (!(t_reach.Load(int3(q, 0)).g > 0.0))
                    continue;
                float w = (x3 == 0 ? 1.0 - mf.x : mf.x) * (y3 == 0 ? 1.0 - mf.y : mf.y) + 1e-3;
                ms += w * t_refl.Load(int3(q, 0));
                mw += w;
            }
        if (mw > 0.0)
            rsum = ms * (wsum / mw);
    }
    float3 ratio = lsum / wsum * 4.0;
    float4 r = rsum / wsum;
    return float4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
