RWTexture2D<uint> coverage : register(u0);
RWTexture2D<float4> values : register(u1);

struct Varyings {
    float4 position : SV_Position;
    float perspective_value : PERSPECTIVE;
    noperspective float screen_value : SCREEN;
    nointerpolation float flat_value : FLAT;
};

Varyings vs(float4 position : POSITION, float2 value : VALUE)
{
    Varyings o;
    o.position = position;
    o.perspective_value = value.x;
    o.screen_value = value.x;
    o.flat_value = value.y;
    return o;
}

void ps(Varyings i, uint mask : SV_Coverage)
{
    const uint2 at = uint2(i.position.xy);
    InterlockedAdd(coverage[at], countbits(mask));
    values[at] = float4(i.perspective_value, i.screen_value, i.flat_value, 1.0);
}
