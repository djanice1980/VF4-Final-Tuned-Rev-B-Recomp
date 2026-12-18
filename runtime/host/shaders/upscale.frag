#version 450
// A picture drawn smaller, onto the target the size it is shown at (docs/design.md section 119): each
// pixel takes the smaller picture where it lies, between its four texels (the sampler's doing). This
// is the place an upscaler's work goes; the 2D layer is drawn over what this leaves.
//
// Section 184: an upscaler takes colors of 0 to 1, and a float picture has colors over white. p.z 1: the
// picture is written for the upscaler, each color as it is up to 0.75 and what is over that folded into
// the rest: 0.75 + 0.25 x / (x + 0.25) for x over 0.75, which leaves 0.75 with the slope 1 and never comes
// to 1. p.z 2: the upscaler's picture is unfolded again (held under 0.97 of the fold's room, which is 8.8
// whites: an upscaler's sharpening may write a little over what it was given).
layout(location = 0) out vec4 o_col;
layout(set = 2, binding = 0) uniform sampler2D t_color;
layout(set = 3, binding = 0) uniform FU {
    vec4 p;             // 1 over the target's width and height; z: 0 as it is, 1 folded, 2 unfolded
} fu;

void main()
{
    vec3 c = textureLod(t_color, gl_FragCoord.xy * fu.p.xy, 0.0).rgb;
    if (fu.p.z == 1.0) {
        vec3 x = max(c - 0.75, vec3(0.0));
        c = min(c, vec3(0.75)) + 0.25 * x / (x + 0.25);
    } else if (fu.p.z == 2.0) {
        vec3 y = clamp((c - 0.75) * 4.0, vec3(0.0), vec3(0.97));
        c = min(c, vec3(0.75)) + 0.25 * y / (1.0 - y);
    }
    o_col = vec4(c, 1.0);
}
