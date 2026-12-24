// One triangle that covers the whole target.
float4 main(uint vid : SV_VertexID) : SV_Position
{
    const float2 p = float2((vid << 1) & 2, vid & 2) * 2.0 - 1.0;
    return float4(p, 0.0, 1.0);
}
