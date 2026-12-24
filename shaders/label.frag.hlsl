#include "atmosphere.hlsli"
#include "quads.hlsli"

Texture2D<float> atlas : register(t0, space2);
SamplerState atlas_smp : register(s0, space2);

// Distance-field text (see ui/label_atlas.h): sharp at any size, with a soft
// dark shadow.
float4 main(GlyphOut input) : SV_Target0
{
    float2 atlas_size;
    atlas.GetDimensions(atlas_size.x, atlas_size.y);
    const float kSpreadTexels = 12.0; // render::kLabelSpreadTexels
    const float texels_per_px = max(abs(ddx(input.uv.x)) * atlas_size.x, 1e-6);
    const float d = (atlas.SampleLevel(atlas_smp, input.uv, 0.0) - 0.5) * 2.0 * kSpreadTexels / texels_per_px; // pixels, + = inside
    const float coverage = saturate(d + 0.5);
    // Soft shadow all round, no hard outline.
    const float shadow_px = min(7.0, 0.95 * kSpreadTexels / texels_per_px);
    const float near = saturate(1.0 + d / shadow_px);
    const float halo = near * near * (3.0 - 2.0 * near);
    const float a = input.color.a;
    return float4(srgb_to_linear(input.color.rgb) * coverage * a, max(coverage, halo * 0.8) * a);
}
