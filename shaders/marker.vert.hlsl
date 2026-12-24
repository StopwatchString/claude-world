#include "quads.hlsli"

struct MarkerQuad {
    float4 geometry; // centre xy px, radius px, angle
    float4 color;
    float4 style;    // x = MarkerShape, y = line width px, z = glow intensity
};

StructuredBuffer<MarkerQuad> quads : register(t0, space0);
cbuffer Target : register(b0, space1)
{
    float4 viewport; // xy = pixels
};

MarkerOut main(uint vid : SV_VertexID, uint iid : SV_InstanceID)
{
    const MarkerQuad q = quads[iid];
    const float extent = q.geometry.z + q.style.y + 4.0;
    const float2 corner = float2(vid & 1, vid >> 1) * 2.0 - 1.0;
    MarkerOut res;
    res.local = corner * extent;
    res.position = float4(px_to_ndc(q.geometry.xy + res.local, viewport.xy), 0.0, 1.0);
    res.geometry = q.geometry;
    res.color = q.color;
    res.style = q.style;
    return res;
}
