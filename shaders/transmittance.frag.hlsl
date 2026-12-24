#include "atmosphere.hlsli"

cbuffer Target : register(b0, space3)
{
    float4 target_size; // pixels
};

float4 main(float4 frag_pos : SV_Position) : SV_Target0
{
    const float2 uv = frag_pos.xy / target_size.xy;
    float r, mu;
    transmittance_r_mu(uv, r, mu);
    const float3 o = float3(0.0, 0.0, r);
    const float3 d = float3(sqrt(1.0 - mu * mu), 0.0, mu);
    const float len = ray_sphere(o, d, kTop);
    const int kSteps = 40;
    float3 depth = splat3(0.0);
    for (int i = 0; i < kSteps; ++i) {
        const float t = (float(i) + 0.5) / kSteps * len;
        depth += medium_at(length(o + d * t)).extinction * (len / kSteps);
    }
    return float4(exp(-depth), 1.0);
}
