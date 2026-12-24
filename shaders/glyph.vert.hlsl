#include "quads.hlsli"

struct GlyphQuad {
    float4 rect; // top-left xy px, size px
    float4 uv;   // u0 v0 u1 v1
    float4 color;
};

StructuredBuffer<GlyphQuad> quads : register(t0, space0);
cbuffer Target : register(b0, space1)
{
    float4 viewport; // xy = pixels
};

GlyphOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID)
{
    const GlyphQuad q = quads[iid];
    const float2 corner = float2(vid & 1, vid >> 1);
    GlyphOut res;
    res.position = float4(px_to_ndc(q.rect.xy + corner * q.rect.zw, viewport.xy), 0.0, 1.0);
    res.uv = lerp(q.uv.xy, q.uv.zw, corner);
    res.color = q.color;
    return res;
}
