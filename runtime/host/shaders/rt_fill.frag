#version 450
// The traced light into the picture when fewer pixels were traced than the picture has (Ray
// tracing quality, docs/design.md section 76). rt_apply.frag's sum, with the traced pictures read
// between their pixels: each picture pixel takes the traced pixels around it by how near they
// lie, but only those whose eye ray went about as far as this pixel's surface is, so that a
// fighter's light does not run over its outline onto the floor behind. The picture's own depth
// buffer tells how far that is (zs / Z, as ssao.frag reads it). A pixel where nothing is drawn
// keeps its color, and the pass after this one puts the flat parts of the picture back.
layout(location = 0) out vec4 o_col;
layout(set = 2, binding = 0) uniform sampler2D t_color;
layout(set = 2, binding = 1) uniform sampler2D t_light;     // traced: a quarter of the light's ratio
layout(set = 2, binding = 2) uniform sampler2D t_refl;      // traced: the mirrored color times the glass's share; the share
layout(set = 2, binding = 3) uniform sampler2D t_reach;     // traced: how far the eye's ray went; 0: it met nothing;
                                                            // and how far a mirrored point lies; 0: no mirror there
layout(set = 2, binding = 4) uniform sampler2D t_depth;
// section 152, a picture between two frames: where this pixel's point is in the traced pictures (the
// frame's own), less where it is here, in the game's pixels; z: how far it is there over how far here
layout(set = 2, binding = 5) uniform sampler2D t_ahead;
layout(set = 3, binding = 0) uniform FU {
    vec4 proj;          // sx, cx, sy, cy: x = cx + sx X / Z in the game's pixels
    vec4 p;             // render scale, zs, traced pixels a picture pixel across and down
    vec4 q;             // x: not 0: t_ahead is to be read; y: not 0: cam is known
    vec4 cam0, cam1, cam2;      // a point before the frame's eye, before this picture's: (cam.xyz . P) + cam.w each
} fu;
// Section 156: what the water mirrors does not move with the water when the camera does. The mirrored
// scene is the stage once more under the water's plane, and each of its points moves across the picture as
// a point that far off does. t_reach's second number says how far (along the eye's ray, both rays' lengths),
// and fu.cam where a point before the frame's eye is before this picture's: the mirror's color is read at the
// place in the frame from where the mirrored point comes to this pixel. Found in three steps, each from
// where the last one's point landed. The light on the water itself stays the surface's.

// where in the frame (picture pixels) the mirrored point is that this picture has at `here`: begun at
// `x` with a point v far, each step moves x by how far its point misses
vec2 mirror_from(vec2 x, vec2 here, float v, ivec2 size)
{
    for (int i = 0; i < 3; i++) {
        vec2 g = x / fu.p.x;
        vec3 ray = vec3((g.x - fu.proj.y) / fu.proj.x, (g.y - fu.proj.w) / fu.proj.z, 1.0);
        vec3 P = ray * (v / length(ray));
        vec3 H = vec3(dot(fu.cam0.xyz, P) + fu.cam0.w, dot(fu.cam1.xyz, P) + fu.cam1.w, dot(fu.cam2.xyz, P) + fu.cam2.w);
        if (!(H.z > 1e-6))
            break;
        x += here - vec2(fu.proj.y + fu.proj.x * H.x / H.z, fu.proj.w + fu.proj.z * H.y / H.z) * fu.p.x;
        float v2 = texelFetch(t_reach, clamp(ivec2(floor(x * fu.p.zw)), ivec2(0), size - 1), 0).g;
        if (v2 > 0.0)
            v = v2;
    }
    return x;
}

void main()
{
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(t_color, px, 0).rgb;
    o_col = vec4(c, 1.0);
    float zb = texelFetch(t_depth, px, 0).r;
    if (!(zb > 0.0))
        return;
    // how far along its eye ray this pixel's surface is, as the tracer measures it
    vec2 at = vec2(px) + 0.5;
    float deep = 1.0;
    if (fu.q.x != 0.0) {
        vec4 a = texelFetch(t_ahead, px, 0);
        at += a.xy * fu.p.x;
        deep = a.z > 0.0 ? a.z : 1.0;
    }
    zb /= deep;
    vec2 g = at / fu.p.x;
    vec2 e = vec2((g.x - fu.proj.y) / fu.proj.x, (g.y - fu.proj.w) / fu.proj.z);
    float far = fu.p.y / zb * sqrt(1.0 + dot(e, e));
    float tol = 0.04 * far + 0.01;      // rt_filter.comp's measure of "about as far"
    ivec2 size = textureSize(t_light, 0);
    vec2 u = at * fu.p.zw - 0.5;
    ivec2 i0 = ivec2(floor(u));
    vec2 fr = u - vec2(i0);
    vec3 lsum = vec3(0.0);
    vec4 rsum = vec4(0.0);
    float wsum = 0.0, vsum = 0.0, vw = 0.0;
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
            ivec2 q = clamp(i0 + ivec2(x, y), ivec2(0), size - 1);
            vec2 tv = texelFetch(t_reach, q, 0).rg;
            float t = tv.r;
            if (!(t > 0.0) || abs(t - far) > tol)
                continue;
            float w = (x == 0 ? 1.0 - fr.x : fr.x) * (y == 0 ? 1.0 - fr.y : fr.y) + 1e-3;
            lsum += w * texelFetch(t_light, q, 0).rgb;
            rsum += w * texelFetch(t_refl, q, 0);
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
        ivec2 bq = ivec2(-1);
        for (int y = -1; y < 3; y++)
            for (int x = -1; x < 3; x++) {
                ivec2 q = clamp(i0 + ivec2(x, y), ivec2(0), size - 1);
                float t = texelFetch(t_reach, q, 0).r;
                if (t > 0.0 && abs(t - far) < best) {
                    best = abs(t - far);
                    bq = q;
                }
            }
        if (bq.x < 0)
            return;         // nothing traced anywhere near: the game's own light
        lsum = texelFetch(t_light, bq, 0).rgb;
        rsum = texelFetch(t_refl, bq, 0);
        wsum = 1.0;
        vsum = texelFetch(t_reach, bq, 0).g;
        vw = vsum > 0.0 ? 1.0 : 0.0;
    }
    if (fu.q.x != 0.0 && fu.q.y != 0.0 && vw > 0.5 * wsum) {
        // section 156: the mirror's color from where the mirrored point is in the frame, of the traced
        // pixels around that place that show the mirror
        vec2 m = mirror_from(at, vec2(px) + 0.5, vsum / vw, size) * fu.p.zw - 0.5;
        ivec2 m0 = ivec2(floor(m));
        vec2 mf = m - vec2(m0);
        vec4 ms = vec4(0.0);
        float mw = 0.0;
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) {
                ivec2 q = clamp(m0 + ivec2(x, y), ivec2(0), size - 1);
                if (!(texelFetch(t_reach, q, 0).g > 0.0))
                    continue;
                float w = (x == 0 ? 1.0 - mf.x : mf.x) * (y == 0 ? 1.0 - mf.y : mf.y) + 1e-3;
                ms += w * texelFetch(t_refl, q, 0);
                mw += w;
            }
        if (mw > 0.0)
            rsum = ms * (wsum / mw);
    }
    vec3 ratio = lsum / wsum * 4.0;
    vec4 r = rsum / wsum;
    o_col = vec4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
