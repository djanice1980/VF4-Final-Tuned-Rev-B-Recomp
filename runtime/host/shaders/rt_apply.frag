#version 450
// The traced light into the picture, where the stencil says the 3D scene is
// (docs/design.md section 74): the picture's color times the light's ratio
// (rt_light.comp's first output, a quarter of the ratio in 10 bits a
// channel), less the glass's share, plus what the glass mirrors (its second
// output: the mirrored color times the share, and the share).
// Section 152: in a picture between two frames the traced pictures are the
// frame's own, and a pixel takes the light of where its point is in them
// (t_ahead: that place less this one, in the game's pixels).
layout(location = 0) out vec4 o_col;
layout(set = 2, binding = 0) uniform sampler2D t_color;
layout(set = 2, binding = 1) uniform sampler2D t_light;
layout(set = 2, binding = 2) uniform sampler2D t_refl;
layout(set = 2, binding = 3) uniform sampler2D t_ahead;
layout(set = 2, binding = 4) uniform sampler2D t_reach;     // traced, read only with t_ahead: g: how far a mirrored point lies; 0: no mirror
layout(set = 3, binding = 0) uniform FU {
    vec4 p;             // picture pixels a game pixel where t_ahead is to be read; 0: the pixel's own place;
                        // y: not 0: cam is known
    vec4 proj;          // sx, cx, sy, cy: x = cx + sx X / Z in the game's pixels
    vec4 cam0, cam1, cam2;      // a point before the frame's eye, before this picture's: (cam.xyz . P) + cam.w each
} fu;
// Section 156: what the water mirrors does not move with the water when the camera does. The mirrored
// scene is the stage once more under the water's plane, and each of its points moves across the picture as
// a point that far off does. t_reach's second number says how far (along the eye's ray, both rays' lengths),
// and fu.cam where a point before the frame's eye is before this picture's: the mirror's color is read at the
// place in the frame from where the mirrored point comes to this pixel. Found in three steps, each from
// where the last one's point landed. The light on the water itself stays the surface's.

void main()
{
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(t_color, px, 0).rgb;
    ivec2 q = px;
    if (fu.p.x != 0.0)
        q = clamp(px + ivec2(round(texelFetch(t_ahead, px, 0).xy * fu.p.x)), ivec2(0), textureSize(t_light, 0) - 1);
    vec3 ratio = texelFetch(t_light, q, 0).rgb * 4.0;
    vec4 r = texelFetch(t_refl, q, 0);
    float v = fu.p.x != 0.0 && fu.p.y != 0.0 ? texelFetch(t_reach, q, 0).g : 0.0;
    if (v > 0.0) {
        ivec2 size = textureSize(t_light, 0);
        vec2 x = vec2(q) + 0.5, here = vec2(px) + 0.5;
        for (int i = 0; i < 3; i++) {
            vec2 g = x / fu.p.x;
            vec3 ray = vec3((g.x - fu.proj.y) / fu.proj.x, (g.y - fu.proj.w) / fu.proj.z, 1.0);
            vec3 P = ray * (v / length(ray));
            vec3 H = vec3(dot(fu.cam0.xyz, P) + fu.cam0.w, dot(fu.cam1.xyz, P) + fu.cam1.w, dot(fu.cam2.xyz, P) + fu.cam2.w);
            if (!(H.z > 1e-6))
                break;
            x += here - vec2(fu.proj.y + fu.proj.x * H.x / H.z, fu.proj.w + fu.proj.z * H.y / H.z) * fu.p.x;
            float v2 = texelFetch(t_reach, clamp(ivec2(floor(x)), ivec2(0), size - 1), 0).g;
            if (v2 > 0.0)
                v = v2;
        }
        ivec2 m = clamp(ivec2(floor(x)), ivec2(0), size - 1);
        if (texelFetch(t_reach, m, 0).g > 0.0)
            r = texelFetch(t_refl, m, 0);
    }
    o_col = vec4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
