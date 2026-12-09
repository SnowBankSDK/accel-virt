RWTexture2D<uint> coverage : register(u0);
RWTexture2D<float4> values : register(u1);

struct Varyings {
    float4 position : SV_Position;
    float2 clip : SV_ClipDistance0;
};

Varyings vs(float4 position : POSITION, float2 value : VALUE)
{
    Varyings o;
    o.position = position;
    o.clip = value;
    return o;
}

void ps(Varyings i, uint mask : SV_Coverage)
{
    const uint2 at = uint2(i.position.xy);
    InterlockedAdd(coverage[at], countbits(mask));
    values[at] = float4(i.clip, 0.0, 1.0);
}
