#include "atmosphere.hlsli"
#include "quads.hlsli"

Texture2D<float> atlas : register(t0, space2);
SamplerState atlas_smp : register(s0, space2);

float4 main(GlyphOut input) : SV_Target0
{
    float2 atlas_size;
    atlas.GetDimensions(atlas_size.x, atlas_size.y);
    const float2 texel = 1.0 / atlas_size;
    const float coverage = atlas.SampleLevel(atlas_smp, input.uv, 0.0);
    // Dark halo: the coverage dilated by ~2 px, so text reads on any ground.
    float halo = coverage;
    for (int i = 0; i < 8; ++i) {
        const float angle = float(i) * (kPi / 4.0);
        halo = max(halo, atlas.SampleLevel(atlas_smp, input.uv + float2(cos(angle), sin(angle)) * 2.0 * texel, 0.0));
        halo = max(halo, atlas.SampleLevel(atlas_smp, input.uv + float2(cos(angle), sin(angle)) * 1.0 * texel, 0.0));
    }
    const float a = input.color.a;
    return float4(srgb_to_linear(input.color.rgb) * coverage * a, max(coverage, halo * 0.75) * a);
}
