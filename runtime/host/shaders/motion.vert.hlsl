// motion.vert's twin in DirectX's shader language (docs/design.md section 103).
// Motion vectors (docs/design.md section 117): a triangle of the scene again, at the place
// scene.vert gives it (the same sums, in the same order), with where each vertex was in the frame
// before (view.h, view_gpu_frame.mv): that frame's pixel times its depth before the eye, and that
// depth. The three go across the triangle with the perspective, as texture coordinates do, so that
// a pixel's quotient is where its point of the model was.
cbuffer VU : register(b0, space1) {
    float4 vu_screen;       // target width, height (pixels), depth scale (1 / largest z), 0
    float4 vu_jit;          // x, y: this frame's shift of the 3D scene, in the target's pixels (section 118)
};

struct VIn {
    float3 a_pos : TEXCOORD0;
    float3 a_was : TEXCOORD1;
};

struct VOut {
    float3 v_was : TEXCOORD0;
    noperspective float v_z : TEXCOORD1;
    noperspective float2 v_at : TEXCOORD2;
    precise float4 pos : SV_Position;
};

VOut main(VIn v)
{
    VOut o;
    float w = v.a_pos.z > 1e-30 ? 1.0 / v.a_pos.z : 1.0;
    float2 at = v.a_pos.xy + vu_jit.xy;
    float2 ndc = float2(at.x / vu_screen.x * 2.0 - 1.0, 1.0 - at.y / vu_screen.y * 2.0);
    o.pos = float4(ndc * w, clamp(v.a_pos.z * vu_screen.z, 0.0, 1.0) * w, w);
    o.v_was = v.a_was;
    o.v_z = v.a_pos.z;
    o.v_at = v.a_pos.xy;
    return o;
}
