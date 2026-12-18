#version 450
// A pixel of a scene's triangle, by the software rasterizer's rules
// (runtime/machine/view.c, raster()): the user clip, the texture (its own
// wrap, mirror and clamp, nearest or four texels, the mip-map level, bump
// maps), the shading instruction, the offset color, the alpha test of the
// punch-through list, the fog of the table or of the vertex. The colors keep
// their fractions through the sum and are rounded once, by the picture's own
// 8 bits (docs/design.md section 95).
layout(location = 0) in vec4 v_col;
layout(location = 1) in vec4 v_ofs;
layout(location = 2) in vec2 v_uv;
layout(location = 3) noperspective in float v_z;
layout(location = 4) flat in uint v_state;
layout(location = 5) flat in vec4 v_rect;       // a sprite's own texture coordinates (x above z: not a sprite)
layout(location = 0) out vec4 o_col;

struct State {
    uint pcw, isp, tsp, tcw;
    uint tex_at, tex_w, tex_h, tex_levels;
    ivec4 clip;
    uvec4 pad;          // x: 1 + the target picture the texture is (0: the arena's); y: its columns beyond each side
                        // z, w (section 153): w not 0: mixed with the texture at z in the arena, w / 65535 of this one
};
// the pictures of the passes into textures (docs/design.md section 78: a stage's reflection in
// its water), drawn before this pass
layout(set = 2, binding = 0) uniform sampler2D t_pass0;
layout(set = 2, binding = 1) uniform sampler2D t_pass1;
layout(set = 2, binding = 2) uniform sampler2D t_pass2;
layout(set = 2, binding = 3) uniform sampler2D t_pass3;
// Section 166: the translucent list in each pixel's own order, by layers from the back. p1.w's low
// four bits say which pass this is: 0 none of it; 1 a layer is looked for (the farthest piece that
// is nearer than the layer before, by a depth buffer of the layer's own: the solid scene's depth
// is read here and the polygon's own test done by hand); 2 the layer is drawn (the depth buffer
// lets through what lies at the layer's depth); 3 what is nearer than the last layer, in the
// triangles' order. Bit 4: no layer before this one.
layout(set = 2, binding = 4) uniform sampler2D t_solid;
layout(set = 2, binding = 5) uniform sampler2D t_peel;
layout(std430, set = 2, binding = 6) readonly buffer States { State st[]; };
layout(std430, set = 2, binding = 7) readonly buffer Texels { uint tx[]; };

layout(set = 3, binding = 0) uniform FU {
    vec4 p0;            // render scale, alpha reference, fog density, list (0 opaque, 1 punch-through, 2 translucent)
    uvec4 p1;           // fog on, fog color (table), fog color (vertex), the layers' pass (section 166)
    uvec4 fog[33];      // the fog table, 129 steps of 0..255
    vec4 p2;            // section 186 (HDR boost): full white's light, in whites, for the 2D layer, the stage,
                        // the fighters (1 or less: as it is); w not 0: the boost is in use
} fu;

const float PI = 3.14159265358979;
const float TRI_LOD_UP = 1.0;   // view.c's TRI_LOD_UP (docs/design.md section 106)

int tex_at(int t, int size, bool clampit, bool flip)
{
    if (clampit)
        return clamp(t, 0, size - 1);
    if (flip && (t & size) != 0)
        return ~t & (size - 1);
    return t & (size - 1);
}

// which target picture the texture is (0: none), and how far past each side its u may go
uint pass_k;
int pass_ox;

// u: as tex_at, but where a target picture has columns beyond the texture's sides (the wide screen)
// a clamped coordinate may go that far
int tex_at_u(int t, int size, bool clampit, bool flip)
{
    if (pass_k != 0u && clampit)
        return clamp(t, -pass_ox, size - 1 + pass_ox);
    return tex_at(t, size, clampit, flip);
}

vec4 texel(uint at, int w, int x, int y)
{
    if (pass_k != 0u) {
        // a pixel of the pass, as texture memory would hold it and the texture's decoder give it
        // back (view.c: target_store's 5, 6 and 5 bits, texel16's widening), opaque
        ivec2 p = ivec2(x + pass_ox, y);
        vec3 f = pass_k == 1u ? texelFetch(t_pass0, p, 0).rgb : pass_k == 2u ? texelFetch(t_pass1, p, 0).rgb
               : pass_k == 3u ? texelFetch(t_pass2, p, 0).rgb : texelFetch(t_pass3, p, 0).rgb;
        ivec3 q = ivec3(f * 255.0 + 0.5);
        q = ivec3(q.r >> 3, q.g >> 2, q.b >> 3);
        return vec4(float(q.r << 3 | q.r >> 2), float(q.g << 2 | q.g >> 4), float(q.b << 3 | q.b >> 2), 255.0);
    }
    uint c = tx[at + uint(y * w + x)];
    return vec4(float(c >> 16 & 255u), float(c >> 8 & 255u), float(c & 255u), float(c >> 24));
}

uint fog_step(uint i)
{
    return fu.fog[i >> 2][i & 3u];
}

float fog_at(float z)
{
    float s = z * fu.p0.z;
    if (!(s > 1.0))
        s = 1.0;
    else if (s > 255.9999)
        s = 255.9999;
    uint b = floatBitsToUint(s);
    uint i = (b >> 19) - (127u << 4), fr = b >> 11 & 255u;
    return float((fog_step(i) * (256u - fr) + fog_step(i + 1u) * fr) >> 8);
}

vec3 rgb_of(uint c)
{
    return vec3(float(c >> 16 & 255u), float(c >> 8 & 255u), float(c & 255u));
}

void main()
{
    State s = st[v_state];
    float scale = fu.p0.x;
    uint list = uint(fu.p0.w);
    // the derivatives first, where every pixel of the quad still runs. The fine kind by name
    // (each pixel's own difference to its neighbor): left to the driver, Vulkan's and DirectX's
    // took different kinds, and a texture's level changed a pixel apart (docs/design.md section
    // 103). It is the kind the driver this was made on took by itself
    vec2 dx = dFdxFine(v_uv), dy = dFdyFine(v_uv);

    uint clip_mode = s.pcw >> 16 & 3u;
    if (clip_mode >= 2u) {
        ivec2 p = ivec2(floor(gl_FragCoord.xy / scale));
        bool inside = p.x >= s.clip.x && p.x <= s.clip.z && p.y >= s.clip.y && p.y <= s.clip.w;
        if (inside != (clip_mode == 2u))
            discard;
    }
    uint tsp = s.tsp;
    uint peel = fu.p1.w & 15u;
    if (peel != 0u) {
        ivec2 q = ivec2(gl_FragCoord.xy);
        float z = gl_FragCoord.z;
        if (peel != 3u) {
            // (a tri-linear filter's second pass comes at the first pass's own depth: view.c, gpu_tri)
            uint dm = s.isp >> 29;
            if ((tsp >> 13 & 3u) == 3u && (tsp >> 8 & 15u) != 0u && s.tex_levels > 1u && (s.tcw >> 27 & 7u) != 4u)
                dm |= 2u;
            float zs = texelFetch(t_solid, q, 0).r;
            if (!(((dm & 4u) != 0u && z > zs) || ((dm & 2u) != 0u && z == zs) || ((dm & 1u) != 0u && z < zs)))
                discard;
        }
        if (peel != 2u && (fu.p1.w & 16u) == 0u && !(z > texelFetch(t_peel, q, 0).r))
            discard;
    }
    // the vertex's colors with 8 more bits below the point, as raster() carries them
    vec4 vc = clamp(floor(v_col * 256.0 + 0.5) / 256.0, 0.0, 255.0);
    vec3 c = vc.rgb;
    float ia = (tsp >> 20 & 1u) != 0u ? vc.a : 255.0;
    bool textured = s.tex_w != 0u;
    bool bump = textured && (s.tcw >> 27 & 7u) == 4u;
    bool has_ofs = (s.pcw >> 2 & 1u) != 0u && textured;
    // section 184: p1.w bit 8: the pictures are floats, and what the offset color adds over full is kept
    bool bright = (fu.p1.w & 256u) != 0u;
    vec4 ofs = clamp(floor(v_ofs * 256.0 + 0.5) / 256.0, 0.0, bright ? 1020.0 : 255.0);
    pass_k = s.pad.x;
    pass_ox = int(s.pad.y);
    if (textured) {
        int tw0 = int(s.tex_w), th0 = int(s.tex_h);
        bool clamp_u = (tsp >> 16 & 1u) != 0u, clamp_v = (tsp >> 15 & 1u) != 0u;
        bool flip_u = (tsp >> 18 & 1u) != 0u, flip_v = (tsp >> 17 & 1u) != 0u;
        // the mip-map level: by how many texels a pixel covers, times the polygon's adjustment
        int lv = 0;
        float dadj = float(tsp >> 8 & 15u) * 0.25;
        int maxl = dadj == 0.0 ? 0 : int(s.tex_levels) - 1;
        // The chip's tri-linear filter comes in two passes, filter word 2 and then 3 (docs/design.md
        // section 106): each draws one mip level by its share of the pixel's level of detail, the
        // first the level below times (1 - f), the second the level above times f. The two levels
        // lie TRI_LOD_UP above the level of detail (view.c has the number, and why).
        uint filt = tsp >> 13 & 3u;
        float share = 1.0;
        if (maxl > 0) {
            vec2 sz = vec2(tw0, th0);
            vec2 ax = dx * sz, ay = dy * sz;
            float r2 = max(dot(ax, ax), dot(ay, ay)) * dadj * dadj;
            if (r2 > 2.0)
                lv = min(int((floatBitsToUint(r2) >> 23) - 126u) >> 1, maxl);
            if (filt >= 2u && !bump) {
                float lam = clamp(0.5 * log2(max(r2, 1e-12)) + TRI_LOD_UP, 0.0, float(maxl));
                int n = int(lam);
                float fr = lam - float(n);
                lv = filt == 3u ? min(n + 1, maxl) : n;
                share = filt == 3u ? fr : 1.0 - fr;
            }
        }
        uint at = s.tex_at;
        for (int l = 0; l < lv; l++)
            at += uint((tw0 >> l) * (th0 >> l));
        int tw = tw0 >> lv, th = th0 >> lv;
        // Section 153: a texture changed for another (a pond's ripples) is mixed with the one the
        // polygons had before: the texel of that one too, from its place in the arena.
        vec4 t = vec4(0.0, 0.0, 0.0, 0.0), t_now = t;
        uint at_now = at;
        int fades = s.pad.w != 0u ? 2 : 1;
        for (int fi = 0; fi < fades; fi++) {
        if (fi == 1) {
            t_now = t;
            at = s.pad.z + (at_now - s.tex_at);
        }
        if ((tsp >> 13 & 3u) != 0u && !bump) {
            // A sprite on a picture larger than the game's: the four texels are its own (docs/design.md
            // section 104). At the game's own size a sprite's pixels lie on its texels' middles, and
            // the texel beyond its edge (the next picture of the same page) counts for nothing;
            // between the middles it would shine in at the edge.
            vec2 uv = v_uv;
            if (v_rect.z >= v_rect.x && scale > 1.0) {
                vec2 h = 0.5 / vec2(tw, th), lo = v_rect.xy + h, hi = v_rect.zw - h;
                if (lo.x > hi.x) lo.x = hi.x = 0.5 * (v_rect.x + v_rect.z);
                if (lo.y > hi.y) lo.y = hi.y = 0.5 * (v_rect.y + v_rect.w);
                uv = clamp(uv, lo, hi);
            }
            float fu_ = uv.x * float(tw) + 16383.5, fv = uv.y * float(th) + 16383.5;
            int ix = int(fu_), iy = int(fv);
            float wx = floor((fu_ - float(ix)) * 256.0) / 256.0, wy = floor((fv - float(iy)) * 256.0) / 256.0;
            int x0 = tex_at_u(ix - 16384, tw, clamp_u, flip_u), x1 = tex_at_u(ix - 16383, tw, clamp_u, flip_u);
            int y0 = tex_at(iy - 16384, th, clamp_v, flip_v), y1 = tex_at(iy - 16383, th, clamp_v, flip_v);
            vec4 top = mix(texel(at, tw, x0, y0), texel(at, tw, x1, y0), wx);
            vec4 bot = mix(texel(at, tw, x0, y1), texel(at, tw, x1, y1), wx);
            t = mix(top, bot, wy);
        } else {
            int ix = int(v_uv.x * float(tw) + 16384.0) - 16384, iy = int(v_uv.y * float(th) + 16384.0) - 16384;
            t = texel(at, tw, tex_at_u(ix, tw, clamp_u, flip_u), tex_at(iy, th, clamp_v, flip_v));
        }
        }
        if (fades == 2)
            t = mix(t, t_now, float(s.pad.w) / 65535.0);
        at = at_now;
        t *= share;     // a tri-linear pass's share (1: any other polygon)
        if (bump) {
            // the texel is two angles, the offset color the light: K1 + K2 sin S + K3 cos S cos (R - Q)
            float s_ang = t.g * (PI / 2.0 / 256.0), r_ang = t.b * (2.0 * PI / 256.0);
            float k1 = ofs.a / 255.0, k2 = ofs.r / 255.0, k3 = ofs.g / 255.0, q = ofs.b * (2.0 * PI / 256.0);
            float v = clamp((k1 + k2 * sin(s_ang) + k3 * cos(s_ang) * cos(r_ang - q)) * 255.0, 0.0, 255.0);
            t = vec4(v);
        }
        float ta = (tsp >> 19 & 1u) != 0u ? 255.0 : t.a;
        uint shade = tsp >> 6 & 3u;
        if ((shade & 1u) != 0u) {
            c = t.rgb * c / 255.0;
            ia = shade == 1u ? ta : ta * ia / 255.0;
        } else if (shade == 0u) {
            c = t.rgb;
            ia = ta;
        } else {
            float k = ta / 255.0;
            c = t.rgb * k + c * (1.0 - k);
        }
        if (has_ofs && !bump)
            c = bright ? c + ofs.rgb : min(c + ofs.rgb, vec3(255.0));
    }
    if (list == 1u && ia < fu.p0.y)
        discard;
    // (a piece that would leave the pixel as it is makes no layer)
    if (peel == 1u && ia < 0.5 && tsp >> 29 == 4u && (tsp >> 26 & 7u) == 5u)
        discard;
    uint fog_mode = tsp >> 22 & 3u;
    if (fu.p1.x != 0u && (fog_mode == 0u || fog_mode == 3u)) {
        float f = fog_at(v_z);
        vec3 fc = rgb_of(fu.p1.y);
        if (fog_mode == 3u) {
            c = fc;
            ia = f;
        } else if (f > 0.0) {
            f += floor(f / 128.0);
            c = c + (fc - c) * f / 256.0;
        }
    } else if (fog_mode == 1u && has_ofs) {
        float f = floor(ofs.a);
        f = f >= 255.0 ? 256.0 : f + floor(f / 128.0);
        c = c + (rgb_of(fu.p1.z) - c) * f / 256.0;
    }
    // Section 186 (HDR boost): the bright of what this piece is, made brighter. The color goes out as the
    // 8-bit picture's (each color held to white) times a factor for all three, so that its hue is kept:
    // what the game adds over white (section 184) becomes such a factor here too, and hdr.frag reads the
    // picture so while the boost is in use. Not a piece whose color is a factor of the picture's (a blend
    // by the other color). The lift: none below a quarter of full light (by the brightest of the three
    // colors, so that a blue sky counts), then as a cube up to p2's number at full white
    if (fu.p2.w != 0.0 && !(list == 2u && ((tsp >> 29 & 6u) == 2u || (tsp >> 26 & 6u) == 2u))) {
        uint cls = s.pcw >> 8 & 3u;
        // a fighter's: a model's piece that does not take the game's shadows (seen on the 16 stages: the
        // fighters whole, their reflections in a floor, and a little of some stages: marks on a floor)
        float k = cls == 0u ? fu.p2.x : (s.pcw >> 7 & 1u) == 0u ? fu.p2.z : fu.p2.y;
        const vec3 lum = vec3(0.2126, 0.7152, 0.0722);
        vec3 h = clamp(c, vec3(0.0), vec3(255.0)) / 255.0;
        vec3 hl = pow(h, vec3(2.2));
        float g = 1.0;
        if (max(c.r, max(c.g, c.b)) > 255.0) {
            float held = dot(lum, hl);
            if (held > 1e-6)
                g = max(dot(lum, pow(max(c, vec3(0.0)) / 255.0, vec3(2.2))) / held, 1.0);
        }
        if (k > 1.0) {
            float x = clamp((max(hl.r, max(hl.g, hl.b)) - 0.25) / 0.75, 0.0, 1.0);
            g *= 1.0 + (k - 1.0) * x * x * x;
        }
        c = h * (pow(g, 1.0 / 2.2) * 255.0);
    }
    o_col = vec4(c, ia) / 255.0;
}
