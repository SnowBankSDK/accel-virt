// Stages ahead of coverage_counting's pixel shader.

struct Point {
    float4 position : SV_Position;
};

Point vs(float4 position : POSITION, float2 value : VALUE)
{
    Point o;
    o.position = position;
    return o;
}

[maxvertexcount(3)]
void gs(triangle Point input[3], inout TriangleStream<Point> stream)
{
    for (uint i = 0; i < 3; i++) stream.Append(input[i]);
}

struct Patch {
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

Patch patch_constants(InputPatch<Point, 3> points)
{
    Patch p;
    p.edges[0] = 1.0;
    p.edges[1] = 1.0;
    p.edges[2] = 1.0;
    p.inside = 1.0;
    return p;
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("patch_constants")]
Point hs(InputPatch<Point, 3> points, uint i : SV_OutputControlPointID)
{
    return points[i];
}

[domain("tri")]
[partitioning("integer")]
[outputtopology("point")]
[outputcontrolpoints(3)]
[patchconstantfunc("patch_constants")]
Point hs_points(InputPatch<Point, 3> points, uint i : SV_OutputControlPointID)
{
    return points[i];
}

// With every factor 1 the domain's points are its corners, each one control
// point exactly.
[domain("tri")]
Point ds(Patch p, float3 at : SV_DomainLocation, const OutputPatch<Point, 3> points)
{
    Point o = points[0];
    if (at.y == 1.0) o = points[1];
    if (at.z == 1.0) o = points[2];
    return o;
}
