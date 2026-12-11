#version 450
// Motion vectors (docs/design.md section 117): for the pixels where this triangle is what the
// depth buffer holds (the scene's solid lists are drawn; a pixel a punch-through polygon left open
// holds what lies behind it, and is that one's), how far its point of the model has come since the
// frame before: where it was, less where it is, in the game's pixels.
layout(location = 0) in vec3 v_was;
layout(location = 1) noperspective in float v_z;
layout(location = 2) noperspective in vec2 v_at;

layout(location = 0) out vec4 o_mv;
// the same pixel's depth as an upscaler can lay one frame's against the next's (section 118): the
// depth buffer's own is scaled by each frame's largest z. 1 at the nearest the game draws, 0 far off
layout(location = 1) out float o_depth;

layout(set = 2, binding = 0) uniform sampler2D t_depth;
layout(set = 3, binding = 0) uniform FU {
    vec4 p;             // depth scale (1 / largest z); for a test's picture: steps of 255 a pixel (0: the numbers);
                        // the second target's depth scale, the same every frame
} fu;

void main()
{
    // the depth scene.vert gave this point, against what was kept: the same to a few parts in a
    // hundred thousand (two shaders' sums, and a depth buffer of 24 bits)
    float kept = texelFetch(t_depth, ivec2(gl_FragCoord.xy), 0).r;
    float mine = clamp(v_z * fu.p.x, 0.0, 1.0);
    if (abs(kept - mine) > kept * 3e-5 + 2e-7)
        discard;
    o_depth = clamp(v_z * fu.p.z, 0.0, 1.0);
    vec2 mv = v_was.z > 1e-30 ? v_was.xy / v_was.z - v_at : vec2(0.0);
    if (fu.p.y < 0.0)           // a test's picture of the depth: red its 256ths, green what is left of one
        o_mv = vec4(floor(o_depth * 255.0) / 255.0, fract(o_depth * 255.0), 1.0, 1.0);
    else if (fu.p.y != 0.0)
        o_mv =vec4(clamp((128.0 + mv * fu.p.y) / 255.0, 0.0, 1.0), 1.0, 1.0);
    else if (fu.p.w != 0.0)     // section 152: and how far the point was then over how far it is now
        o_mv = vec4(mv, v_was.z > 1e-30 ? v_was.z * v_z : 1.0, 1.0);
    else
        o_mv = vec4(mv, 1.0, 1.0);
}
