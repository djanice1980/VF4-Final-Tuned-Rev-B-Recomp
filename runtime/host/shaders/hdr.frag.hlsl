// hdr.frag's twin in DirectX's shader language (docs/design.md section 103).
// The finished picture, as the window shows it, for an HDR screen (docs/design.md section 182): its
// 8-bit colors become light (a power of 2.2, as an SDR screen shows them), and full white is put at
// the paper white the player chose. k.y 0: scRGB (linear, 1.0 is 80 nits). k.y 1: HDR10 (the wider
// primaries, then the PQ curve of 10,000 nits).
Texture2D<float4> t_color : register(t0, space2);
SamplerState s_color : register(s0, space2);
cbuffer FU : register(b0, space3) {
    float4 k;           // paper white in nits; 1 for HDR10; the peak, in whites (section 184); 1: the boost
    float4 r;           // section 186: as hdr.frag
    float4 m;
};

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float3 c = t_color.Load(int3(int2(pos.xy), 0)).rgb;
    // Section 184: a float picture has colors over white. The color shown is the 8-bit picture's (each color
    // held to white, so that a yellow stays that yellow), made brighter by as much as the light of the unheld
    // color is more than its own. That gain rises toward the peak and never passes it: from 1 on,
    // 1 + (P - 1)(1 - exp(-(g - 1) / (P - 1))), which leaves 1 with the slope 1
    float3 lin = pow(saturate(c), 2.2);
    float top = max(c.r, max(c.g, c.b));
    if (k.w > 0.5) {
        // Section 186: as hdr.frag
        float pk = max(k.z, 1.001);
        float2 p = pos.xy;
        if (m.x > 1.0 && !(p.x >= r.x && p.x < r.z && p.y >= r.y && p.y < r.w)) {
            float x = saturate((max(lin.r, max(lin.g, lin.b)) - 0.25) / 0.75);
            c *= pow(1.0 + (m.x - 1.0) * x * x * x, 1.0 / 2.2);
            top = max(c.r, max(c.g, c.b));
        }
        if (top > 1.0) {
            float g = pow(top, 2.2);
            lin = pow(max(c, 0.0) / top, 2.2) * (1.0 + (pk - 1.0) * (1.0 - exp(-(g - 1.0) / (pk - 1.0))));
        }
    } else if (top > 1.0) {
        const float3 lum = float3(0.2126, 0.7152, 0.0722);
        float held = dot(lum, lin);
        float g = held > 1e-6 ? dot(lum, pow(max(c, 0.0), 2.2)) / held : 1.0;
        float pk = max(k.z, 1.001);
        lin *= 1.0 + (pk - 1.0) * (1.0 - exp(-(max(g, 1.0) - 1.0) / (pk - 1.0)));
    }
    if (k.y > 0.5) {
        float3 w = float3(dot(float3(0.6274, 0.3293, 0.0433), lin), dot(float3(0.0691, 0.9195, 0.0114), lin),
                          dot(float3(0.0164, 0.0880, 0.8956), lin));
        float3 n = saturate(w * (k.x / 10000.0));
        float3 p = pow(n, 0.1593017578125);
        return float4(pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375), 1.0);
    }
    return float4(lin * (k.x / 80.0), 1.0);
}
