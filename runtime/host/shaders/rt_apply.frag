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
layout(set = 3, binding = 0) uniform FU {
    vec4 p;             // picture pixels a game pixel where t_ahead is to be read; 0: the pixel's own place
} fu;

void main()
{
    ivec2 px = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(t_color, px, 0).rgb;
    ivec2 q = px;
    if (fu.p.x != 0.0)
        q = clamp(px + ivec2(round(texelFetch(t_ahead, px, 0).xy * fu.p.x)), ivec2(0), textureSize(t_light, 0) - 1);
    vec3 ratio = texelFetch(t_light, q, 0).rgb * 4.0;
    vec4 r = texelFetch(t_refl, q, 0);
    o_col = vec4(c * ratio * (1.0 - r.a) + r.rgb, 1.0);
}
