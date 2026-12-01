#version 450
// A modifier volume's triangle: the target's pixels and z = 1/w; only its
// depth matters (it toggles the stencil where it lies in front)
layout(location = 0) in vec3 a_pos;
layout(set = 1, binding = 0) uniform VU {
    vec4 screen;        // target width, height, depth scale, 0
    vec4 jit;           // x, y: this frame's shift of the 3D scene, in the target's pixels (section 118)
} vu;

void main()
{
    vec2 at = a_pos.xy + vu.jit.xy;
    vec2 ndc = vec2(at.x / vu.screen.x * 2.0 - 1.0, 1.0 - at.y / vu.screen.y * 2.0);
    gl_Position = vec4(ndc, clamp(a_pos.z * vu.screen.z, 0.0, 1.0), 1.0);
}
