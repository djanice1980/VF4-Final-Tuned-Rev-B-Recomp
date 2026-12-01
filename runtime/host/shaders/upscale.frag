#version 450
// A picture drawn smaller, onto the target the size it is shown at (docs/design.md section 119): each
// pixel takes the smaller picture where it lies, between its four texels (the sampler's doing). This
// is the place an upscaler's work goes; the 2D layer is drawn over what this leaves.
layout(location = 0) out vec4 o_col;
layout(set = 2, binding = 0) uniform sampler2D t_color;
layout(set = 3, binding = 0) uniform FU {
    vec4 p;             // 1 over the target's width and height
} fu;

void main()
{
    o_col = vec4(textureLod(t_color, gl_FragCoord.xy * fu.p.xy, 0.0).rgb, 1.0);
}
