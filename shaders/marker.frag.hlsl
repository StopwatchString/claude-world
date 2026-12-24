#include "atmosphere.hlsli"
#include "quads.hlsli"

float4 main(MarkerOut input) : SV_Target0
{
    const float r = input.geometry.z;
    const float w = input.style.y;
    const int shape = int(input.style.x + 0.5);
    const float2 p = input.local;
    float d;
    if (shape == 4) {
        // Triangle pointing along the angle: tip at +r, base at -0.6 r.
        const float ca = cos(input.geometry.w);
        const float sa = sin(input.geometry.w);
        const float2 q = float2(ca * p.x + sa * p.y, -sa * p.x + ca * p.y);
        const float2 tip = float2(r, 0.0);
        const float2 b0 = float2(-0.6 * r, 0.75 * r);
        const float2 b1 = float2(-0.6 * r, -0.75 * r);
        const float2 n0 = normalize(float2(b0.y - tip.y, tip.x - b0.x));
        const float2 n1 = normalize(float2(tip.y - b1.y, b1.x - tip.x));
        d = max(max(dot(q - tip, n0), dot(q - tip, n1)), -0.6 * r - q.x);
    } else if (shape == 5 || shape == 6) {
        // Smoke puff (5): a lumpy ball lit from above; geometry.w seeds its
        // shape. Glow (6): additive light with a hot core (alpha 0 in
        // premultiplied blending adds), saturating toward white.
        const float q = length(p) / r;
        const float a = input.color.a;
        if (shape == 6) {
            const float g = (exp(-q * q * 12.0) + 0.3 * exp(-q * q * 4.0)) * (1.0 - smoothstep(0.75, 1.0, q));
            const float3 c = srgb_to_linear(input.color.rgb);
            return float4((1.0 - exp(-c * g * input.style.z * 2.0)) * a, 0.0);
        }
        const float seed = input.geometry.w;
        const float th = atan2(p.y, p.x);
        const float edge = 1.0 + 0.07 * sin(5.0 * th + seed) + 0.04 * sin(9.0 * th + 2.3 * seed) +
                           0.025 * sin(14.0 * th + 4.1 * seed);
        const float qe = q / (edge * 0.94);
        const float soft = 1.0 - smoothstep(0.55, 1.0, qe);
        if (soft <= 0.0)
            discard;
        // Sphere normal (y down on screen), lumpy texture, light from above.
        const float3 nrm = float3(p.x / r, -p.y / r, sqrt(saturate(1.0 - qe * qe)));
        const float2 u = p / r;
        const float lump = 0.5 + 0.25 * sin(5.3 * u.x + seed) * sin(4.7 * u.y + 1.3 * seed) +
                           0.12 * sin(8.1 * u.x - 6.3 * u.y + 2.0 * seed) + 0.12 * sin(7.2 * u.x + 8.4 * u.y + 0.7 * seed);
        const float lit = saturate(dot(normalize(nrm), normalize(float3(-0.3, 0.8, 0.5))));
        const float shade = 0.55 + 0.55 * lit + 0.12 * (lump - 0.5);
        return float4(srgb_to_linear(saturate(input.color.rgb * shade)) * soft * a, soft * a);
    } else if (shape == 3) {
        d = length(p) - r;
    } else if (shape == 7) {
        const float2 along = float2(cos(input.geometry.w), sin(input.geometry.w));
        d = length(p - along * clamp(dot(p, along), -r, r)) - 0.5 * w;
    } else {
        d = abs(length(p) - r) - 0.5 * w;
        if (shape == 2 && frac(atan2(p.y, p.x) / (2.0 * kPi) * 20.0) > 0.55)
            d = max(d, 1.0);
    }
    const float coverage = 1.0 - smoothstep(-0.5, 0.5, d);
    const float halo = 1.0 - smoothstep(-0.5, 0.5, d - 1.5 * max(w * 0.5, 1.0));
    const float a = input.color.a;
    return float4(srgb_to_linear(input.color.rgb) * coverage * a, max(coverage, halo * 0.55) * a);
}
