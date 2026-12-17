// hdr.frag's twin in DirectX's shader language (docs/design.md section 103).
// The finished picture, as the window shows it, for an HDR screen (docs/design.md section 182): its
// 8-bit colors become light (a power of 2.2, as an SDR screen shows them), and full white is put at
// the paper white the player chose. k.y 0: scRGB (linear, 1.0 is 80 nits). k.y 1: HDR10 (the wider
// primaries, then the PQ curve of 10,000 nits).
Texture2D<float4> t_color : register(t0, space2);
SamplerState s_color : register(s0, space2);
cbuffer FU : register(b0, space3) {
    float4 k;           // paper white in nits; 1 for HDR10
};

float4 main(float4 pos : SV_Position) : SV_Target0
{
    float3 c = t_color.Load(int3(int2(pos.xy), 0)).rgb;
    float3 lin = pow(max(c, 0.0), 2.2);
    if (k.y > 0.5) {
        float3 w = float3(dot(float3(0.6274, 0.3293, 0.0433), lin), dot(float3(0.0691, 0.9195, 0.0114), lin),
                          dot(float3(0.0164, 0.0880, 0.8956), lin));
        float3 n = saturate(w * (k.x / 10000.0));
        float3 p = pow(n, 0.1593017578125);
        return float4(pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), 78.84375), 1.0);
    }
    return float4(lin * (k.x / 80.0), 1.0);
}
