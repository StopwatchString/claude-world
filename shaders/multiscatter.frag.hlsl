#include "atmosphere.hlsli"

Texture2D<float4> transmittance_tex : register(t0, space2);
SamplerState transmittance_smp : register(s0, space2);

cbuffer Target : register(b0, space3)
{
    float4 target_size; // pixels
};

float3 sun_transmittance(float r, float mu)
{
    return transmittance_tex.SampleLevel(transmittance_smp, transmittance_uv(r, mu), 0.0).rgb;
}

// Second-order scattering with an isotropic phase, summed as a geometric
// series to approximate all higher orders (Hillaire 2020, section 5.5).
float4 main(float4 frag_pos : SV_Position) : SV_Target0
{
    const float2 uv = frag_pos.xy / target_size.xy;
    const float mu_s = uv.x * 2.0 - 1.0;
    const float r = kBottom + max(uv.y * (kTop - kBottom), 0.01);
    const float3 o = float3(0.0, 0.0, r);
    const float3 sun = float3(sqrt(1.0 - mu_s * mu_s), 0.0, mu_s);
    const float iso = 1.0 / (4.0 * kPi);

    float3 l2 = splat3(0.0);
    float3 fms = splat3(0.0);
    const int kDirs = 8;
    const int kSteps = 20;
    for (int i = 0; i < kDirs; ++i)
    for (int j = 0; j < kDirs; ++j) {
        const float cos_t = 1.0 - 2.0 * (float(i) + 0.5) / kDirs;
        const float sin_t = sqrt(1.0 - cos_t * cos_t);
        const float phi = 2.0 * kPi * (float(j) + 0.5) / kDirs;
        const float3 d = float3(sin_t * cos(phi), sin_t * sin(phi), cos_t);
        const float t_ground = ray_sphere(o, d, kBottom);
        const float len = t_ground > 0.0 ? t_ground : ray_sphere(o, d, kTop);
        float3 throughput = splat3(1.0);
        float3 lum = splat3(0.0);
        float3 transfer = splat3(0.0);
        for (int s = 0; s < kSteps; ++s) {
            const float dt = len / kSteps;
            const float3 p = o + d * ((float(s) + 0.5) * dt);
            const float pr = length(p);
            const Medium m = medium_at(pr);
            const float3 scat = m.rayleigh + m.mie;
            const float3 step_t = exp(-m.extinction * dt);
            const float mu = dot(p / pr, sun);
            const float shadow = ray_sphere(p, sun, kBottom) > 0.0 ? 0.0 : 1.0;
            const float3 s_in = shadow * sun_transmittance(pr, mu) * scat * iso;
            const float3 ext = max(m.extinction, 1e-7);
            lum += throughput * (s_in - s_in * step_t) / ext;
            transfer += throughput * (scat - scat * step_t) / ext;
            throughput *= step_t;
        }
        if (t_ground > 0.0) {
            const float3 n = normalize(o + d * t_ground);
            const float mu = dot(n, sun);
            lum += throughput * sun_transmittance(kBottom, mu) * saturate(mu) * kGroundAlbedo / kPi;
        }
        l2 += lum;
        fms += transfer;
    }
    l2 /= float(kDirs * kDirs);
    fms /= float(kDirs * kDirs);
    return float4(l2 / (1.0 - fms), 1.0);
}
