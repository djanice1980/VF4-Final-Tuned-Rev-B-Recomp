#version 450
// The finished picture, as the window shows it, for an HDR screen (docs/design.md section 182): its
// 8-bit colors become light (a power of 2.2, as an SDR screen shows them), and full white is put at
// the paper white the player chose. k.y 0: scRGB (linear, 1.0 is 80 nits). k.y 1: HDR10 (the wider
// primaries, then the PQ curve of 10,000 nits).
layout(location = 0) out vec4 o_col;
layout(set = 2, binding = 0) uniform sampler2D t_color;
layout(set = 3, binding = 0) uniform FU {
    vec4 k;             // paper white in nits; 1 for HDR10; the peak, in whites (section 184)
} fu;

void main()
{
    vec3 c = texelFetch(t_color, ivec2(gl_FragCoord.xy), 0).rgb;
    // Section 184: a float picture has colors over white. The color shown is the 8-bit picture's (each color
    // held to white, so that a yellow stays that yellow), made brighter by as much as the light of the unheld
    // color is more than its own. That gain rises toward the peak and never passes it: from 1 on,
    // 1 + (P - 1)(1 - exp(-(g - 1) / (P - 1))), which leaves 1 with the slope 1
    vec3 lin = pow(clamp(c, vec3(0.0), vec3(1.0)), vec3(2.2));
    if (max(c.r, max(c.g, c.b)) > 1.0) {
        const vec3 lum = vec3(0.2126, 0.7152, 0.0722);
        float held = dot(lum, lin);
        float g = held > 1e-6 ? dot(lum, pow(max(c, vec3(0.0)), vec3(2.2))) / held : 1.0;
        float pk = max(fu.k.z, 1.001);
        lin *= 1.0 + (pk - 1.0) * (1.0 - exp(-(max(g, 1.0) - 1.0) / (pk - 1.0)));
    }
    if (fu.k.y > 0.5) {
        const mat3 wide = mat3(0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956);
        vec3 n = clamp(wide * lin * (fu.k.x / 10000.0), 0.0, 1.0);
        vec3 p = pow(n, vec3(0.1593017578125));
        o_col = vec4(pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), vec3(78.84375)), 1.0);
    } else {
        o_col = vec4(lin * (fu.k.x / 80.0), 1.0);
    }
}
