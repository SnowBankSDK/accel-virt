#ifndef AV_FORCED_COVERAGE_H
#define AV_FORCED_COVERAGE_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "av_line_coverage.h"

enum av_fc_status
{
    AV_FC_OK = 0,
    AV_FC_UNSUPPORTED,
    AV_FC_MALFORMED,
    AV_FC_NO_MEMORY,
};

enum
{
    AV_FC_OP_EXTENSION = 10,
    AV_FC_OP_ENTRY_POINT = 15,
    AV_FC_OP_CAPABILITY = 17,
    AV_FC_OP_TYPE_BOOL = 20,
    AV_FC_OP_TYPE_INT = 21,
    AV_FC_OP_TYPE_FLOAT = 22,
    AV_FC_OP_TYPE_VECTOR = 23,
    AV_FC_OP_TYPE_ARRAY = 28,
    AV_FC_OP_TYPE_POINTER = 32,
    AV_FC_OP_CONSTANT = 43,
    AV_FC_OP_CONSTANT_COMPOSITE = 44,
    AV_FC_OP_FUNCTION = 54,
    AV_FC_OP_FUNCTION_END = 56,
    AV_FC_OP_VARIABLE = 59,
    AV_FC_OP_LOAD = 61,
    AV_FC_OP_STORE = 62,
    AV_FC_OP_ACCESS_CHAIN = 65,
    AV_FC_OP_IN_BOUNDS_ACCESS_CHAIN = 66,
    AV_FC_OP_PTR_ACCESS_CHAIN = 67,
    AV_FC_OP_DECORATE = 71,
    AV_FC_OP_BITCAST = 124,
    AV_FC_OP_FADD = 129,
    AV_FC_OP_VECTOR_TIMES_SCALAR = 142,
    AV_FC_OP_ALL = 155,
    AV_FC_OP_SELECT = 169,
    AV_FC_OP_IEQUAL = 170,
    AV_FC_OP_FORD_GREATER_THAN_EQUAL = 190,
    AV_FC_OP_BITWISE_OR = 197,
    AV_FC_OP_DPDX = 207,
    AV_FC_OP_DPDY = 208,
    AV_FC_OP_PHI = 245,
    AV_FC_OP_SELECTION_MERGE = 247,
    AV_FC_OP_LABEL = 248,
    AV_FC_OP_BRANCH_CONDITIONAL = 250,
    AV_FC_OP_KILL = 252,
    AV_FC_OP_LINE = 8,
    AV_FC_OP_NO_LINE = 317,
    AV_FC_OP_TERMINATE_INVOCATION = 4416,
};

enum
{
    AV_FC_MODEL_FRAGMENT = 4,
    AV_FC_SC_INPUT = 1,
    AV_FC_SC_PRIVATE = 6,
    AV_FC_DEC_BUILTIN = 11,
    AV_FC_DEC_CENTROID = 16,
    AV_FC_DEC_SAMPLE = 17,
    AV_FC_BUILTIN_SAMPLE_MASK = 20,
    AV_FC_BUILTIN_BARY_COORD_NO_PERSP = 5287,
    AV_FC_CAPABILITY_FRAGMENT_BARYCENTRIC = 5284,
    AV_FC_MOST_SAMPLES = 16,
};

#define AV_FC_LOCATIONS 32u
#define AV_FC_MOST_PLANES 8u
#define AV_FC_HORIZON_MARGIN (1.0f / 1048576.0f)

enum
{
    AV_FC_DEC_NO_PERSPECTIVE = 13,
    AV_FC_DEC_FLAT = 14,
    AV_FC_DEC_LOCATION = 30,
    AV_FC_BUILTIN_CLIP_DISTANCE = 3,
    AV_FC_BUILTIN_CULL_DISTANCE = 4,
    AV_FC_BUILTIN_FRAG_COORD = 15,
    AV_FC_OP_COMPOSITE_EXTRACT = 81,
    AV_FC_OP_LOGICAL_AND = 167,
    AV_FC_GLSL_ROUND_EVEN = 2,
    AV_FC_OP_CONVERT_F_TO_S = 110,
    AV_FC_OP_S_CONVERT = 114,
    AV_FC_OP_IADD = 128,
    AV_FC_OP_ISUB = 130,
    AV_FC_OP_IMUL = 132,
    AV_FC_OP_FMUL = 133,
    AV_FC_OP_LOGICAL_OR = 166,
    AV_FC_OP_INOT_EQUAL = 171,
    AV_FC_OP_SGREATER_THAN = 173,
    AV_FC_OP_SGREATER_THAN_EQUAL = 175,
    AV_FC_OP_SLESS_THAN = 177,
    AV_FC_OP_BITWISE_AND = 199,
    AV_FC_OP_COMPOSITE_CONSTRUCT = 80,
    AV_FC_CAPABILITY_INT64 = 11,
    AV_FC_DEC_NO_CONTRACTION = 42,
    AV_FC_OP_LOGICAL_NOT = 168,
    AV_FC_OP_EXT_INST_IMPORT = 11,
    AV_FC_OP_MEMORY_MODEL = 14,
    AV_FC_OP_EXECUTION_MODE = 16,
    AV_FC_OP_TYPE_RUNTIME_ARRAY = 29,
    AV_FC_OP_TYPE_STRUCT = 30,
    AV_FC_OP_TYPE_FUNCTION = 33,
    AV_FC_OP_MEMBER_DECORATE = 72,
    AV_FC_OP_EMIT_VERTEX = 218,
    AV_FC_OP_EMIT_STREAM_VERTEX = 220,
    AV_FC_OP_RETURN = 253,
    AV_FC_MODEL_VERTEX = 0,
    AV_FC_MODEL_TESSELLATION_EVALUATION = 2,
    AV_FC_MODEL_GEOMETRY = 3,
    AV_FC_MODE_OUTPUT_VERTICES = 26,
    AV_FC_SC_OUTPUT = 3,
    AV_FC_SC_PUSH_CONSTANT = 9,
    AV_FC_DEC_BLOCK = 2,
    AV_FC_DEC_OFFSET = 35,
    AV_FC_DEC_PER_VERTEX = 5285,
    AV_FC_BUILTIN_POSITION = 0,
};

/* Direct3D rasterizes in 16.8 fixed point. A vertex past 2^21 pixels has no place in it whose edge functions
 * 64 bits hold. The triangle's flags: whether it has a place in fixed point, and which of its edges, oriented,
 * are top or left edges. */
#define AV_FC_SUBPIXELS 256.0f
#define AV_FC_LARGEST_FIXED 536870912.0f

enum
{
    AV_FC_TRIANGLE_VALID = 1u,
    AV_FC_TRIANGLE_TOP_LEFT = 2u,
};

enum
{
    AV_FC_FLAT = 1,
    AV_FC_NO_PERSPECTIVE = 2,
};

enum av_fc_extrapolation
{
    AV_FC_ALONG_PLANE = 0,
    AV_FC_ALONG_SCREEN,
    AV_FC_PROVOKING,
};

/* How the pixel shader interpolates what it reads: per location, the components it reads flat or without
 * perspective, and the clip and cull distances it reads, which a geometry stage hands it as ordinary inputs. */
struct av_fc_pixel_inputs
{
    uint8_t flat[AV_FC_LOCATIONS];
    uint8_t no_perspective[AV_FC_LOCATIONS];
    uint32_t next_location;
    uint32_t clip_distances, cull_distances;
    uint32_t clip_interpolation, cull_interpolation;
};

/* Where a geometry stage puts what it adds: the pixel shader's clip and cull distances, then the triangle in
 * fixed point and its flags over two locations, then its barycentrics, then the clip distances the pixel shader
 * tests each sample against. */
struct av_fc_layout
{
    uint32_t clip_location;
    uint32_t cull_location;
    uint32_t location;
    uint32_t clip_planes;
    uint32_t cull_planes;
    uint32_t end;
};

/* Where the geometry stage reads the viewport from push data, as its size and then its center, and how far the
 * stage grows each triangle, in pixels, if at all. */
struct av_fc_viewport
{
    uint32_t push_offset;
    float dilation;
};

/* The dilation is half a pixel, which reaches every sample of the standard patterns, and a margin of at least
 * four 1/256 pixels, twice the grid's step, so that every pixel center within reach of a covered sample lies
 * inside the dilated outline however far the rasterizer's grid is from the vertices the stage computes. Both are
 * whole steps of Direct3D's 16.8 fixed point, as the stage snaps the vertices to it and grows the triangle from
 * there. */
static inline void av_fc_plan_viewport(uint32_t subpixel_bits, uint32_t push_offset, int dilates,
        struct av_fc_viewport *viewport)
{
    uint32_t snap = 2u * (256u >> (subpixel_bits < 8u ? subpixel_bits : 8u));

    viewport->push_offset = push_offset;
    viewport->dilation = dilates ? (128.0f + (float)(snap > 4u ? snap : 4u)) / 256.0f : 0.0f;
}

static inline int av_fc_from_lc(int status)
{
    switch (status)
    {
    case AV_LC_OK: return AV_FC_OK;
    case AV_LC_MALFORMED: return AV_FC_MALFORMED;
    case AV_LC_NO_MEMORY: return AV_FC_NO_MEMORY;
    default: return AV_FC_UNSUPPORTED;
    }
}

static inline void av_fc_note_location(struct av_fc_pixel_inputs *inputs, const struct av_lc_varying *varying,
        uint32_t interpolation)
{
    uint32_t elements = varying->elements ? varying->elements : 1u, e, location;
    uint32_t mask = (((1u << varying->columns) - 1u) << varying->component) & 0xfu;

    for (e = 0; e < elements; e++)
    {
        location = varying->location + e;
        if (location >= AV_FC_LOCATIONS)
            continue;
        if (interpolation & AV_FC_FLAT)
            inputs->flat[location] |= (uint8_t)mask;
        if (interpolation & AV_FC_NO_PERSPECTIVE)
            inputs->no_perspective[location] |= (uint8_t)mask;
    }
    if (varying->location + elements > inputs->next_location)
        inputs->next_location = varying->location + elements;
}

static inline int av_fc_reflect_pixel_inputs(const uint32_t *words, size_t count, struct av_fc_pixel_inputs *inputs)
{
    struct av_lc_module module;
    struct av_lc_varying varying;
    const uint32_t *pointer;
    uint8_t *interpolation;
    size_t at, length;
    uint32_t id;
    int status;

    memset(inputs, 0, sizeof(*inputs));
    if ((status = av_lc_module_open(&module, words, count)))
        return av_fc_from_lc(status);
    if (module.execution_model != AV_FC_MODEL_FRAGMENT)
    {
        av_lc_module_free(&module);
        return AV_FC_UNSUPPORTED;
    }
    if (!(interpolation = (uint8_t *)calloc(module.bound, 1)))
    {
        av_lc_module_free(&module);
        return AV_FC_NO_MEMORY;
    }
    for (at = 5u; at < module.globals; at += length)
    {
        length = words[at] >> 16;
        if ((words[at] & 0xffffu) != AV_FC_OP_DECORATE || length < 3u || words[at + 1] >= module.bound)
            continue;
        if (words[at + 2] == AV_FC_DEC_FLAT)
            interpolation[words[at + 1]] |= AV_FC_FLAT;
        if (words[at + 2] == AV_FC_DEC_NO_PERSPECTIVE)
            interpolation[words[at + 1]] |= AV_FC_NO_PERSPECTIVE;
    }
    status = AV_FC_OK;
    for (at = module.globals; at < module.functions && status == AV_FC_OK; at += length)
    {
        length = words[at] >> 16;
        if ((words[at] & 0xffffu) != AV_FC_OP_VARIABLE || length < 4u || words[at + 3] != AV_FC_SC_INPUT)
            continue;
        id = words[at + 2];
        if (id >= module.bound || !av_lc_module_in_interface(&module, id))
            continue;
        pointer = av_lc_module_def(&module, words[at + 1]);
        if (!pointer || (pointer[0] & 0xffffu) != AV_FC_OP_TYPE_POINTER)
        {
            status = AV_FC_MALFORMED;
            break;
        }
        if (module.member_builtin[pointer[3]])
        {
            status = AV_FC_UNSUPPORTED;
            break;
        }
        memset(&varying, 0, sizeof(varying));
        if (av_lc_describe_type(&module, pointer[3], &varying) != AV_LC_OK)
        {
            varying.columns = 4u;
            varying.elements = 0u;
        }
        if (module.flags[id] & AV_LC_HAS_BUILTIN)
        {
            if (module.builtin[id] == AV_FC_BUILTIN_CLIP_DISTANCE)
            {
                inputs->clip_distances = varying.elements ? varying.elements : 1u;
                inputs->clip_interpolation = interpolation[id];
            }
            if (module.builtin[id] == AV_FC_BUILTIN_CULL_DISTANCE)
            {
                inputs->cull_distances = varying.elements ? varying.elements : 1u;
                inputs->cull_interpolation = interpolation[id];
            }
            continue;
        }
        if (!(module.flags[id] & AV_LC_HAS_LOCATION))
            continue;
        varying.location = module.location[id];
        varying.component = module.component[id];
        av_fc_note_location(inputs, &varying, interpolation[id]);
    }
    free(interpolation);
    av_lc_module_free(&module);
    if (status == AV_FC_OK && (inputs->clip_distances > AV_FC_MOST_PLANES || inputs->cull_distances > AV_FC_MOST_PLANES))
        status = AV_FC_UNSUPPORTED;
    return status;
}

static inline uint32_t av_fc_planes(const struct av_lc_varying *varyings, uint32_t count, uint32_t kind)
{
    uint32_t planes = 0, i;

    for (i = 0; i < count; i++)
        if (varyings[i].kind == kind)
            planes += varyings[i].elements ? varyings[i].elements : 1u;
    return planes;
}

static inline void av_fc_plan_layout(const struct av_lc_varying *varyings, uint32_t count,
        const struct av_fc_pixel_inputs *inputs, struct av_fc_layout *layout)
{
    uint32_t next = av_lc_next_location(varyings, count);

    memset(layout, 0, sizeof(*layout));
    if (inputs->next_location > next)
        next = inputs->next_location;
    layout->clip_planes = av_fc_planes(varyings, count, AV_LC_KIND_CLIP);
    layout->cull_planes = av_fc_planes(varyings, count, AV_LC_KIND_CULL);
    layout->clip_location = next;
    next += inputs->clip_distances;
    layout->cull_location = next;
    next += inputs->cull_distances;
    layout->location = next;
    layout->end = next + 3u + (layout->clip_planes + 3u) / 4u;
}

/* Components a vertex of the geometry stage writes, a whole location for each location it writes. */
static inline uint32_t av_fc_output_components(const struct av_lc_varying *varyings, uint32_t count,
        const struct av_fc_layout *layout)
{
    uint32_t total = 1u + 4u * (layout->end - layout->clip_location), i;

    for (i = 0; i < count; i++)
    {
        if (varyings[i].kind == AV_LC_KIND_POSITION)
            total += 4u;
        else if (varyings[i].kind == AV_LC_KIND_LOCATION)
            total += 4u * (varyings[i].elements ? varyings[i].elements : 1u);
    }
    return total;
}

struct av_fc_scalar
{
    uint32_t pointer;
    uint32_t extrapolation;
    uint32_t values[3];
};

struct av_fc_geometry
{
    struct av_lc_builder *b;
    uint32_t f, v3, v4, boolean, glsl, zero, one;
    uint32_t position_out, primitive_out, primitive, barycentric_out, triangle_out[2], triangle[2];
    uint32_t clip_out[AV_FC_MOST_PLANES / 4u];
    uint32_t positions[3];
    uint32_t clip[3][AV_FC_MOST_PLANES];
    uint32_t cull[3][AV_FC_MOST_PLANES];
    uint32_t clip_planes, cull_planes;
    struct av_fc_scalar *scalars;
    uint32_t scalar_count;
};

static inline uint32_t av_fc_chain(struct av_lc_builder *b, uint32_t pointer_type, uint32_t base,
        uint32_t index_count, const uint32_t *indices)
{
    uint32_t operands[4], i;

    if (!index_count)
        return base;
    operands[0] = base;
    for (i = 0; i < index_count; i++)
        operands[1u + i] = av_lc_const_uint(b, indices[i]);
    return av_lc_value(b, AV_LC_OP_ACCESS_CHAIN, pointer_type, 1u + index_count, operands);
}

static inline uint32_t av_fc_select(struct av_lc_builder *b, uint32_t type, uint32_t condition, uint32_t x, uint32_t y)
{
    uint32_t operands[3];

    operands[0] = condition;
    operands[1] = x;
    operands[2] = y;
    return av_lc_value(b, AV_LC_OP_SELECT, type, 3, operands);
}

static inline uint32_t av_fc_fneg(struct av_lc_builder *b, uint32_t type, uint32_t x)
{
    return av_lc_value(b, AV_LC_OP_FNEGATE, type, 1, &x);
}

static inline uint32_t av_fc_not(struct av_lc_builder *b, uint32_t boolean, uint32_t x)
{
    return av_lc_value(b, AV_LC_OP_LOGICAL_NOT, boolean, 1, &x);
}

static inline uint32_t av_fc_fabs(struct av_fc_geometry *g, uint32_t x)
{
    uint32_t operands[3];

    operands[0] = g->glsl;
    operands[1] = AV_LC_GLSL_FABS;
    operands[2] = x;
    return av_lc_value(g->b, AV_LC_OP_EXT_INST, g->f, 3, operands);
}

static inline uint32_t av_fc_round(struct av_fc_geometry *g, uint32_t x)
{
    uint32_t operands[3];

    operands[0] = g->glsl;
    operands[1] = AV_FC_GLSL_ROUND_EVEN;
    operands[2] = x;
    return av_lc_value(g->b, AV_LC_OP_EXT_INST, g->f, 3, operands);
}

static inline uint32_t av_fc_const_long(struct av_lc_builder *b, uint32_t type, int64_t value)
{
    uint32_t id = av_lc_id(b);

    av_lc_emit(&b->globals, AV_LC_OP_CONSTANT, 4, type, id, (uint32_t)((uint64_t)value & 0xffffffffu),
            (uint32_t)((uint64_t)value >> 32));
    return id;
}

/* Every vertex's window coordinates come from the same arithmetic in each triangle sharing it. */
static inline uint32_t av_fc_exact(struct av_lc_words *decorations, uint32_t id)
{
    av_lc_emit(decorations, AV_LC_OP_DECORATE, 2, id, AV_FC_DEC_NO_CONTRACTION);
    return id;
}

static inline uint32_t av_fc_both(struct av_lc_builder *b, uint32_t boolean, uint32_t x, uint32_t y)
{
    if (!x)
        return y;
    return y ? av_lc_binary(b, AV_LC_OP_LOGICAL_AND, boolean, x, y) : x;
}

static inline uint32_t av_fc_either(struct av_lc_builder *b, uint32_t boolean, uint32_t x, uint32_t y)
{
    if (!x)
        return y;
    return y ? av_lc_binary(b, 166u, boolean, x, y) : x;
}

static inline uint32_t av_fc_weighted(struct av_fc_geometry *g, uint32_t type, uint32_t opcode,
        const uint32_t weights[3], const uint32_t values[3])
{
    uint32_t sum = av_lc_binary(g->b, opcode, type, values[0], weights[0]), v;

    for (v = 1u; v < 3u; v++)
        sum = av_lc_binary(g->b, AV_LC_OP_FADD, type, sum, av_lc_binary(g->b, opcode, type, values[v], weights[v]));
    return sum;
}

/* One point of the geometry stage's output: vertex v of the triangle, or, with vertex at 3, the point
 * with the screen-space barycentrics screen on the triangle's plane, given the weights of the vertices
 * for its position and for inputs interpolated with perspective. A value interpolated with perspective
 * and weighted as the position is that value at the point on the plane over its w, which the pixel
 * shader multiplies by its own 1 / w: so the barycentrics and clip distances it tests samples against
 * are linear in screen space whatever the point's w. */
static inline void av_fc_emit_point(struct av_fc_geometry *g, uint32_t vertex, const uint32_t position[3],
        const uint32_t attributes[3], const uint32_t screen[3])
{
    struct av_lc_builder *b = g->b;
    const struct av_fc_scalar *scalar;
    uint32_t value, operands[4], i, j, p;

    av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->position_out, vertex < 3u ? g->positions[vertex]
            : av_fc_weighted(g, g->v4, AV_LC_OP_VECTOR_TIMES_SCALAR, position, g->positions));
    for (i = 0; i < g->scalar_count; i++)
    {
        scalar = &g->scalars[i];
        if (vertex < 3u)
            value = scalar->values[vertex];
        else if (scalar->extrapolation == AV_FC_PROVOKING)
            value = scalar->values[0];
        else
            value = av_fc_weighted(g, g->f, AV_LC_OP_FMUL,
                    scalar->extrapolation == AV_FC_ALONG_SCREEN ? screen : attributes, scalar->values);
        av_lc_emit(&b->code, AV_LC_OP_STORE, 2, scalar->pointer, value);
    }
    for (j = 0; j < 3u; j++)
        operands[j] = vertex < 3u ? (vertex == j ? g->one : g->zero) : position[j];
    av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->barycentric_out, av_lc_value(b, AV_LC_OP_COMPOSITE_CONSTRUCT, g->v3, 3, operands));
    av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->triangle_out[0], g->triangle[0]);
    av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->triangle_out[1], g->triangle[1]);
    for (i = 0; i < (g->clip_planes + 3u) / 4u; i++)
    {
        for (j = 0; j < 4u; j++)
        {
            p = 4u * i + j;
            if (p >= g->clip_planes)
                operands[j] = g->zero;
            else
            {
                uint32_t distances[3];

                distances[0] = g->clip[0][p];
                distances[1] = g->clip[1][p];
                distances[2] = g->clip[2][p];
                operands[j] = vertex < 3u ? distances[vertex] : av_fc_weighted(g, g->f, AV_LC_OP_FMUL, position, distances);
            }
        }
        av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->clip_out[i], av_lc_value(b, AV_LC_OP_COMPOSITE_CONSTRUCT, g->v4, 4, operands));
    }
    av_lc_emit(&b->code, AV_LC_OP_STORE, 2, g->primitive_out, g->primitive);
    av_lc_emit(&b->code, AV_LC_OP_EMIT_VERTEX, 0);
}

static inline void av_fc_emit_triangle(struct av_fc_geometry *g)
{
    uint32_t v;

    for (v = 0; v < 3u; v++)
        av_fc_emit_point(g, v, NULL, NULL, NULL);
    av_lc_emit(&g->b->code, AV_LC_OP_END_PRIMITIVE, 0);
}

/* With screen-space barycentrics l, the point on the triangle's plane is the vertices weighted by l / w over
 * their sum, the plane's 1 / w there. Where that sum is not positive the point lies past the plane's horizon
 * and has no position on it, nor do inputs interpolated with perspective have a value there: it then keeps its
 * place on screen at the w of the nearest point of the triangle, whose inputs it takes. Such a point lies
 * outside the triangle, where no sample is covered. */
static inline void av_fc_plane_weights(struct av_fc_geometry *g, const uint32_t screen[3], const uint32_t rcp_w[3],
        uint32_t position[3], uint32_t attributes[3])
{
    struct av_lc_builder *b = g->b;
    uint32_t perspective[3], clamped[3], nearest[3], sum = 0, magnitude = 0, clamped_sum = 0, nearest_sum = 0;
    uint32_t beyond, rcp_plane, v;

    for (v = 0; v < 3u; v++)
    {
        perspective[v] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, screen[v], rcp_w[v]);
        sum = v ? av_lc_binary(b, AV_LC_OP_FADD, g->f, sum, perspective[v]) : perspective[v];
        magnitude = v ? av_lc_binary(b, AV_LC_OP_FADD, g->f, magnitude, av_fc_fabs(g, perspective[v]))
                : av_fc_fabs(g, perspective[v]);
        clamped[v] = av_fc_select(b, g->f, av_lc_binary(b, AV_LC_OP_FORD_GREATER_THAN, g->boolean, screen[v], g->zero),
                screen[v], g->zero);
        clamped_sum = v ? av_lc_binary(b, AV_LC_OP_FADD, g->f, clamped_sum, clamped[v]) : clamped[v];
    }
    for (v = 0; v < 3u; v++)
    {
        nearest[v] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, av_lc_binary(b, AV_LC_OP_FDIV, g->f, clamped[v], clamped_sum),
                rcp_w[v]);
        nearest_sum = v ? av_lc_binary(b, AV_LC_OP_FADD, g->f, nearest_sum, nearest[v]) : nearest[v];
    }
    beyond = av_fc_not(b, g->boolean, av_lc_binary(b, AV_LC_OP_FORD_GREATER_THAN, g->boolean, sum,
            av_lc_binary(b, AV_LC_OP_FMUL, g->f, magnitude, av_lc_const_float(b, AV_FC_HORIZON_MARGIN))));
    rcp_plane = av_lc_binary(b, AV_LC_OP_FDIV, g->f, g->one, av_fc_select(b, g->f, beyond, nearest_sum, sum));
    for (v = 0; v < 3u; v++)
    {
        position[v] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, perspective[v], rcp_plane);
        attributes[v] = av_fc_select(b, g->f, beyond, av_lc_binary(b, AV_LC_OP_FDIV, g->f, nearest[v], nearest_sum),
                position[v]);
    }
}

/* The triangle grown by a square of the dilation to each side, whose outline has up to three corners of the
 * square at each vertex, emitted as a strip of nine points zigzagging from both ends of the outline towards its
 * middle. Edge e runs from oriented vertex e to the next with the interior to its left, so (dy, -dx) points out
 * of it and the square's corner farthest that way, (sign dy, sign -dx), lies on the outline at both its ends; at
 * a vertex the outline turns from the incoming edge's corner to the outgoing edge's, through the corner between
 * them where those two are opposite. The weight of the vertex opposite edge e changes by (-dy, dx) / area per
 * pixel. Walked backwards for a triangle of negative area, the strip keeps the triangle's facing. */
static inline void av_fc_emit_dilated(struct av_fc_geometry *g, uint32_t screen[3][2], uint32_t area, uint32_t flip,
        const uint32_t rcp_w[3], float dilation)
{
    static const uint8_t strip[9] = {0, 1, 8, 2, 7, 3, 6, 4, 5};
    struct av_lc_builder *b = g->b;
    uint32_t oriented[3][2], corner_x[3], corner_y[3], slope_x[3], slope_y[3], outline[9][3], ordered[9][3];
    uint32_t corners[3][2], point[3], position[3], attributes[3];
    uint32_t minus_one = av_lc_const_float(b, -1.0f), scale, dx, dy, opposite, weight, e, k, s, v, i, c;

    for (c = 0; c < 2u; c++)
    {
        oriented[0][c] = screen[0][c];
        oriented[1][c] = av_fc_select(b, g->f, flip, screen[2][c], screen[1][c]);
        oriented[2][c] = av_fc_select(b, g->f, flip, screen[1][c], screen[2][c]);
    }
    scale = av_lc_binary(b, AV_LC_OP_FDIV, g->f, av_lc_const_float(b, dilation),
            av_fc_select(b, g->f, flip, av_fc_fneg(b, g->f, area), area));
    for (e = 0; e < 3u; e++)
    {
        dx = av_lc_binary(b, AV_LC_OP_FSUB, g->f, oriented[(e + 1u) % 3u][0], oriented[e][0]);
        dy = av_lc_binary(b, AV_LC_OP_FSUB, g->f, oriented[(e + 1u) % 3u][1], oriented[e][1]);
        corner_x[e] = av_fc_select(b, g->f, av_lc_binary(b, 190u, g->boolean, dy, g->zero), g->one, minus_one);
        corner_y[e] = av_fc_select(b, g->f, av_lc_binary(b, 188u, g->boolean, dx, g->zero), g->one, minus_one);
        slope_x[(e + 2u) % 3u] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, av_fc_fneg(b, g->f, dy), scale);
        slope_y[(e + 2u) % 3u] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, dx, scale);
    }
    for (k = 0; k < 3u; k++)
    {
        uint32_t in = (k + 2u) % 3u, out = k;

        opposite = av_lc_binary(b, AV_LC_OP_LOGICAL_AND, g->boolean,
                av_lc_binary(b, AV_LC_OP_FORD_LESS_THAN, g->boolean,
                        av_lc_binary(b, AV_LC_OP_FMUL, g->f, corner_x[in], corner_x[out]), g->zero),
                av_lc_binary(b, AV_LC_OP_FORD_LESS_THAN, g->boolean,
                        av_lc_binary(b, AV_LC_OP_FMUL, g->f, corner_y[in], corner_y[out]), g->zero));
        corners[0][0] = corner_x[in];
        corners[0][1] = corner_y[in];
        corners[1][0] = av_fc_select(b, g->f, opposite, av_fc_fneg(b, g->f, corner_y[in]), corner_x[in]);
        corners[1][1] = av_fc_select(b, g->f, opposite, corner_x[in], corner_y[in]);
        corners[2][0] = corner_x[out];
        corners[2][1] = corner_y[out];
        for (s = 0; s < 3u; s++)
            for (v = 0; v < 3u; v++)
            {
                weight = av_lc_binary(b, AV_LC_OP_FADD, g->f,
                        av_lc_binary(b, AV_LC_OP_FMUL, g->f, corners[s][0], slope_x[v]),
                        av_lc_binary(b, AV_LC_OP_FMUL, g->f, corners[s][1], slope_y[v]));
                outline[3u * k + s][v] = v == k ? av_lc_binary(b, AV_LC_OP_FADD, g->f, g->one, weight) : weight;
            }
    }
    for (i = 0; i < 9u; i++)
    {
        ordered[i][0] = outline[i][0];
        ordered[i][1] = av_fc_select(b, g->f, flip, outline[i][2], outline[i][1]);
        ordered[i][2] = av_fc_select(b, g->f, flip, outline[i][1], outline[i][2]);
    }
    for (i = 0; i < 9u; i++)
    {
        for (v = 0; v < 3u; v++)
            point[v] = av_fc_select(b, g->f, flip, ordered[8u - strip[i]][v], ordered[strip[i]][v]);
        av_fc_plane_weights(g, point, rcp_w, position, attributes);
        av_fc_emit_point(g, 3u, position, attributes, point);
    }
    av_lc_emit(&b->code, AV_LC_OP_END_PRIMITIVE, 0);
}

static const char av_fc_extension[] = "SPV_KHR_fragment_shader_barycentric";
static const char av_fc_glsl[] = "GLSL.std.450";

static inline const int8_t *av_fc_pattern(uint32_t samples)
{
    static const int8_t two[] = {4, 4, -4, -4};
    static const int8_t four[] = {-2, -6, 6, -2, -6, 2, 2, 6};
    static const int8_t eight[] = {1, -3, -1, 3, 5, 1, -3, -5, -5, 5, -7, -1, 3, 7, 7, -7};
    static const int8_t sixteen[] = {1, 1, -1, -3, -3, 2, 4, -1, -5, -2, 2, 5, 5, 3, 3, -5,
                                     -2, 6, 0, -7, -4, -6, -6, 4, -8, 0, 7, -4, 6, 7, -7, -8};

    switch (samples)
    {
    case 2: return two;
    case 4: return four;
    case 8: return eight;
    case 16: return sixteen;
    default: return NULL;
    }
}

struct av_fc_words
{
    uint32_t *data;
    size_t count;
    size_t capacity;
    int failed;
};

static inline void av_fc_push(struct av_fc_words *words, uint32_t value)
{
    uint32_t *grown;
    size_t capacity;

    if (words->failed)
        return;
    if (words->count == words->capacity)
    {
        capacity = words->capacity ? 2u * words->capacity : 256u;
        grown = (uint32_t *)realloc(words->data, capacity * sizeof(*grown));
        if (!grown)
        {
            words->failed = 1;
            return;
        }
        words->data = grown;
        words->capacity = capacity;
    }
    words->data[words->count++] = value;
}

static inline void av_fc_op(struct av_fc_words *words, uint32_t opcode, uint32_t length)
{
    av_fc_push(words, (length << 16) | opcode);
}

static inline void av_fc_op3(struct av_fc_words *words, uint32_t opcode, uint32_t a, uint32_t b, uint32_t c)
{
    av_fc_op(words, opcode, 4u);
    av_fc_push(words, a);
    av_fc_push(words, b);
    av_fc_push(words, c);
}

static inline void av_fc_op4(struct av_fc_words *words, uint32_t opcode, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    av_fc_op(words, opcode, 5u);
    av_fc_push(words, a);
    av_fc_push(words, b);
    av_fc_push(words, c);
    av_fc_push(words, d);
}

struct av_fc_module
{
    const uint32_t *words;
    size_t count;
    uint32_t bound;
    uint32_t version;
    size_t first_extension;
    size_t decorations_at;
    size_t types_end;
    size_t entry_at;
    uint32_t entry;
    uint32_t bool_type, uint_type, float_type, vec3_type, bvec3_type;
    uint32_t mask_input, mask_array, mask_element;
    uint32_t bary_input;
    uint32_t frag_coord, vec4_type, bvec4_type, long_type, uvec4_type;
    int has_capability, has_extension, has_int64, bary_shifted;
    size_t memory_model_at;
    uint32_t glsl, output_vertices, position_var, position_type;
    uint32_t push_var, push_pointer, push_struct, push_members;
    int push_tangled;
};

static inline int av_fc_is_annotation(uint32_t opcode)
{
    return opcode == AV_FC_OP_DECORATE || opcode == 72u || opcode == 73u || opcode == 74u || opcode == 75u
            || opcode == 332u || opcode == 5632u || opcode == 5633u;
}

static inline int av_fc_is_preamble(uint32_t opcode)
{
    return opcode == 2u || opcode == 3u || opcode == 4u || opcode == 5u || opcode == 6u || opcode == 7u
            || opcode == AV_FC_OP_EXTENSION || opcode == 11u || opcode == 14u || opcode == AV_FC_OP_ENTRY_POINT
            || opcode == 16u || opcode == AV_FC_OP_CAPABILITY || opcode == 330u || opcode == 331u;
}

static inline int av_fc_names(const uint32_t *words, size_t length, const char *name, size_t size)
{
    size_t bytes = length * sizeof(uint32_t);

    return bytes >= size && !memcmp(words, name, size);
}

static inline uint32_t av_fc_find_type(const struct av_fc_module *module, uint32_t opcode, uint32_t a, uint32_t b,
        int operands)
{
    size_t at, length;

    for (at = 5u; at < module->types_end; at += length)
    {
        length = module->words[at] >> 16;
        if ((module->words[at] & 0xffffu) != opcode || length != (size_t)(2 + operands))
            continue;
        if (operands >= 1 && module->words[at + 2] != a)
            continue;
        if (operands >= 2 && module->words[at + 3] != b)
            continue;
        return module->words[at + 1];
    }
    return 0;
}

static inline uint32_t av_fc_pointee(const struct av_fc_module *module, uint32_t pointer, uint32_t *storage)
{
    size_t at, length;

    for (at = 5u; at < module->types_end; at += length)
    {
        length = module->words[at] >> 16;
        if ((module->words[at] & 0xffffu) == AV_FC_OP_TYPE_POINTER && length == 4u && module->words[at + 1] == pointer)
        {
            *storage = module->words[at + 2];
            return module->words[at + 3];
        }
    }
    return 0;
}

static inline int av_fc_module_open(struct av_fc_module *module, const uint32_t *words, size_t count, uint32_t model)
{
    uint32_t opcode, mask_candidate = 0, bary_candidate = 0, frag_candidate = 0, pointer = 0, storage = 0, element = 0;
    uint32_t position_candidate = 0, i;
    size_t at, length;
    int entries = 0;

    memset(module, 0, sizeof(*module));
    if (!words || count < 5u || words[0] != 0x07230203u || !words[3] || words[3] > (1u << 22))
        return AV_FC_MALFORMED;
    module->words = words;
    module->count = count;
    module->bound = words[3];
    module->version = words[1];
    module->types_end = count;
    for (at = 5u; at < count; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (!length || at + length > count)
            return AV_FC_MALFORMED;
        if (opcode == AV_FC_OP_FUNCTION)
        {
            module->types_end = at;
            break;
        }
        if (opcode != AV_FC_OP_CAPABILITY && !module->first_extension)
            module->first_extension = at;
        if (av_fc_is_annotation(opcode))
            module->decorations_at = at + length;
        else if (!av_fc_is_preamble(opcode) && !module->decorations_at)
            module->decorations_at = at;
        if (opcode == AV_FC_OP_CAPABILITY && length == 2u && words[at + 1] == AV_FC_CAPABILITY_FRAGMENT_BARYCENTRIC)
            module->has_capability = 1;
        if (opcode == AV_FC_OP_CAPABILITY && length == 2u && words[at + 1] == AV_FC_CAPABILITY_INT64)
            module->has_int64 = 1;
        if (opcode == AV_FC_OP_EXTENSION && av_fc_names(words + at + 1, length - 1u, av_fc_extension,
                sizeof(av_fc_extension)))
            module->has_extension = 1;
        if (opcode == AV_FC_OP_EXT_INST_IMPORT && length >= 3u
                && av_fc_names(words + at + 2, length - 2u, av_fc_glsl, sizeof(av_fc_glsl)))
            module->glsl = words[at + 1];
        if (opcode == AV_FC_OP_MEMORY_MODEL)
            module->memory_model_at = at;
        if (opcode == AV_FC_OP_EXECUTION_MODE && length == 4u && words[at + 2] == AV_FC_MODE_OUTPUT_VERTICES)
            module->output_vertices = words[at + 3];
        if (opcode == AV_FC_OP_ENTRY_POINT && length >= 4u)
        {
            entries++;
            if (words[at + 1] == model)
            {
                module->entry_at = at;
                module->entry = words[at + 2];
            }
        }
        if (opcode == AV_FC_OP_DECORATE && length >= 4u && words[at + 2] == AV_FC_DEC_BUILTIN)
        {
            if (words[at + 3] == AV_FC_BUILTIN_SAMPLE_MASK)
                mask_candidate = words[at + 1];
            if (words[at + 3] == AV_FC_BUILTIN_BARY_COORD_NO_PERSP)
                bary_candidate = words[at + 1];
            if (words[at + 3] == AV_FC_BUILTIN_FRAG_COORD)
                frag_candidate = words[at + 1];
            if (words[at + 3] == AV_FC_BUILTIN_POSITION)
                position_candidate = words[at + 1];
        }
    }
    if (entries != 1 || !module->entry || module->types_end == count || !module->decorations_at)
        return AV_FC_UNSUPPORTED;
    for (at = 5u; at < module->types_end; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (opcode == AV_FC_OP_DECORATE && length >= 3u && bary_candidate && words[at + 1] == bary_candidate
                && (words[at + 2] == AV_FC_DEC_CENTROID || words[at + 2] == AV_FC_DEC_SAMPLE))
            module->bary_shifted = 1;
        if (opcode == AV_FC_OP_VARIABLE && length >= 4u && words[at + 3] == AV_FC_SC_INPUT)
        {
            if (words[at + 2] == mask_candidate)
            {
                module->mask_input = mask_candidate;
                pointer = words[at + 1];
            }
            if (words[at + 2] == bary_candidate)
                module->bary_input = bary_candidate;
            if (words[at + 2] == frag_candidate)
                module->frag_coord = frag_candidate;
        }
        if (opcode == AV_FC_OP_VARIABLE && length >= 4u && words[at + 3] == AV_FC_SC_OUTPUT
                && words[at + 2] == position_candidate)
        {
            module->position_var = position_candidate;
            module->position_type = words[at + 1];
        }
        if (opcode == AV_FC_OP_VARIABLE && length >= 4u && words[at + 3] == AV_FC_SC_PUSH_CONSTANT)
        {
            module->push_tangled |= !!module->push_var;
            module->push_var = words[at + 2];
            module->push_pointer = words[at + 1];
        }
    }
    if (module->bary_shifted)
        return AV_FC_UNSUPPORTED;
    if (module->position_var)
        module->position_type = av_fc_pointee(module, module->position_type, &storage);
    if (module->push_var)
        module->push_struct = av_fc_pointee(module, module->push_pointer, &storage);
    module->push_tangled |= module->push_var && !module->push_struct;
    /* The push data block moves behind every other type when the pixel shader adds the viewport to it, which only
     * pointers to it may follow. */
    for (at = 5u; at < module->types_end && module->push_struct; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (opcode == AV_FC_OP_TYPE_STRUCT && words[at + 1] == module->push_struct)
            module->push_members = (uint32_t)length - 2u;
        if (opcode != AV_FC_OP_TYPE_STRUCT && opcode != AV_FC_OP_TYPE_ARRAY && opcode != AV_FC_OP_TYPE_RUNTIME_ARRAY
                && opcode != AV_FC_OP_TYPE_FUNCTION)
            continue;
        for (i = 2u; i < length; i++)
            module->push_tangled |= words[at + i] == module->push_struct || words[at + i] == module->push_pointer;
    }
    module->bool_type = av_fc_find_type(module, AV_FC_OP_TYPE_BOOL, 0, 0, 0);
    module->uint_type = av_fc_find_type(module, AV_FC_OP_TYPE_INT, 32u, 0u, 2);
    module->long_type = av_fc_find_type(module, AV_FC_OP_TYPE_INT, 64u, 1u, 2);
    if (module->uint_type)
        module->uvec4_type = av_fc_find_type(module, AV_FC_OP_TYPE_VECTOR, module->uint_type, 4u, 2);
    module->float_type = av_fc_find_type(module, AV_FC_OP_TYPE_FLOAT, 32u, 0u, 1);
    if (module->float_type)
        module->vec3_type = av_fc_find_type(module, AV_FC_OP_TYPE_VECTOR, module->float_type, 3u, 2);
    if (module->float_type)
        module->vec4_type = av_fc_find_type(module, AV_FC_OP_TYPE_VECTOR, module->float_type, 4u, 2);
    if (module->bool_type)
    {
        module->bvec3_type = av_fc_find_type(module, AV_FC_OP_TYPE_VECTOR, module->bool_type, 3u, 2);
        module->bvec4_type = av_fc_find_type(module, AV_FC_OP_TYPE_VECTOR, module->bool_type, 4u, 2);
    }
    if (module->mask_input)
    {
        module->mask_array = av_fc_pointee(module, pointer, &storage);
        for (at = 5u; at < module->types_end && module->mask_array; at += length)
        {
            length = words[at] >> 16;
            if ((words[at] & 0xffffu) == AV_FC_OP_TYPE_ARRAY && length == 4u && words[at + 1] == module->mask_array)
                element = words[at + 2];
        }
        if (!element)
            return AV_FC_UNSUPPORTED;
        module->mask_element = element;
    }
    return AV_FC_OK;
}

static inline uint32_t av_fc_mask_signed(const struct av_fc_module *module)
{
    size_t at, length;

    for (at = 5u; at < module->types_end; at += length)
    {
        length = module->words[at] >> 16;
        if ((module->words[at] & 0xffffu) == AV_FC_OP_TYPE_INT && length == 4u
                && module->words[at + 1] == module->mask_element)
            return module->words[at + 3];
    }
    return 0;
}

static inline int av_fc_reads_mask_elsewhere(const struct av_fc_module *module)
{
    size_t at, length, i;
    uint32_t opcode;

    if (!module->mask_input)
        return 0;
    for (at = module->types_end; at < module->count; at += length)
    {
        length = module->words[at] >> 16;
        opcode = module->words[at] & 0xffffu;
        if (opcode == AV_FC_OP_LOAD || opcode == AV_FC_OP_ACCESS_CHAIN || opcode == AV_FC_OP_IN_BOUNDS_ACCESS_CHAIN
                || opcode == AV_FC_OP_PTR_ACCESS_CHAIN)
        {
            for (i = 4u; i < length; i++)
                if (module->words[at + i] == module->mask_input)
                    return 1;
            continue;
        }
        for (i = 1u; i < length; i++)
            if (module->words[at + i] == module->mask_input)
                return 1;
    }
    return 0;
}

static inline void av_fc_decorate_varying(struct av_lc_words *decorations, uint32_t target,
        const struct av_lc_varying *varying)
{
    if (varying->kind == AV_LC_KIND_LOCATION)
    {
        av_lc_emit(decorations, AV_LC_OP_DECORATE, 3, target, AV_LC_DEC_LOCATION, varying->location);
        if (varying->component)
            av_lc_emit(decorations, AV_LC_OP_DECORATE, 3, target, AV_LC_DEC_COMPONENT, varying->component);
        return;
    }
    av_lc_emit(decorations, AV_LC_OP_DECORATE, 3, target, AV_LC_DEC_BUILTIN,
            varying->kind == AV_LC_KIND_POSITION ? AV_LC_BUILTIN_POSITION
            : varying->kind == AV_LC_KIND_CLIP ? AV_LC_BUILTIN_CLIP_DISTANCE : AV_LC_BUILTIN_CULL_DISTANCE);
}

static inline uint32_t av_fc_extrapolation_of(const struct av_fc_pixel_inputs *inputs, const struct av_lc_varying *varying,
        uint32_t element, uint32_t column)
{
    uint32_t location = varying->location + element, bit = 1u << (varying->component + column);

    if (varying->scalar != AV_LC_FLOAT)
        return AV_FC_PROVOKING;
    if (location < AV_FC_LOCATIONS && (inputs->flat[location] & bit))
        return AV_FC_PROVOKING;
    if (location < AV_FC_LOCATIONS && (inputs->no_perspective[location] & bit))
        return AV_FC_ALONG_SCREEN;
    return AV_FC_ALONG_PLANE;
}

static inline uint32_t av_fc_extrapolation_of_distances(uint32_t interpolation)
{
    if (interpolation & AV_FC_FLAT)
        return AV_FC_PROVOKING;
    return (interpolation & AV_FC_NO_PERSPECTIVE) ? AV_FC_ALONG_SCREEN : AV_FC_ALONG_PLANE;
}

static inline void av_fc_load_varying(struct av_fc_geometry *g, const struct av_lc_varying *varying,
        const struct av_fc_pixel_inputs *inputs, uint32_t input, uint32_t output)
{
    struct av_lc_builder *b = g->b;
    uint32_t elements = varying->elements ? varying->elements : 1u, scalar_type = av_lc_type_scalar(b, varying->scalar);
    uint32_t path[3], depth, e, c, v;
    struct av_fc_scalar *scalar;

    for (e = 0; e < elements; e++)
        for (c = 0; c < varying->columns; c++)
        {
            scalar = &g->scalars[g->scalar_count++];
            depth = 0;
            if (varying->elements)
                path[1u + depth++] = e;
            if (varying->columns > 1u)
                path[1u + depth++] = c;
            scalar->pointer = av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_OUTPUT, scalar_type), output, depth, path + 1);
            scalar->extrapolation = av_fc_extrapolation_of(inputs, varying, e, c);
            for (v = 0; v < 3u; v++)
            {
                path[0] = v;
                scalar->values[v] = av_lc_load(b, scalar_type,
                        av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_INPUT, scalar_type), input, 1u + depth, path));
            }
        }
}

static inline void av_fc_load_distances(struct av_fc_geometry *g, uint32_t input, const struct av_lc_varying *varying,
        uint32_t planes, uint32_t distances[3][AV_FC_MOST_PLANES])
{
    struct av_lc_builder *b = g->b;
    uint32_t path[2], v, p;

    for (v = 0; v < 3u; v++)
        for (p = 0; p < planes; p++)
        {
            path[0] = v;
            path[1] = p;
            distances[v][p] = av_lc_load(b, g->f, av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_INPUT, g->f), input,
                    varying->elements ? 2u : 1u, path));
        }
}

static inline void av_fc_forward_distances(struct av_fc_geometry *g, uint32_t output, uint32_t count,
        uint32_t interpolation, uint32_t planes, uint32_t distances[3][AV_FC_MOST_PLANES])
{
    struct av_fc_scalar *scalar;
    uint32_t p, v;

    for (p = 0; p < count; p++)
    {
        scalar = &g->scalars[g->scalar_count++];
        scalar->pointer = av_fc_chain(g->b, av_lc_type_pointer(g->b, AV_LC_SC_OUTPUT, g->f), output, 1, &p);
        scalar->extrapolation = av_fc_extrapolation_of_distances(interpolation);
        for (v = 0; v < 3u; v++)
            scalar->values[v] = p < planes ? distances[v][p] : g->zero;
    }
}

static inline uint32_t av_fc_declare(struct av_fc_geometry *g, uint32_t storage, uint32_t type,
        uint32_t *interface_ids, uint32_t *interface_count)
{
    uint32_t id = av_lc_id(g->b);

    av_lc_emit(&g->b->globals, AV_LC_OP_VARIABLE, 3, av_lc_type_pointer(g->b, storage, type), id, storage);
    interface_ids[(*interface_count)++] = id;
    return id;
}

/* The viewport's half size, with y pointing down, and its center, from its size and center as they are pushed. */
static inline void av_fc_viewport_terms(struct av_fc_geometry *g, uint32_t viewport_value, uint32_t scale[2],
        uint32_t center[2])
{
    struct av_lc_builder *b = g->b;
    uint32_t c;

    for (c = 0; c < 2u; c++)
    {
        scale[c] = av_lc_binary(b, AV_LC_OP_FMUL, g->f, av_lc_extract(b, g->f, viewport_value, c),
                av_lc_const_float(b, c ? -0.5f : 0.5f));
        center[c] = av_lc_extract(b, g->f, viewport_value, 2u + c);
    }
}

/* A vertex in the rasterizer's fixed point, from window coordinates computed as the rasterizer computes them, with
 * the same arithmetic wherever the vertex is placed so that every primitive sharing it agrees on it; whether it has a
 * place there, in front of the eye and within reach of 64-bit edge functions; its 1 / w; and, where asked, its window
 * coordinates snapped to that fixed point, in pixels. */
static inline void av_fc_place_vertex(struct av_fc_geometry *g, struct av_lc_words *decorations,
        const uint32_t scale[2], const uint32_t center[2], uint32_t position, int snaps, uint32_t fixed[2],
        uint32_t *rcp_w, uint32_t *ok, uint32_t screen[2])
{
    struct av_lc_builder *b = g->b;
    uint32_t sint = av_lc_type_scalar(b, AV_LC_SINT), rounded[2], operand, window, w, c;

    w = av_lc_extract(b, g->f, position, 3);
    *rcp_w = av_lc_binary(b, AV_LC_OP_FDIV, g->f, g->one, w);
    *ok = av_lc_binary(b, AV_LC_OP_FORD_GREATER_THAN, g->boolean, w, g->zero);
    for (c = 0; c < 2u; c++)
    {
        window = av_fc_exact(decorations, av_lc_binary(b, AV_LC_OP_FADD, g->f, av_fc_exact(decorations,
                av_lc_binary(b, AV_LC_OP_FMUL, g->f, av_fc_exact(decorations, av_lc_binary(b, AV_LC_OP_FMUL, g->f,
                        av_lc_extract(b, g->f, position, c), *rcp_w)), scale[c])), center[c]));
        rounded[c] = av_fc_round(g, av_fc_exact(decorations, av_lc_binary(b, AV_LC_OP_FMUL, g->f, window,
                av_lc_const_float(b, AV_FC_SUBPIXELS))));
        *ok = av_fc_both(b, g->boolean, *ok, av_lc_binary(b, AV_LC_OP_FORD_LESS_THAN, g->boolean,
                av_fc_fabs(g, rounded[c]), av_lc_const_float(b, AV_FC_LARGEST_FIXED)));
        screen[c] = snaps ? av_lc_binary(b, AV_LC_OP_FMUL, g->f, rounded[c],
                av_lc_const_float(b, 1.0f / AV_FC_SUBPIXELS)) : 0;
    }
    for (c = 0; c < 2u; c++)
    {
        operand = av_fc_select(b, g->f, *ok, rounded[c], g->zero);
        fixed[c] = av_lc_value(b, AV_FC_OP_CONVERT_F_TO_S, sint, 1, &operand);
    }
}

/* A triangle in fixed point oriented so that its interior has positive edge functions, packed with its flags in two
 * vectors for the pixel shader, and whether it has no area there, which Direct3D does not rasterize. Top-left rule:
 * a left edge runs upwards, a top edge is horizontal and runs to the right. */
static inline void av_fc_pack_triangle(struct av_fc_geometry *g, uint32_t fixed[3][2], uint32_t valid,
        uint32_t triangle[2], uint32_t *degenerate)
{
    struct av_lc_builder *b = g->b;
    uint32_t sint = av_lc_type_scalar(b, AV_LC_SINT), uint_type = av_lc_type_uint(b);
    uint32_t long_type = av_lc_keyed(b, AV_LC_OP_TYPE_INT, 2, 64, 1, 0), uvec4 = av_lc_type_vector(b, uint_type, 4);
    uint32_t int_zero = av_lc_keyed(b, AV_LC_OP_CONSTANT, 2, sint, 0, 0), long_zero = av_fc_const_long(b, long_type, 0);
    uint32_t oriented[3][2], edges[2][2], operands[4], area, flip, flags, dx, dy, top_left, v, c, e;

    for (c = 0; c < 2u; c++)
        for (e = 0; e < 2u; e++)
        {
            operands[0] = av_lc_binary(b, AV_FC_OP_ISUB, sint, fixed[e + 1u][c], fixed[0][c]);
            edges[e][c] = av_lc_value(b, AV_FC_OP_S_CONVERT, long_type, 1, operands);
        }
    area = av_lc_binary(b, AV_FC_OP_ISUB, long_type, av_lc_binary(b, AV_FC_OP_IMUL, long_type, edges[0][0], edges[1][1]),
            av_lc_binary(b, AV_FC_OP_IMUL, long_type, edges[0][1], edges[1][0]));
    flip = av_lc_binary(b, AV_FC_OP_SLESS_THAN, g->boolean, area, long_zero);
    *degenerate = av_lc_binary(b, AV_LC_OP_LOGICAL_AND, g->boolean, valid,
            av_lc_binary(b, AV_FC_OP_IEQUAL, g->boolean, area, long_zero));
    for (c = 0; c < 2u; c++)
    {
        oriented[0][c] = fixed[0][c];
        oriented[1][c] = av_fc_select(b, sint, flip, fixed[2][c], fixed[1][c]);
        oriented[2][c] = av_fc_select(b, sint, flip, fixed[1][c], fixed[2][c]);
    }
    flags = av_fc_select(b, uint_type, valid, av_lc_const_uint(b, AV_FC_TRIANGLE_VALID), av_lc_const_uint(b, 0));
    for (e = 0; e < 3u; e++)
    {
        dx = av_lc_binary(b, AV_FC_OP_ISUB, sint, oriented[(e + 1u) % 3u][0], oriented[e][0]);
        dy = av_lc_binary(b, AV_FC_OP_ISUB, sint, oriented[(e + 1u) % 3u][1], oriented[e][1]);
        top_left = av_lc_binary(b, AV_FC_OP_LOGICAL_OR, g->boolean,
                av_lc_binary(b, AV_FC_OP_SLESS_THAN, g->boolean, dy, int_zero),
                av_lc_binary(b, AV_LC_OP_LOGICAL_AND, g->boolean, av_lc_binary(b, AV_FC_OP_IEQUAL, g->boolean, dy, int_zero),
                        av_lc_binary(b, AV_FC_OP_SGREATER_THAN, g->boolean, dx, int_zero)));
        flags = av_lc_binary(b, AV_FC_OP_BITWISE_OR, uint_type, flags, av_fc_select(b, uint_type, top_left,
                av_lc_const_uint(b, AV_FC_TRIANGLE_TOP_LEFT << e), av_lc_const_uint(b, 0)));
    }
    for (v = 0; v < 2u; v++)
        for (c = 0; c < 2u; c++)
            operands[2u * v + c] = av_lc_value(b, AV_FC_OP_BITCAST, uint_type, 1, &oriented[v][c]);
    triangle[0] = av_lc_value(b, AV_LC_OP_COMPOSITE_CONSTRUCT, uvec4, 4, operands);
    for (c = 0; c < 2u; c++)
        operands[c] = av_lc_value(b, AV_FC_OP_BITCAST, uint_type, 1, &oriented[2][c]);
    operands[2] = flags;
    operands[3] = av_lc_const_uint(b, 0);
    triangle[1] = av_lc_value(b, AV_LC_OP_COMPOSITE_CONSTRUCT, uvec4, 4, operands);
}

/* The geometry stage's triangle in the rasterizer's fixed point, from the viewport pushed to it, packed for the
 * pixel shader; also, for dilation, its window coordinates snapped to that fixed point, where each vertex with a
 * place there is then moved to; whether every vertex has a place in fixed point and whether the triangle has no
 * area there. */
static inline void av_fc_place_triangle(struct av_fc_geometry *g, struct av_lc_words *decorations,
        const struct av_fc_viewport *viewport, uint32_t push_var, uint32_t screen[3][2], uint32_t rcp_w[3],
        uint32_t *valid, uint32_t *degenerate)
{
    struct av_lc_builder *b = g->b;
    uint32_t fixed[3][2], scale[2], center[2], operands[4], zero_index = 0, ok, v, c;

    av_fc_viewport_terms(g, av_lc_load(b, g->v4, av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_PUSH_CONSTANT, g->v4),
            push_var, 1, &zero_index)), scale, center);
    *valid = 0;
    for (v = 0; v < 3u; v++)
    {
        av_fc_place_vertex(g, decorations, scale, center, g->positions[v],
                viewport->dilation > 0.0f, fixed[v], &rcp_w[v], &ok, screen[v]);
        *valid = av_fc_both(b, g->boolean, *valid, ok);
        if (viewport->dilation <= 0.0f)
            continue;
        for (c = 0; c < 4u; c++)
            operands[c] = av_lc_extract(b, g->f, g->positions[v], c);
        for (c = 0; c < 2u; c++)
            operands[c] = av_fc_select(b, g->f, ok, av_lc_binary(b, AV_LC_OP_FMUL, g->f, av_lc_binary(b, AV_LC_OP_FDIV,
                    g->f, av_lc_binary(b, AV_LC_OP_FSUB, g->f, screen[v][c], center[c]), scale[c]), operands[3]),
                    operands[c]);
        g->positions[v] = av_lc_value(b, AV_LC_OP_COMPOSITE_CONSTRUCT, g->v4, 4, operands);
    }
    av_fc_pack_triangle(g, fixed, *valid, g->triangle, degenerate);
}

/* A geometry stage that hands the pixel shader its triangle in the rasterizer's fixed point at layout->location,
 * so that the pixel shader computes the forced pattern's coverage with exact edge functions and the top-left rule
 * as a Direct3D rasterizer does; its barycentrics after that, as values interpolated with perspective that become
 * linear in screen space once multiplied by 1 / w, for a triangle with no place in fixed point (a vertex behind
 * the eye or past 2^21 pixels); and the clip distances of the last vertex stage, so that the pixel shader clips
 * each sample. The rasterizer neither clips nor culls: the stage culls the triangle on its cull distances, on
 * clip distances of NaN and where it has no area in fixed point, as Direct3D does.
 * With a dilation it grows each triangle by that distance to every side so that a rasterizer without
 * conservative rasterization runs the pixel shader on every pixel with a covered sample, extrapolating each
 * input as the pixel shader interpolates it. It snaps each vertex with a place in fixed point to Direct3D's 16.8
 * fixed point, from which the coverage is decided, and emits every point from the snapped vertices, so that the
 * dilated points lie on the grid of a device with 8 subpixel bits too and their barycentrics and inputs are those
 * of the plane through the snapped vertices Direct3D interpolates along; a triangle with no place in fixed point is
 * passed on undilated, its vertices that have a place snapped. */
static inline int av_fc_build_geometry_shader(const struct av_lc_varying *varyings, uint32_t count,
        const struct av_fc_pixel_inputs *inputs, const struct av_fc_layout *layout,
        const struct av_fc_viewport *viewport, uint32_t **out_words, size_t *out_count)
{
    struct av_lc_words head = {NULL, 0, 0, 0}, decorations = {NULL, 0, 0, 0}, result = {NULL, 0, 0, 0};
    struct av_lc_words sections[4];
    struct av_fc_geometry g;
    struct av_lc_builder *b;
    uint32_t interface_ids[96], ins[32], outs[32], screen[3][2], rcp_w[3];
    uint32_t interface_count = 0, position = UINT32_MAX, clip = UINT32_MAX, cull = UINT32_MAX, scalars = 0;
    uint32_t main_id, sint, primitive_in, clip_read = 0, cull_read = 0, push_var, push_type, culled = 0, valid = 0;
    uint32_t degenerate = 0, area = 0, flip = 0, type, elements, i, v, p, merge = 0, body, dilated, undilated, joined;
    int status = AV_FC_OK;

    *out_words = NULL;
    *out_count = 0;
    if (count > 32u || layout->clip_planes > AV_FC_MOST_PLANES || layout->cull_planes > AV_FC_MOST_PLANES
            || inputs->clip_distances > AV_FC_MOST_PLANES || inputs->cull_distances > AV_FC_MOST_PLANES)
        return AV_FC_UNSUPPORTED;
    for (i = 0; i < count; i++)
    {
        elements = varyings[i].elements ? varyings[i].elements : 1u;
        if (elements > 16u || varyings[i].columns > 4u)
            return AV_FC_UNSUPPORTED;
        if (varyings[i].kind == AV_LC_KIND_POSITION)
            position = i;
        else if (varyings[i].kind == AV_LC_KIND_CLIP)
            clip = i;
        else if (varyings[i].kind == AV_LC_KIND_CULL)
            cull = i;
        else
            scalars += elements * varyings[i].columns;
    }
    if (position == UINT32_MAX)
        return AV_FC_UNSUPPORTED;
    scalars += inputs->clip_distances + inputs->cull_distances;

    memset(&g, 0, sizeof(g));
    b = (struct av_lc_builder *)calloc(1, sizeof(*b));
    g.scalars = (struct av_fc_scalar *)calloc(scalars ? scalars : 1u, sizeof(*g.scalars));
    if (!b || !g.scalars)
    {
        free(b);
        free(g.scalars);
        return AV_FC_NO_MEMORY;
    }
    b->bound = 1;
    g.b = b;
    main_id = av_lc_id(b);
    g.glsl = av_lc_id(b);
    g.f = av_lc_type_float(b);
    g.v3 = av_lc_type_vector(b, g.f, 3);
    g.v4 = av_lc_type_vector(b, g.f, 4);
    g.boolean = av_lc_type_bool(b);
    g.zero = av_lc_const_float(b, 0.0f);
    g.one = av_lc_const_float(b, 1.0f);
    g.clip_planes = layout->clip_planes;
    g.cull_planes = layout->cull_planes;
    sint = av_lc_type_scalar(b, AV_LC_SINT);

    for (i = 0; i < count; i++)
    {
        type = av_lc_varying_type(b, &varyings[i]);
        if (varyings[i].elements)
            type = av_lc_type_array(b, type, varyings[i].elements);
        ins[i] = av_fc_declare(&g, AV_LC_SC_INPUT, av_lc_type_array(b, type, 3), interface_ids, &interface_count);
        av_fc_decorate_varying(&decorations, ins[i], &varyings[i]);
        outs[i] = 0;
        if (varyings[i].kind != AV_LC_KIND_LOCATION && varyings[i].kind != AV_LC_KIND_POSITION)
            continue;
        outs[i] = av_fc_declare(&g, AV_LC_SC_OUTPUT, type, interface_ids, &interface_count);
        av_fc_decorate_varying(&decorations, outs[i], &varyings[i]);
    }
    primitive_in = av_fc_declare(&g, AV_LC_SC_INPUT, sint, interface_ids, &interface_count);
    av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, primitive_in, AV_LC_DEC_BUILTIN, AV_LC_BUILTIN_PRIMITIVE_ID);
    g.primitive_out = av_fc_declare(&g, AV_LC_SC_OUTPUT, sint, interface_ids, &interface_count);
    av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, g.primitive_out, AV_LC_DEC_BUILTIN, AV_LC_BUILTIN_PRIMITIVE_ID);
    g.position_out = outs[position];
    for (i = 0; i < 2u; i++)
    {
        g.triangle_out[i] = av_fc_declare(&g, AV_LC_SC_OUTPUT, av_lc_type_vector(b, av_lc_type_uint(b), 4),
                interface_ids, &interface_count);
        av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, g.triangle_out[i], AV_LC_DEC_LOCATION, layout->location + i);
    }
    g.barycentric_out = av_fc_declare(&g, AV_LC_SC_OUTPUT, g.v3, interface_ids, &interface_count);
    av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, g.barycentric_out, AV_LC_DEC_LOCATION, layout->location + 2u);
    for (i = 0; i < (layout->clip_planes + 3u) / 4u; i++)
    {
        g.clip_out[i] = av_fc_declare(&g, AV_LC_SC_OUTPUT, g.v4, interface_ids, &interface_count);
        av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, g.clip_out[i], AV_LC_DEC_LOCATION, layout->location + 3u + i);
    }
    if (inputs->clip_distances)
    {
        clip_read = av_fc_declare(&g, AV_LC_SC_OUTPUT, av_lc_type_array(b, g.f, inputs->clip_distances),
                interface_ids, &interface_count);
        av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, clip_read, AV_LC_DEC_LOCATION, layout->clip_location);
    }
    if (inputs->cull_distances)
    {
        cull_read = av_fc_declare(&g, AV_LC_SC_OUTPUT, av_lc_type_array(b, g.f, inputs->cull_distances),
                interface_ids, &interface_count);
        av_lc_emit(&decorations, AV_LC_OP_DECORATE, 3, cull_read, AV_LC_DEC_LOCATION, layout->cull_location);
    }
    push_type = av_lc_id(b);
    av_lc_emit(&b->globals, AV_LC_OP_TYPE_STRUCT, 2, push_type, g.v4);
    push_var = av_lc_id(b);
    av_lc_emit(&b->globals, AV_LC_OP_VARIABLE, 3, av_lc_type_pointer(b, AV_LC_SC_PUSH_CONSTANT, push_type),
            push_var, AV_LC_SC_PUSH_CONSTANT);
    av_lc_emit(&decorations, AV_LC_OP_DECORATE, 2, push_type, AV_LC_DEC_BLOCK);
    av_lc_emit(&decorations, AV_LC_OP_MEMBER_DECORATE, 4, push_type, 0, AV_LC_DEC_OFFSET, viewport->push_offset);

    {
        uint32_t void_type = av_lc_type_void(b);

        av_lc_emit(&b->code, AV_LC_OP_FUNCTION, 4, void_type, main_id, 0,
                av_lc_keyed(b, AV_LC_OP_TYPE_FUNCTION, 1, void_type, 0, 0));
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, av_lc_id(b));
    }
    g.primitive = av_lc_load(b, sint, primitive_in);
    for (v = 0; v < 3u; v++)
        g.positions[v] = av_lc_load(b, g.v4,
                av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_INPUT, g.v4), ins[position], 1, &v));
    if (clip != UINT32_MAX)
        av_fc_load_distances(&g, ins[clip], &varyings[clip], layout->clip_planes, g.clip);
    if (cull != UINT32_MAX)
        av_fc_load_distances(&g, ins[cull], &varyings[cull], layout->cull_planes, g.cull);
    for (i = 0; i < count; i++)
        if (varyings[i].kind == AV_LC_KIND_LOCATION)
            av_fc_load_varying(&g, &varyings[i], inputs, ins[i], outs[i]);
    if (clip_read)
        av_fc_forward_distances(&g, clip_read, inputs->clip_distances, inputs->clip_interpolation,
                layout->clip_planes, g.clip);
    if (cull_read)
        av_fc_forward_distances(&g, cull_read, inputs->cull_distances, inputs->cull_interpolation,
                layout->cull_planes, g.cull);

    for (p = 0; p < layout->cull_planes; p++)
    {
        uint32_t outside = 0;

        for (v = 0; v < 3u; v++)
            outside = av_fc_both(b, g.boolean, outside, av_fc_not(b, g.boolean,
                    av_lc_binary(b, 190u, g.boolean, g.cull[v][p], g.zero)));
        culled = av_fc_either(b, g.boolean, culled, outside);
    }
    for (p = 0; p < layout->clip_planes; p++)
        for (v = 0; v < 3u; v++)
            culled = av_fc_either(b, g.boolean, culled, av_lc_value(b, 156u, g.boolean, 1, &g.clip[v][p]));

    av_fc_place_triangle(&g, &decorations, viewport, push_var, screen, rcp_w, &valid, &degenerate);
    culled = av_fc_either(b, g.boolean, culled, degenerate);
    if (viewport->dilation > 0.0f)
    {
        area = av_lc_binary(b, AV_LC_OP_FSUB, g.f,
                av_lc_binary(b, AV_LC_OP_FMUL, g.f, av_lc_binary(b, AV_LC_OP_FSUB, g.f, screen[1][0], screen[0][0]),
                        av_lc_binary(b, AV_LC_OP_FSUB, g.f, screen[2][1], screen[0][1])),
                av_lc_binary(b, AV_LC_OP_FMUL, g.f, av_lc_binary(b, AV_LC_OP_FSUB, g.f, screen[1][1], screen[0][1]),
                        av_lc_binary(b, AV_LC_OP_FSUB, g.f, screen[2][0], screen[0][0])));
        flip = av_lc_binary(b, AV_LC_OP_FORD_LESS_THAN, g.boolean, area, g.zero);
    }

    if (culled)
    {
        merge = av_lc_id(b);
        body = av_lc_id(b);
        av_lc_emit(&b->code, AV_LC_OP_SELECTION_MERGE, 2, merge, 0);
        av_lc_emit(&b->code, AV_LC_OP_BRANCH_CONDITIONAL, 3, culled, merge, body);
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, body);
    }
    if (viewport->dilation > 0.0f)
    {
        dilated = av_lc_id(b);
        undilated = av_lc_id(b);
        joined = av_lc_id(b);
        av_lc_emit(&b->code, AV_LC_OP_SELECTION_MERGE, 2, joined, 0);
        av_lc_emit(&b->code, AV_LC_OP_BRANCH_CONDITIONAL, 3, valid, dilated, undilated);
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, dilated);
        av_fc_emit_dilated(&g, screen, area, flip, rcp_w, viewport->dilation);
        av_lc_emit(&b->code, AV_LC_OP_BRANCH, 1, joined);
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, undilated);
        av_fc_emit_triangle(&g);
        av_lc_emit(&b->code, AV_LC_OP_BRANCH, 1, joined);
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, joined);
    }
    else
    {
        av_fc_emit_triangle(&g);
    }
    if (culled)
    {
        av_lc_emit(&b->code, AV_LC_OP_BRANCH, 1, merge);
        av_lc_emit(&b->code, AV_LC_OP_LABEL, 1, merge);
    }
    av_lc_emit(&b->code, AV_LC_OP_RETURN, 0);
    av_lc_emit(&b->code, AV_LC_OP_FUNCTION_END, 0);

    av_lc_emit(&head, AV_LC_OP_CAPABILITY, 1, 1u);
    av_lc_emit(&head, AV_LC_OP_CAPABILITY, 1, 2u);
    av_lc_emit(&head, AV_LC_OP_CAPABILITY, 1, AV_FC_CAPABILITY_INT64);
    if (clip != UINT32_MAX)
        av_lc_emit(&head, AV_LC_OP_CAPABILITY, 1, 32u);
    if (cull != UINT32_MAX)
        av_lc_emit(&head, AV_LC_OP_CAPABILITY, 1, 33u);
    av_lc_words_push(&head, (6u << 16) | AV_LC_OP_EXT_INST_IMPORT);
    av_lc_words_push(&head, g.glsl);
    av_lc_emit_string(&head, "GLSL.std.450");
    av_lc_emit(&head, AV_LC_OP_MEMORY_MODEL, 2, 0u, 1u);
    av_lc_words_push(&head, ((uint32_t)(5u + interface_count) << 16) | AV_LC_OP_ENTRY_POINT);
    av_lc_words_push(&head, 3u);
    av_lc_words_push(&head, main_id);
    av_lc_emit_string(&head, "main");
    av_lc_words_append(&head, interface_ids, interface_count);
    av_lc_emit(&head, AV_LC_OP_EXECUTION_MODE, 3, main_id, 0u, 1u);
    av_lc_emit(&head, AV_LC_OP_EXECUTION_MODE, 2, main_id, 22u);
    av_lc_emit(&head, AV_LC_OP_EXECUTION_MODE, 2, main_id, 29u);
    av_lc_emit(&head, AV_LC_OP_EXECUTION_MODE, 3, main_id, 26u, viewport->dilation > 0.0f ? 9u : 3u);

    sections[0] = head;
    sections[1] = decorations;
    sections[2] = b->globals;
    sections[3] = b->code;
    av_lc_assemble(&result, b->bound, sections, 4);
    if (result.failed || b->failed)
        status = AV_FC_NO_MEMORY;

    free(head.data);
    free(decorations.data);
    free(b->globals.data);
    free(b->code.data);
    free(b);
    free(g.scalars);
    if (status != AV_FC_OK)
    {
        free(result.data);
        return status;
    }
    *out_words = result.data;
    *out_count = result.count;
    return AV_FC_OK;
}

/* The triangle's edge functions at the pixel center, exact in 64 bits from the fixed point the geometry stage hands
 * the pixel shader, less one on an edge that is neither top nor left, so that a sample on an edge two triangles
 * share is covered by exactly one of them; their steps per subpixel; and whether the triangle has a place in
 * fixed point at all. */
/* The last vertex stage with one more output at the given location: the clip position of each vertex, which the
 * pixel shader reads per vertex to place its primitive in fixed point itself, written wherever a geometry shader
 * emits a vertex or the entry point of a vertex or tessellation evaluation stage returns. Also the most vertices a
 * geometry shader emits. */
static inline int av_fc_hand_positions(const uint32_t *words, size_t count, uint32_t model, uint32_t location,
        uint32_t **out_words, size_t *out_count, uint32_t *output_vertices)
{
    struct av_fc_words out = {NULL, 0, 0, 0}, globals = {NULL, 0, 0, 0};
    uint32_t bound, pointer, output, loaded, opcode;
    struct av_fc_module module;
    int status, in_entry = 0, writes;
    size_t at, length, i;

    *out_words = NULL;
    *out_count = 0;
    *output_vertices = 0;
    if ((status = av_fc_module_open(&module, words, count, model)))
        return status;
    if (!module.position_var || !module.vec4_type || module.position_type != module.vec4_type)
        return AV_FC_UNSUPPORTED;
    bound = module.bound;
    pointer = bound++;
    av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, pointer, AV_FC_SC_OUTPUT, module.vec4_type);
    output = bound++;
    av_fc_op3(&globals, AV_FC_OP_VARIABLE, pointer, output, AV_FC_SC_OUTPUT);

    for (i = 0; i < 5u; i++)
        av_fc_push(&out, words[i]);
    for (at = 5u; at < count; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (at == module.decorations_at)
            av_fc_op3(&out, AV_FC_OP_DECORATE, output, AV_FC_DEC_LOCATION, location);
        if (at == module.types_end)
            for (i = 0; i < globals.count; i++)
                av_fc_push(&out, globals.data[i]);
        if (at == module.entry_at)
        {
            av_fc_push(&out, ((uint32_t)(length + 1u) << 16) | opcode);
            for (i = 1u; i < length; i++)
                av_fc_push(&out, words[at + i]);
            av_fc_push(&out, output);
            continue;
        }
        if (opcode == AV_FC_OP_FUNCTION && length == 5u)
            in_entry = words[at + 2] == module.entry;
        if (opcode == AV_FC_OP_FUNCTION_END)
            in_entry = 0;
        if (model == AV_FC_MODEL_GEOMETRY)
            writes = opcode == AV_FC_OP_EMIT_VERTEX || opcode == AV_FC_OP_EMIT_STREAM_VERTEX;
        else
            writes = in_entry && opcode == AV_FC_OP_RETURN;
        if (writes)
        {
            loaded = bound++;
            av_fc_op3(&out, AV_FC_OP_LOAD, module.vec4_type, loaded, module.position_var);
            av_fc_op(&out, AV_FC_OP_STORE, 3u);
            av_fc_push(&out, output);
            av_fc_push(&out, loaded);
        }
        for (i = 0; i < length; i++)
            av_fc_push(&out, words[at + i]);
    }
    status = out.failed || globals.failed ? AV_FC_NO_MEMORY : AV_FC_OK;
    free(globals.data);
    if (status)
    {
        free(out.data);
        return status;
    }
    out.data[3] = bound;
    *out_words = out.data;
    *out_count = out.count;
    *output_vertices = module.output_vertices;
    return AV_FC_OK;
}

/* The primitive the pixel shader places itself, from the clip positions av_fc_hand_positions hands it per vertex at
 * location and the viewport it reads from push data at push_offset. */
enum av_fc_primitive
{
    AV_FC_PRIMITIVE_TRIANGLE = 0,
    AV_FC_PRIMITIVE_POINT,
};

struct av_fc_vertices
{
    uint32_t location;
    uint32_t push_offset;
    uint32_t primitive;
};

/* The primitive in fixed point as triangles packed as a geometry stage packs one, and whether it has no area. */
struct av_fc_placed
{
    uint32_t triangles[2][2];
    uint32_t count;
    uint32_t empty;
};

static inline void av_fc_append(struct av_fc_words *to, const struct av_lc_words *from)
{
    size_t i;

    if (from->failed)
        to->failed = 1;
    for (i = 0; i < from->count; i++)
        av_fc_push(to, from->data[i]);
}

/* A builder that adds to a module reuses the module's scalar and vector types, which SPIR-V declares only once. */
static inline void av_fc_seed_types(struct av_lc_builder *b, const uint32_t *words, size_t begin, size_t end)
{
    struct av_lc_type_key *key;
    size_t at, length;
    uint32_t opcode;

    for (at = begin; at < end; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (!length)
            return;
        if (!(opcode == AV_FC_OP_TYPE_BOOL && length == 2u) && !(opcode == AV_FC_OP_TYPE_INT && length == 4u)
                && !(opcode == AV_FC_OP_TYPE_FLOAT && length == 3u) && !(opcode == AV_FC_OP_TYPE_VECTOR && length == 4u))
            continue;
        if (b->key_count == sizeof(b->keys) / sizeof(b->keys[0]))
        {
            b->failed = 1;
            return;
        }
        key = &b->keys[b->key_count++];
        key->opcode = opcode;
        key->id = words[at + 1];
        key->a = length > 2u ? words[at + 2] : 0;
        key->b = length > 3u ? words[at + 3] : 0;
        key->c = 0;
    }
}

/* The pixel shader's primitive in the rasterizer's fixed point, each vertex placed with the arithmetic of the
 * geometry stage: a triangle, or a point as Direct3D rasterizes one, a square of a pixel's size around it drawn as
 * two triangles in a Z pattern, whose shared edge the top-left rule gives to one of them. */
static inline int av_fc_place_in_pixel_shader(const struct av_fc_module *module, const struct av_fc_vertices *vertices,
        uint32_t push_var, uint32_t push_member, uint32_t glsl, uint32_t *bound, struct av_fc_words *globals,
        struct av_fc_words *decorations, struct av_fc_words *entry_ids, struct av_fc_words *block,
        struct av_fc_placed *placed)
{
    static const uint32_t halves[2][3] = {{0u, 1u, 2u}, {1u, 3u, 2u}};
    uint32_t fixed[3][2], corners[4][2], triangle[3][2], scale[2], center[2], screen[2], position, rcp_w, ok;
    uint32_t sint, input, half, empty, valid = 0, points, v, c, t;
    struct av_lc_words added = {NULL, 0, 0, 0};
    struct av_fc_geometry g;
    struct av_lc_builder *b;
    int status;

    memset(placed, 0, sizeof(*placed));
    if (!(b = (struct av_lc_builder *)calloc(1, sizeof(*b))))
        return AV_FC_NO_MEMORY;
    b->bound = *bound;
    av_fc_seed_types(b, module->words, 5u, module->types_end);
    av_fc_seed_types(b, globals->data, 0u, globals->count);
    memset(&g, 0, sizeof(g));
    g.b = b;
    g.glsl = glsl;
    g.f = av_lc_type_float(b);
    g.v4 = av_lc_type_vector(b, g.f, 4);
    g.boolean = av_lc_type_bool(b);
    g.zero = av_lc_const_float(b, 0.0f);
    g.one = av_lc_const_float(b, 1.0f);
    sint = av_lc_type_scalar(b, AV_LC_SINT);

    input = av_lc_id(b);
    av_lc_emit(&b->globals, AV_LC_OP_VARIABLE, 3, av_lc_type_pointer(b, AV_LC_SC_INPUT, av_lc_type_array(b, g.v4, 3)),
            input, AV_LC_SC_INPUT);
    av_lc_emit(&added, AV_LC_OP_DECORATE, 3, input, AV_LC_DEC_LOCATION, vertices->location);
    av_lc_emit(&added, AV_LC_OP_DECORATE, 2, input, AV_FC_DEC_PER_VERTEX);
    av_fc_push(entry_ids, input);

    av_fc_viewport_terms(&g, av_lc_load(b, g.v4, av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_PUSH_CONSTANT, g.v4),
            push_var, 1, &push_member)), scale, center);
    points = vertices->primitive == AV_FC_PRIMITIVE_POINT ? 1u : 3u;
    for (v = 0; v < points; v++)
    {
        position = av_lc_load(b, g.v4, av_fc_chain(b, av_lc_type_pointer(b, AV_LC_SC_INPUT, g.v4), input, 1, &v));
        av_fc_place_vertex(&g, &added, scale, center, position, 0, fixed[v], &rcp_w, &ok, screen);
        valid = av_fc_both(b, g.boolean, valid, ok);
    }
    if (vertices->primitive == AV_FC_PRIMITIVE_POINT)
    {
        half = av_lc_keyed(b, AV_LC_OP_CONSTANT, 2, sint, (uint32_t)(AV_FC_SUBPIXELS / 2.0f), 0);
        for (v = 0; v < 4u; v++)
            for (c = 0; c < 2u; c++)
                corners[v][c] = av_lc_binary(b, v & (1u << c) ? AV_FC_OP_IADD : AV_FC_OP_ISUB, sint, fixed[0][c], half);
        for (t = 0; t < 2u; t++)
        {
            for (v = 0; v < 3u; v++)
                for (c = 0; c < 2u; c++)
                    triangle[v][c] = corners[halves[t][v]][c];
            av_fc_pack_triangle(&g, triangle, valid, placed->triangles[t], &empty);
        }
        placed->count = 2u;
    }
    else
    {
        av_fc_pack_triangle(&g, fixed, valid, placed->triangles[0], &placed->empty);
        placed->count = 1u;
    }

    av_fc_append(globals, &b->globals);
    av_fc_append(block, &b->code);
    av_fc_append(decorations, &added);
    *bound = b->bound;
    status = b->failed ? AV_FC_NO_MEMORY : AV_FC_OK;
    free(b->globals.data);
    free(b->code.data);
    free(added.data);
    free(b);
    return status;
}

struct av_fc_fixed
{
    uint32_t valid;
    uint32_t value[3], dx[3], dy[3];
};

static inline uint32_t av_fc_fixed_op(struct av_fc_words *block, uint32_t *bound, uint32_t opcode, uint32_t type,
        uint32_t x, uint32_t y)
{
    uint32_t id = (*bound)++;

    av_fc_op4(block, opcode, type, id, x, y);
    return id;
}

static inline uint32_t av_fc_fixed_unary(struct av_fc_words *block, uint32_t *bound, uint32_t opcode, uint32_t type,
        uint32_t x)
{
    uint32_t id = (*bound)++;

    av_fc_op3(block, opcode, type, id, x);
    return id;
}

static inline uint32_t av_fc_fixed_constant(struct av_fc_words *globals, uint32_t *bound, uint32_t type, int64_t value)
{
    uint32_t id = (*bound)++;

    av_fc_op(globals, AV_FC_OP_CONSTANT, 5u);
    av_fc_push(globals, type);
    av_fc_push(globals, id);
    av_fc_push(globals, (uint32_t)((uint64_t)value & 0xffffffffu));
    av_fc_push(globals, (uint32_t)((uint64_t)value >> 32));
    return id;
}

static inline uint32_t av_fc_fixed_constant32(struct av_fc_words *globals, uint32_t *bound, uint32_t type,
        uint32_t value)
{
    uint32_t id = (*bound)++;

    av_fc_op3(globals, AV_FC_OP_CONSTANT, type, id, value);
    return id;
}

static inline uint32_t av_fc_flag_set(const struct av_fc_module *module, struct av_fc_words *globals,
        struct av_fc_words *block, uint32_t *bound, uint32_t flags, uint32_t flag, uint32_t zero_uint)
{
    uint32_t bit = (*bound)++;

    av_fc_op3(globals, AV_FC_OP_CONSTANT, module->uint_type, bit, flag);
    return av_fc_fixed_op(block, bound, AV_FC_OP_INOT_EQUAL, module->bool_type,
            av_fc_fixed_op(block, bound, AV_FC_OP_BITWISE_AND, module->uint_type, flags, bit), zero_uint);
}

static inline void av_fc_load_fixed(const struct av_fc_module *module, struct av_fc_words *globals,
        struct av_fc_words *block, uint32_t *bound, uint32_t frag_value, const uint32_t loaded[2], uint32_t zero_uint,
        uint32_t long_zero, struct av_fc_fixed *fixed)
{
    uint32_t words[7], x[3], y[3], center[2], scale = (*bound)++, one, top_left, value, bias, i, e, a, n;
    const uint32_t long_type = module->long_type;

    av_fc_op3(globals, AV_FC_OP_CONSTANT, module->float_type, scale, av_lc_float_bits(AV_FC_SUBPIXELS));
    one = av_fc_fixed_constant(globals, bound, long_type, 1);
    for (i = 0; i < 2u; i++)
    {
        center[i] = (*bound)++;
        av_fc_op4(block, AV_FC_OP_COMPOSITE_EXTRACT, module->float_type, center[i], frag_value, i);
        center[i] = av_fc_fixed_unary(block, bound, AV_FC_OP_CONVERT_F_TO_S, long_type,
                av_fc_fixed_op(block, bound, AV_FC_OP_FMUL, module->float_type, center[i], scale));
    }
    for (i = 0; i < 7u; i++)
    {
        words[i] = (*bound)++;
        av_fc_op4(block, AV_FC_OP_COMPOSITE_EXTRACT, module->uint_type, words[i], loaded[i / 4u], i % 4u);
    }
    for (i = 0; i < 3u; i++)
    {
        x[i] = av_fc_fixed_unary(block, bound, AV_FC_OP_S_CONVERT, long_type, words[2u * i]);
        y[i] = av_fc_fixed_unary(block, bound, AV_FC_OP_S_CONVERT, long_type, words[2u * i + 1u]);
    }
    fixed->valid = av_fc_flag_set(module, globals, block, bound, words[6], AV_FC_TRIANGLE_VALID, zero_uint);
    for (e = 0; e < 3u; e++)
    {
        a = e;
        n = (e + 1u) % 3u;
        fixed->dx[e] = av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type, x[n], x[a]);
        fixed->dy[e] = av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type, y[n], y[a]);
        value = av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type,
                av_fc_fixed_op(block, bound, AV_FC_OP_IMUL, long_type, fixed->dx[e],
                        av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type, center[1], y[a])),
                av_fc_fixed_op(block, bound, AV_FC_OP_IMUL, long_type, fixed->dy[e],
                        av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type, center[0], x[a])));
        top_left = av_fc_flag_set(module, globals, block, bound, words[6], AV_FC_TRIANGLE_TOP_LEFT << e, zero_uint);
        bias = (*bound)++;
        av_fc_op(block, AV_FC_OP_SELECT, 6u);
        av_fc_push(block, long_type);
        av_fc_push(block, bias);
        av_fc_push(block, top_left);
        av_fc_push(block, long_zero);
        av_fc_push(block, one);
        fixed->value[e] = av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, long_type, value, bias);
    }
}

/* Whether a sample at the given offset from the pixel center, in subpixels, is inside the triangle. */
static inline uint32_t av_fc_fixed_covers(const struct av_fc_module *module, struct av_fc_words *globals,
        struct av_fc_words *block, uint32_t *bound, const struct av_fc_fixed *fixed, int64_t x, int64_t y,
        uint32_t long_zero)
{
    uint32_t offset_x = av_fc_fixed_constant(globals, bound, module->long_type, x);
    uint32_t offset_y = av_fc_fixed_constant(globals, bound, module->long_type, y);
    uint32_t inside = 0, at, e;

    for (e = 0; e < 3u; e++)
    {
        at = av_fc_fixed_op(block, bound, AV_FC_OP_IADD, module->long_type, fixed->value[e],
                av_fc_fixed_op(block, bound, AV_FC_OP_ISUB, module->long_type,
                        av_fc_fixed_op(block, bound, AV_FC_OP_IMUL, module->long_type, fixed->dx[e], offset_y),
                        av_fc_fixed_op(block, bound, AV_FC_OP_IMUL, module->long_type, fixed->dy[e], offset_x)));
        at = av_fc_fixed_op(block, bound, AV_FC_OP_SGREATER_THAN_EQUAL, module->bool_type, at, long_zero);
        inside = inside ? av_fc_fixed_op(block, bound, AV_FC_OP_LOGICAL_AND, module->bool_type, inside, at) : at;
    }
    return inside;
}

/* The sample of the device's own standard pattern of the given count nearest to a sample of the forced pattern, the
 * first of those as near, or the pixel center where the device rasterizes one sample. */
static inline uint32_t av_fc_nearest_sample(uint32_t samples, uint32_t sample, uint32_t device_samples)
{
    const int8_t *forced = av_fc_pattern(samples), *own = av_fc_pattern(device_samples);
    int32_t dx, dy, distance, best = INT32_MAX;
    uint32_t nearest = 0, d;

    for (d = 0; own && forced && d < device_samples; d++)
    {
        dx = forced[2u * sample] - own[2u * d];
        dy = forced[2u * sample + 1u] - own[2u * d + 1u];
        distance = dx * dx + dy * dy;
        if (distance < best)
        {
            best = distance;
            nearest = d;
        }
    }
    return nearest;
}

/* The pixel shader with the coverage of the forced pattern computed from its triangle, written where it reads its
 * coverage, and the invocation ended where no sample of the pattern is covered. With a layout, the triangle is the
 * one av_fc_build_geometry_shader hands it in fixed point, whose edge functions decide each sample exactly, with
 * the top-left rule, as a Direct3D rasterizer does; or, where that triangle has no place in fixed point, the
 * barycentrics that stage hands it, times 1 / w; and a sample is covered only where the clip distances it hands
 * are not negative either. The pixel shader then reads its clip and cull distances where that stage writes them.
 * Without a layout the triangle is the fragment shader barycentrics of the rasterized triangle, which decide a
 * sample on an edge by rounding rather than by the top-left rule. With vertices instead, the pixel shader places its
 * primitive in fixed point itself, from the clip positions its last vertex stage hands it per vertex and the
 * viewport it reads from push data, which it adds to its push data block, and decides each sample as with a layout.
 * With device_samples instead, where nothing hands the pixel shader its primitive, each sample of the pattern takes
 * the coverage the device rasterizes at the nearest sample of its own pattern of that count. */
static inline int av_fc_compute_coverage(const uint32_t *words, size_t count, uint32_t samples,
        const struct av_fc_layout *layout, const struct av_fc_vertices *vertices, uint32_t device_samples,
        uint32_t **out_words, size_t *out_count)
{
    struct av_fc_words out = {NULL, 0, 0, 0}, globals = {NULL, 0, 0, 0}, block = {NULL, 0, 0, 0};
    struct av_fc_words decorations = {NULL, 0, 0, 0}, entry_ids = {NULL, 0, 0, 0};
    uint32_t coverage_input = 0, clip_inputs[AV_FC_MOST_PLANES / 4u], clip_value[AV_FC_MOST_PLANES / 4u];
    uint32_t clip_dx[AV_FC_MOST_PLANES / 4u], clip_dy[AV_FC_MOST_PLANES / 4u], clip_vectors = 0, frag = 0;
    uint32_t input_vec4_pointer = 0, zero_vec4 = 0, loaded, frag_value, frag_w, j;
    struct av_fc_module module;
    uint32_t bound, input_vec3_pointer, private_array_pointer = 0, private_element_pointer = 0, mask_private = 0;
    uint32_t zero_float, zero_vec3, zero_uint, bit, offset_x, offset_y, barycentric, dx = 0, dy = 0, scaled_x, scaled_y;
    uint32_t moved, at_sample, inside, all_inside, chosen, mask, next_mask, element, stored, is_zero;
    uint32_t kill_label = 0, continue_label = 0, entry_label = 0, opcode, signed_mask = 0, zero_index = 0;
    uint32_t bary, sample, triangle_inputs[2], input_uvec4_pointer, long_zero = 0;
    const int8_t *pattern = av_fc_pattern(samples);
    struct av_fc_words relocated = {NULL, 0, 0, 0};
    uint32_t push_var = 0, push_member = 0, glsl = 0, not_empty = 0, loaded_triangle[2], push_type, push_pointer;
    struct av_fc_fixed fixed, fixed_other;
    struct av_fc_placed placed;
    const int fixed_point = layout || vertices;
    uint32_t mask_source = 0, mask_pointer = 0, device_mask = 0, one_uint, mask_array;
    size_t at, length, i;
    int status, in_entry = 0, entry_open = 0;
    union
    {
        float value;
        uint32_t bits;
    } number;

    memset(&fixed, 0, sizeof(fixed));
    memset(&fixed_other, 0, sizeof(fixed_other));
    memset(&placed, 0, sizeof(placed));
    *out_words = NULL;
    *out_count = 0;
    if (!pattern || (layout && (vertices || layout->clip_planes > AV_FC_MOST_PLANES))
            || (vertices && vertices->primitive > AV_FC_PRIMITIVE_POINT)
            || (device_samples && (fixed_point || (device_samples > 1u && !av_fc_pattern(device_samples)))))
        return AV_FC_UNSUPPORTED;
    if ((status = av_fc_module_open(&module, words, count, AV_FC_MODEL_FRAGMENT)))
        return status;
    if (av_fc_reads_mask_elsewhere(&module) || (vertices && (module.push_tangled || !module.memory_model_at)))
        return AV_FC_UNSUPPORTED;
    bound = module.bound;
    if (!module.bool_type)
    {
        module.bool_type = bound++;
        av_fc_op(&globals, AV_FC_OP_TYPE_BOOL, 2u);
        av_fc_push(&globals, module.bool_type);
    }
    if (!module.uint_type)
    {
        module.uint_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_INT, module.uint_type, 32u, 0u);
    }
    if (!module.float_type)
    {
        module.float_type = bound++;
        av_fc_op(&globals, AV_FC_OP_TYPE_FLOAT, 3u);
        av_fc_push(&globals, module.float_type);
        av_fc_push(&globals, 32u);
    }
    if (!module.vec3_type)
    {
        module.vec3_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_VECTOR, module.vec3_type, module.float_type, 3u);
    }
    if (!module.bvec3_type)
    {
        module.bvec3_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_VECTOR, module.bvec3_type, module.bool_type, 3u);
    }
    if (fixed_point && !module.vec4_type)
    {
        module.vec4_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_VECTOR, module.vec4_type, module.float_type, 4u);
    }
    if (fixed_point && !module.bvec4_type)
    {
        module.bvec4_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_VECTOR, module.bvec4_type, module.bool_type, 4u);
    }
    if (fixed_point && !module.long_type)
    {
        module.long_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_INT, module.long_type, 64u, 1u);
    }
    if (fixed_point && !module.uvec4_type)
    {
        module.uvec4_type = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_VECTOR, module.uvec4_type, module.uint_type, 4u);
    }
    bary = module.bary_input;
    if (layout)
    {
        input_uvec4_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, input_uvec4_pointer, AV_FC_SC_INPUT, module.uvec4_type);
        for (j = 0; j < 2u; j++)
        {
            triangle_inputs[j] = bound++;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_uvec4_pointer, triangle_inputs[j], AV_FC_SC_INPUT);
            av_fc_op3(&decorations, AV_FC_OP_DECORATE, triangle_inputs[j], AV_FC_DEC_LOCATION, layout->location + j);
            av_fc_op(&decorations, AV_FC_OP_DECORATE, 3u);
            av_fc_push(&decorations, triangle_inputs[j]);
            av_fc_push(&decorations, AV_FC_DEC_FLAT);
            av_fc_push(&entry_ids, triangle_inputs[j]);
        }
        input_vec3_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, input_vec3_pointer, AV_FC_SC_INPUT, module.vec3_type);
        coverage_input = bound++;
        av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_vec3_pointer, coverage_input, AV_FC_SC_INPUT);
        av_fc_op3(&decorations, AV_FC_OP_DECORATE, coverage_input, AV_FC_DEC_LOCATION, layout->location + 2u);
        av_fc_push(&entry_ids, coverage_input);
        input_vec4_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, input_vec4_pointer, AV_FC_SC_INPUT, module.vec4_type);
        clip_vectors = (layout->clip_planes + 3u) / 4u;
        for (j = 0; j < clip_vectors; j++)
        {
            clip_inputs[j] = bound++;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_vec4_pointer, clip_inputs[j], AV_FC_SC_INPUT);
            av_fc_op3(&decorations, AV_FC_OP_DECORATE, clip_inputs[j], AV_FC_DEC_LOCATION, layout->location + 3u + j);
            av_fc_push(&entry_ids, clip_inputs[j]);
        }
        frag = module.frag_coord;
        if (!frag)
        {
            frag = bound++;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_vec4_pointer, frag, AV_FC_SC_INPUT);
            av_fc_op3(&decorations, AV_FC_OP_DECORATE, frag, AV_FC_DEC_BUILTIN, AV_FC_BUILTIN_FRAG_COORD);
            av_fc_push(&entry_ids, frag);
        }
    }
    if (vertices)
    {
        input_vec4_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, input_vec4_pointer, AV_FC_SC_INPUT, module.vec4_type);
        frag = module.frag_coord;
        if (!frag)
        {
            frag = bound++;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_vec4_pointer, frag, AV_FC_SC_INPUT);
            av_fc_op3(&decorations, AV_FC_OP_DECORATE, frag, AV_FC_DEC_BUILTIN, AV_FC_BUILTIN_FRAG_COORD);
            av_fc_push(&entry_ids, frag);
        }
        push_var = module.push_var;
        push_member = module.push_members;
        push_type = module.push_struct;
        if (!push_var)
        {
            push_type = bound++;
            av_fc_op(&globals, AV_FC_OP_TYPE_STRUCT, 3u);
            av_fc_push(&globals, push_type);
            av_fc_push(&globals, module.vec4_type);
            push_pointer = bound++;
            av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, push_pointer, AV_FC_SC_PUSH_CONSTANT, push_type);
            push_var = bound++;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, push_pointer, push_var, AV_FC_SC_PUSH_CONSTANT);
            av_fc_op(&decorations, AV_FC_OP_DECORATE, 3u);
            av_fc_push(&decorations, push_type);
            av_fc_push(&decorations, AV_FC_DEC_BLOCK);
            if (module.version >= 0x00010400u)
                av_fc_push(&entry_ids, push_var);
        }
        av_fc_op4(&decorations, AV_FC_OP_MEMBER_DECORATE, push_type, push_member, AV_FC_DEC_OFFSET,
                vertices->push_offset);
        glsl = module.glsl ? module.glsl : bound++;
    }
    if (device_samples)
    {
        mask_source = module.mask_input;
        mask_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, mask_pointer, AV_FC_SC_INPUT,
                mask_source ? module.mask_element : module.uint_type);
        if (!mask_source)
        {
            one_uint = bound++;
            av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.uint_type, one_uint, 1u);
            mask_array = bound++;
            av_fc_op3(&globals, AV_FC_OP_TYPE_ARRAY, mask_array, module.uint_type, one_uint);
            av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, bound, AV_FC_SC_INPUT, mask_array);
            mask_source = bound + 1u;
            av_fc_op3(&globals, AV_FC_OP_VARIABLE, bound, mask_source, AV_FC_SC_INPUT);
            bound += 2u;
            av_fc_op3(&decorations, AV_FC_OP_DECORATE, mask_source, AV_FC_DEC_BUILTIN, AV_FC_BUILTIN_SAMPLE_MASK);
            av_fc_op(&decorations, AV_FC_OP_DECORATE, 3u);
            av_fc_push(&decorations, mask_source);
            av_fc_push(&decorations, AV_FC_DEC_FLAT);
            av_fc_push(&entry_ids, mask_source);
        }
    }
    if (!layout && !device_samples && !bary)
    {
        input_vec3_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, input_vec3_pointer, AV_FC_SC_INPUT, module.vec3_type);
        bary = bound++;
        av_fc_op3(&globals, AV_FC_OP_VARIABLE, input_vec3_pointer, bary, AV_FC_SC_INPUT);
        av_fc_op3(&decorations, AV_FC_OP_DECORATE, bary, AV_FC_DEC_BUILTIN, AV_FC_BUILTIN_BARY_COORD_NO_PERSP);
        av_fc_push(&entry_ids, bary);
    }
    if (module.mask_input)
    {
        signed_mask = av_fc_mask_signed(&module);
        private_array_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, private_array_pointer, AV_FC_SC_PRIVATE, module.mask_array);
        private_element_pointer = bound++;
        av_fc_op3(&globals, AV_FC_OP_TYPE_POINTER, private_element_pointer, AV_FC_SC_PRIVATE, module.mask_element);
        mask_private = bound++;
        av_fc_op3(&globals, AV_FC_OP_VARIABLE, private_array_pointer, mask_private, AV_FC_SC_PRIVATE);
        zero_index = bound++;
        av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.uint_type, zero_index, 0u);
        if (module.version >= 0x00010400u)
            av_fc_push(&entry_ids, mask_private);
    }
    zero_float = bound++;
    av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.float_type, zero_float, 0u);
    zero_vec3 = bound++;
    av_fc_op(&globals, AV_FC_OP_CONSTANT_COMPOSITE, 6u);
    av_fc_push(&globals, module.vec3_type);
    av_fc_push(&globals, zero_vec3);
    av_fc_push(&globals, zero_float);
    av_fc_push(&globals, zero_float);
    av_fc_push(&globals, zero_float);
    zero_uint = bound++;
    av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.uint_type, zero_uint, 0u);
    if (fixed_point)
        long_zero = av_fc_fixed_constant(&globals, &bound, module.long_type, 0);
    if (clip_vectors)
    {
        zero_vec4 = bound++;
        av_fc_op(&globals, AV_FC_OP_CONSTANT_COMPOSITE, 7u);
        av_fc_push(&globals, module.vec4_type);
        av_fc_push(&globals, zero_vec4);
        for (j = 0; j < 4u; j++)
            av_fc_push(&globals, zero_float);
    }

    barycentric = bound++;
    if (layout)
    {
        loaded = bound++;
        av_fc_op3(&block, AV_FC_OP_LOAD, module.vec3_type, loaded, coverage_input);
        frag_value = bound++;
        av_fc_op3(&block, AV_FC_OP_LOAD, module.vec4_type, frag_value, frag);
        frag_w = bound++;
        av_fc_op4(&block, AV_FC_OP_COMPOSITE_EXTRACT, module.float_type, frag_w, frag_value, 3u);
        av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec3_type, barycentric, loaded, frag_w);
        for (j = 0; j < clip_vectors; j++)
        {
            loaded = bound++;
            av_fc_op3(&block, AV_FC_OP_LOAD, module.vec4_type, loaded, clip_inputs[j]);
            clip_value[j] = bound++;
            av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec4_type, clip_value[j], loaded, frag_w);
            clip_dx[j] = bound++;
            av_fc_op3(&block, AV_FC_OP_DPDX, module.vec4_type, clip_dx[j], clip_value[j]);
            clip_dy[j] = bound++;
            av_fc_op3(&block, AV_FC_OP_DPDY, module.vec4_type, clip_dy[j], clip_value[j]);
        }
        for (j = 0; j < 2u; j++)
            loaded_triangle[j] = av_fc_fixed_unary(&block, &bound, AV_FC_OP_LOAD, module.uvec4_type, triangle_inputs[j]);
        av_fc_load_fixed(&module, &globals, &block, &bound, frag_value, loaded_triangle, zero_uint, long_zero, &fixed);
    }
    else if (!device_samples)
    {
        av_fc_op3(&block, AV_FC_OP_LOAD, module.vec3_type, barycentric, bary);
    }
    if (device_samples)
    {
        device_mask = av_fc_fixed_op(&block, &bound, AV_FC_OP_ACCESS_CHAIN, mask_pointer, mask_source, zero_uint);
        device_mask = av_fc_fixed_unary(&block, &bound, AV_FC_OP_LOAD,
                module.mask_input ? module.mask_element : module.uint_type, device_mask);
        if (module.mask_input && module.mask_element != module.uint_type)
            device_mask = av_fc_fixed_unary(&block, &bound, AV_FC_OP_BITCAST, module.uint_type, device_mask);
    }
    if (vertices)
    {
        frag_value = bound++;
        av_fc_op3(&block, AV_FC_OP_LOAD, module.vec4_type, frag_value, frag);
        if ((status = av_fc_place_in_pixel_shader(&module, vertices, push_var, push_member, glsl, &bound, &globals,
                &decorations, &entry_ids, &block, &placed)))
            goto done;
        av_fc_load_fixed(&module, &globals, &block, &bound, frag_value, placed.triangles[0], zero_uint, long_zero,
                &fixed);
        if (placed.count > 1u)
            av_fc_load_fixed(&module, &globals, &block, &bound, frag_value, placed.triangles[1], zero_uint, long_zero,
                    &fixed_other);
        if (placed.empty)
            not_empty = av_fc_fixed_unary(&block, &bound, AV_FC_OP_LOGICAL_NOT, module.bool_type, placed.empty);
    }
    if (!device_samples)
    {
        dx = bound++;
        av_fc_op3(&block, AV_FC_OP_DPDX, module.vec3_type, dx, barycentric);
        dy = bound++;
        av_fc_op3(&block, AV_FC_OP_DPDY, module.vec3_type, dy, barycentric);
    }
    mask = zero_uint;
    for (sample = 0; sample < samples; sample++)
    {
        offset_x = bound++;
        number.value = (float)pattern[2u * sample] / 16.0f;
        av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.float_type, offset_x, number.bits);
        offset_y = bound++;
        number.value = (float)pattern[2u * sample + 1u] / 16.0f;
        av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.float_type, offset_y, number.bits);
        bit = bound++;
        av_fc_op3(&globals, AV_FC_OP_CONSTANT, module.uint_type, bit, 1u << sample);
        if (device_samples)
        {
            all_inside = av_fc_fixed_op(&block, &bound, AV_FC_OP_INOT_EQUAL, module.bool_type,
                    av_fc_fixed_op(&block, &bound, AV_FC_OP_BITWISE_AND, module.uint_type, device_mask,
                            av_fc_fixed_constant32(&globals, &bound, module.uint_type,
                                    1u << av_fc_nearest_sample(samples, sample, device_samples))), zero_uint);
        }
        else
        {
            scaled_x = bound++;
            av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec3_type, scaled_x, dx, offset_x);
            scaled_y = bound++;
            av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec3_type, scaled_y, dy, offset_y);
            moved = bound++;
            av_fc_op4(&block, AV_FC_OP_FADD, module.vec3_type, moved, barycentric, scaled_x);
            at_sample = bound++;
            av_fc_op4(&block, AV_FC_OP_FADD, module.vec3_type, at_sample, moved, scaled_y);
            inside = bound++;
            av_fc_op4(&block, AV_FC_OP_FORD_GREATER_THAN_EQUAL, module.bvec3_type, inside, at_sample, zero_vec3);
            all_inside = bound++;
            av_fc_op3(&block, AV_FC_OP_ALL, module.bool_type, all_inside, inside);
        }
        if (fixed_point)
        {
            chosen = av_fc_fixed_covers(&module, &globals, &block, &bound, &fixed,
                    (int64_t)pattern[2u * sample] * 16, (int64_t)pattern[2u * sample + 1u] * 16, long_zero);
            if (placed.count > 1u)
                chosen = av_fc_fixed_op(&block, &bound, AV_FC_OP_LOGICAL_OR, module.bool_type, chosen,
                        av_fc_fixed_covers(&module, &globals, &block, &bound, &fixed_other,
                                (int64_t)pattern[2u * sample] * 16, (int64_t)pattern[2u * sample + 1u] * 16, long_zero));
            if (not_empty)
                chosen = av_fc_fixed_op(&block, &bound, AV_FC_OP_LOGICAL_AND, module.bool_type, chosen, not_empty);
            next_mask = bound++;
            av_fc_op(&block, AV_FC_OP_SELECT, 6u);
            av_fc_push(&block, module.bool_type);
            av_fc_push(&block, next_mask);
            av_fc_push(&block, fixed.valid);
            av_fc_push(&block, chosen);
            av_fc_push(&block, all_inside);
            all_inside = next_mask;
        }
        for (j = 0; j < clip_vectors; j++)
        {
            uint32_t clipped_x = bound++, clipped_y = bound++, clip_moved = bound++, clip_at = bound++;
            uint32_t unclipped = bound++, all_unclipped = bound++, both = bound++;

            av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec4_type, clipped_x, clip_dx[j], offset_x);
            av_fc_op4(&block, AV_FC_OP_VECTOR_TIMES_SCALAR, module.vec4_type, clipped_y, clip_dy[j], offset_y);
            av_fc_op4(&block, AV_FC_OP_FADD, module.vec4_type, clip_moved, clip_value[j], clipped_x);
            av_fc_op4(&block, AV_FC_OP_FADD, module.vec4_type, clip_at, clip_moved, clipped_y);
            av_fc_op4(&block, AV_FC_OP_FORD_GREATER_THAN_EQUAL, module.bvec4_type, unclipped, clip_at, zero_vec4);
            av_fc_op3(&block, AV_FC_OP_ALL, module.bool_type, all_unclipped, unclipped);
            av_fc_op4(&block, AV_FC_OP_LOGICAL_AND, module.bool_type, both, all_inside, all_unclipped);
            all_inside = both;
        }
        chosen = bound++;
        av_fc_op(&block, AV_FC_OP_SELECT, 6u);
        av_fc_push(&block, module.uint_type);
        av_fc_push(&block, chosen);
        av_fc_push(&block, all_inside);
        av_fc_push(&block, bit);
        av_fc_push(&block, zero_uint);
        next_mask = bound++;
        av_fc_op4(&block, AV_FC_OP_BITWISE_OR, module.uint_type, next_mask, mask, chosen);
        mask = next_mask;
    }
    if (mask_private)
    {
        element = bound++;
        av_fc_op4(&block, AV_FC_OP_ACCESS_CHAIN, private_element_pointer, element, mask_private, zero_index);
        stored = mask;
        if (signed_mask || module.mask_element != module.uint_type)
        {
            stored = bound++;
            av_fc_op3(&block, AV_FC_OP_BITCAST, module.mask_element, stored, mask);
        }
        av_fc_op(&block, AV_FC_OP_STORE, 3u);
        av_fc_push(&block, element);
        av_fc_push(&block, stored);
    }
    is_zero = bound++;
    av_fc_op4(&block, AV_FC_OP_IEQUAL, module.bool_type, is_zero, mask, zero_uint);
    kill_label = bound++;
    continue_label = bound++;
    av_fc_op(&block, AV_FC_OP_SELECTION_MERGE, 3u);
    av_fc_push(&block, continue_label);
    av_fc_push(&block, 0u);
    av_fc_op(&block, AV_FC_OP_BRANCH_CONDITIONAL, 4u);
    av_fc_push(&block, is_zero);
    av_fc_push(&block, kill_label);
    av_fc_push(&block, continue_label);
    av_fc_op(&block, AV_FC_OP_LABEL, 2u);
    av_fc_push(&block, kill_label);
    av_fc_op(&block, module.version >= 0x00010600u ? AV_FC_OP_TERMINATE_INVOCATION : AV_FC_OP_KILL, 1u);
    av_fc_op(&block, AV_FC_OP_LABEL, 2u);
    av_fc_push(&block, continue_label);

    for (i = 0; i < 5u; i++)
        av_fc_push(&out, words[i]);
    for (at = 5u; at < count; at += length)
    {
        length = words[at] >> 16;
        opcode = words[at] & 0xffffu;
        if (at == module.first_extension && fixed_point && !module.has_int64)
        {
            av_fc_op(&out, AV_FC_OP_CAPABILITY, 2u);
            av_fc_push(&out, AV_FC_CAPABILITY_INT64);
        }
        if (at == module.first_extension && !layout && !device_samples)
        {
            if (!module.has_capability)
            {
                av_fc_op(&out, AV_FC_OP_CAPABILITY, 2u);
                av_fc_push(&out, AV_FC_CAPABILITY_FRAGMENT_BARYCENTRIC);
            }
            if (!module.has_extension)
            {
                av_fc_op(&out, AV_FC_OP_EXTENSION, 1u + (uint32_t)((sizeof(av_fc_extension) + 3u) / 4u));
                for (i = 0; i < (sizeof(av_fc_extension) + 3u) / 4u; i++)
                {
                    uint32_t packed = 0;
                    size_t byte;

                    for (byte = 0; byte < 4u && 4u * i + byte < sizeof(av_fc_extension); byte++)
                        packed |= (uint32_t)(uint8_t)av_fc_extension[4u * i + byte] << (8u * byte);
                    av_fc_push(&out, packed);
                }
            }
        }
        if (at == module.memory_model_at && vertices && !module.glsl)
        {
            av_fc_op(&out, AV_FC_OP_EXT_INST_IMPORT, 2u + (uint32_t)((sizeof(av_fc_glsl) + 3u) / 4u));
            av_fc_push(&out, glsl);
            for (i = 0; i < (sizeof(av_fc_glsl) + 3u) / 4u; i++)
            {
                uint32_t packed = 0;
                size_t byte;

                for (byte = 0; byte < 4u && 4u * i + byte < sizeof(av_fc_glsl); byte++)
                    packed |= (uint32_t)(uint8_t)av_fc_glsl[4u * i + byte] << (8u * byte);
                av_fc_push(&out, packed);
            }
        }
        if (at == module.decorations_at)
            for (i = 0; i < decorations.count; i++)
                av_fc_push(&out, decorations.data[i]);
        if (at == module.types_end)
        {
            for (i = 0; i < globals.count; i++)
                av_fc_push(&out, globals.data[i]);
            for (i = 0; i < relocated.count; i++)
                av_fc_push(&out, relocated.data[i]);
        }
        if (vertices && module.push_struct && at < module.types_end
                && ((opcode == AV_FC_OP_TYPE_STRUCT && words[at + 1] == module.push_struct)
                    || (opcode == AV_FC_OP_TYPE_POINTER && length == 4u && words[at + 3] == module.push_struct)
                    || (opcode == AV_FC_OP_VARIABLE && words[at + 2] == module.push_var)))
        {
            av_fc_push(&relocated, ((uint32_t)(length + (opcode == AV_FC_OP_TYPE_STRUCT)) << 16) | opcode);
            for (i = 1u; i < length; i++)
                av_fc_push(&relocated, words[at + i]);
            if (opcode == AV_FC_OP_TYPE_STRUCT)
                av_fc_push(&relocated, module.vec4_type);
            continue;
        }
        if (at == module.entry_at)
        {
            av_fc_push(&out, ((uint32_t)(length + entry_ids.count) << 16) | opcode);
            for (i = 1u; i < length; i++)
                av_fc_push(&out, words[at + i]);
            for (i = 0; i < entry_ids.count; i++)
                av_fc_push(&out, entry_ids.data[i]);
            continue;
        }
        if (layout && opcode == AV_FC_OP_DECORATE && length == 4u && words[at + 2] == AV_FC_DEC_BUILTIN
                && (words[at + 3] == AV_FC_BUILTIN_CLIP_DISTANCE || words[at + 3] == AV_FC_BUILTIN_CULL_DISTANCE))
        {
            av_fc_op3(&out, AV_FC_OP_DECORATE, words[at + 1], AV_FC_DEC_LOCATION,
                    words[at + 3] == AV_FC_BUILTIN_CLIP_DISTANCE ? layout->clip_location : layout->cull_location);
            continue;
        }
        if (opcode == AV_FC_OP_FUNCTION && length == 5u)
            in_entry = words[at + 2] == module.entry;
        if (opcode == AV_FC_OP_FUNCTION_END)
            in_entry = 0;
        if (in_entry && opcode == AV_FC_OP_LABEL && !entry_label && length == 2u)
        {
            entry_label = words[at + 1];
            entry_open = 1;
            for (i = 0; i < length; i++)
                av_fc_push(&out, words[at + i]);
            continue;
        }
        if (entry_open && opcode != AV_FC_OP_VARIABLE && opcode != AV_FC_OP_LINE && opcode != AV_FC_OP_NO_LINE)
        {
            entry_open = 0;
            for (i = 0; i < block.count; i++)
                av_fc_push(&out, block.data[i]);
        }
        if (in_entry && opcode == AV_FC_OP_PHI)
        {
            for (i = 0; i < length; i++)
                av_fc_push(&out, i >= 4u && !(i & 1u) && words[at + i] == entry_label ? continue_label : words[at + i]);
            continue;
        }
        if (mask_private && at > module.types_end
                && (opcode == AV_FC_OP_ACCESS_CHAIN || opcode == AV_FC_OP_IN_BOUNDS_ACCESS_CHAIN
                    || opcode == AV_FC_OP_PTR_ACCESS_CHAIN)
                && length >= 4u && words[at + 3] == module.mask_input)
        {
            av_fc_push(&out, words[at]);
            av_fc_push(&out, length == 5u && opcode != AV_FC_OP_PTR_ACCESS_CHAIN ? private_element_pointer
                                                                                  : words[at + 1]);
            if (length != 5u || opcode == AV_FC_OP_PTR_ACCESS_CHAIN)
                status = AV_FC_UNSUPPORTED;
            av_fc_push(&out, words[at + 2]);
            av_fc_push(&out, mask_private);
            for (i = 4u; i < length; i++)
                av_fc_push(&out, words[at + i]);
            continue;
        }
        if (mask_private && at > module.types_end && opcode == AV_FC_OP_LOAD && length >= 4u
                && words[at + 3] == module.mask_input)
        {
            for (i = 0; i < length; i++)
                av_fc_push(&out, i == 3u ? mask_private : words[at + i]);
            continue;
        }
        for (i = 0; i < length; i++)
            av_fc_push(&out, words[at + i]);
    }
    if (!status && !entry_label)
        status = AV_FC_MALFORMED;
done:
    if (!status && (out.failed || globals.failed || block.failed || decorations.failed || entry_ids.failed
            || relocated.failed))
        status = AV_FC_NO_MEMORY;
    free(globals.data);
    free(block.data);
    free(decorations.data);
    free(entry_ids.data);
    free(relocated.data);
    if (status)
    {
        free(out.data);
        return status;
    }
    out.data[3] = bound;
    *out_words = out.data;
    *out_count = out.count;
    return AV_FC_OK;
}

#endif
