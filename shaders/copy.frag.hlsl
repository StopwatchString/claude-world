// Stretches one linear image over the target, optionally encoding it as sRGB
// for targets that do not do so themselves.
Texture2D<float4> image : register(t0, space2);
SamplerState image_smp : register(s0, space2);
cbuffer Target : register(b0, space3)
{
    float4 target; // xy = size in pixels, z = 1: encode as sRGB
};

float4 main(float4 frag_pos : SV_Position) : SV_Target0
{
    const float3 c = image.SampleLevel(image_smp, frag_pos.xy / target.xy, 0.0).rgb;
    if (target.z < 0.5)
        return float4(c, 1.0);
    const float3 low = c * 12.92;
    const float3 high = 1.055 * pow(max(c, 1e-6), 1.0 / 2.4) - 0.055;
    return float4(select(c <= 0.0031308, low, high), 1.0);
}
