#version 450
// Motion vectors (docs/design.md section 117): a triangle of the scene again, at the place scene.vert
// gives it (the same sums, in the same order), with where each vertex was in the frame before
// (view.h, view_gpu_frame.mv): that frame's pixel times its depth before the eye, and that depth.
// The three go across the triangle with the perspective, as texture coordinates do, so that a
// pixel's quotient is where its point of the model was.
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_was;

layout(set = 1, binding = 0) uniform VU {
    vec4 screen;        // target width, height (pixels), depth scale (1 / largest z), 0
    vec4 jit;           // x, y: this frame's shift of the 3D scene, in the target's pixels (section 118)
} vu;

layout(location = 0) out vec3 v_was;
layout(location = 1) noperspective out float v_z;
layout(location = 2) noperspective out vec2 v_at;

void main()
{
    float w = a_pos.z > 1e-30 ? 1.0 / a_pos.z : 1.0;
    vec2 at = a_pos.xy + vu.jit.xy;
    vec2 ndc = vec2(at.x / vu.screen.x * 2.0 - 1.0, 1.0 - at.y / vu.screen.y * 2.0);
    gl_Position = vec4(ndc * w, clamp(a_pos.z * vu.screen.z, 0.0, 1.0) * w, w);
    v_was = a_was;
    v_z = a_pos.z;
    v_at = a_pos.xy;
}
