// Triangle.hlsl's stages in DXBC, with tessellation of each line into its two
// end points between them. The hull shader declares the point mode.

struct VsOut {
    float4 pos : SV_Position;
    float4 color : COLOR0;
};

VsOut vs(float2 pos : POSITION, float4 color : COLOR)
{
    VsOut o;
    o.pos = float4(pos, 0, 1);
    o.color = color;
    return o;
}

float4 ps(VsOut i) : SV_Target
{
    return i.color;
}

struct Isoline {
    float factors[2] : SV_TessFactor;
};

Isoline isoline_constants(InputPatch<VsOut, 2> points)
{
    Isoline p;
    p.factors[0] = 1.0;
    p.factors[1] = 1.0;
    return p;
}

[domain("isoline")]
[partitioning("integer")]
[outputtopology("point")]
[outputcontrolpoints(2)]
[patchconstantfunc("isoline_constants")]
VsOut hs(InputPatch<VsOut, 2> points, uint i : SV_OutputControlPointID)
{
    return points[i];
}

// With both factors 1 the line's points are its two ends.
[domain("isoline")]
VsOut ds(Isoline p, float2 at : SV_DomainLocation, const OutputPatch<VsOut, 2> points)
{
    VsOut o = points[0];
    if (at.x == 1.0) o = points[1];
    return o;
}
