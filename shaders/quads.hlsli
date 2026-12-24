// Screen-space quads. Colors arrive as sRGB with straight alpha; the target is
// an sRGB format, so convert to linear and premultiply.
float3 srgb_to_linear(float3 c) { return pow(c, float3(2.2, 2.2, 2.2)); }

float2 px_to_ndc(float2 px, float2 viewport)
{
    return float2(px.x / viewport.x * 2.0 - 1.0, 1.0 - px.y / viewport.y * 2.0);
}

struct MarkerOut {
    float4 position : SV_Position;
    float2 local : TEXCOORD0; // pixels from the centre
    nointerpolation float4 geometry : TEXCOORD1;
    nointerpolation float4 color : TEXCOORD2;
    nointerpolation float4 style : TEXCOORD3;
};

struct GlyphOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation float4 color : TEXCOORD1;
};
