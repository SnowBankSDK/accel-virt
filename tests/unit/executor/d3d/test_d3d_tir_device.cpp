#include "fixtures/d3d/tir_shaders.hpp"
#include "core/support/object_storage.hpp"
#include "executor/d3d/d3d_backend.hpp"
#include "executor/sharing/session_shares.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t format_r32_uint = 42u;
constexpr std::uint32_t format_r32g32b32a32 = 2u;
constexpr std::uint32_t format_r32g32 = 16u;
constexpr std::uint32_t bind_vertex = 0x1u;
constexpr std::uint32_t bind_render_target = 0x20u;
constexpr std::uint32_t bind_unordered_access = 0x80u;
constexpr std::uint32_t view_texture2d = 4u;
constexpr std::uint32_t topology_triangles = 4u;
constexpr std::uint32_t fill_solid = 3u;
constexpr std::uint32_t cull_none = 1u;
constexpr std::uint32_t logic_op_or = 8u;
constexpr std::uint32_t logic_op_xor = 10u;
constexpr std::uint32_t blend_one = 2u;
constexpr std::uint32_t blend_zero = 1u;
constexpr std::uint32_t blend_op_add = 1u;
constexpr std::uint32_t size = 64u;
constexpr std::int64_t subpixels = 256;
constexpr std::uint32_t untouched = 0xffff0000u;
constexpr float unwritten = -1000.0f;
constexpr double value_tolerance = 0.05;
constexpr std::uint32_t screen_value = 1u << 1u;
constexpr std::uint32_t max_triangles = 256u;
constexpr std::uint32_t forced_counts[] = {2u, 4u, 8u, 16u};
constexpr std::uint32_t multisample_counts[] = {4u, 8u, 16u};
constexpr std::uint32_t high_counts[] = {8u, 16u};
// The range of D3D's 16.8 fixed point: a triangle whose vertices lie in it, in
// front of the eye, is rasterized where they snap; one reaching farther is
// clipped to a guard band first.
constexpr double rasterizer_range = 32768.0;
constexpr double guard_band = 65536.0;
// Within this many pixels of an edge D3D clips to the guard band, or of the
// near or far plane, a sample goes either way: D3D leaves the guard band's
// size to the implementation, and its clipper computes the points the
// rasterizer snaps in float.
constexpr double clip_tolerance = 1.0 / 128.0;

enum : std::uint32_t {
    target_id = 1u,
    target_view_id,
    uav_texture_id,
    uav_view_id,
    vertices_id,
    vs_id,
    coverage_ps_id,
    uav_ps_id,
    attribute_vs_id,
    eval_ps_id,
    clip_ps_id,
    layout_id,
    attribute_layout_id,
    blend_or_id,
    blend_xor_id,
    blend_write_id,
    value_target_id,
    value_target_view_id,
    varying_vs_id,
    varying_ps_id,
    clip_value_ps_id,
    rasterizer_normal_id,
    rasterizer_forced_base_id,
    rasterizer_unclipped_base_id = rasterizer_forced_base_id + 32u,
};

enum class Depth { clipped, unclipped };

// A vertex by where it projects to in the 64-pixel viewport, its depth
// over w, and its w; behind the eye where w is negative.
struct Vertex {
    double x, y;
    double clip0, clip1;
    double w;
    double z;
};

struct Triangle {
    Vertex v[3];
};

struct WireVertex {
    float x, y, z, w;
    float clip0, clip1;
};

struct Sample {
    int x, y;
};

constexpr Sample pattern2[2] = {{4, 4}, {-4, -4}};
constexpr Sample pattern4[4] = {{-2, -6}, {6, -2}, {-6, 2}, {2, 6}};
constexpr Sample pattern8[8] = {{1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7}};
constexpr Sample pattern16[16] = {{1, 1},   {-1, -3}, {-3, 2}, {4, -1}, {-5, -2}, {2, 5},  {5, 3}, {3, -5},
                                  {-2, 6},  {0, -7},  {-4, -6}, {-6, 4}, {-8, 0}, {7, -4}, {6, 7}, {-7, -8}};

const Sample *pattern(std::uint32_t samples)
{
    switch (samples) {
    case 2u: return pattern2;
    case 4u: return pattern4;
    case 8u: return pattern8;
    default: return pattern16;
    }
}

class ReferenceTriangle {
public:
    ReferenceTriangle(const Triangle &triangle, std::uint32_t samples) : samples_(samples), valid_(false)
    {
        for (std::uint32_t i = 0u; i < 3u; i++) {
            x_[i] = static_cast<std::int64_t>(std::nearbyint(triangle.v[i].x * double(subpixels)));
            y_[i] = static_cast<std::int64_t>(std::nearbyint(triangle.v[i].y * double(subpixels)));
            clip_[0][i] = triangle.v[i].clip0 / triangle.v[i].w;
            clip_[1][i] = triangle.v[i].clip1 / triangle.v[i].w;
        }
        const std::int64_t area = (x_[1] - x_[0]) * (y_[2] - y_[0]) - (y_[1] - y_[0]) * (x_[2] - x_[0]);
        if (area == 0) return;
        if (area < 0) {
            swap(1u, 2u);
        }
        valid_ = true;
    }

    std::uint32_t coverage(std::uint32_t px, std::uint32_t py) const
    {
        if (!valid_) return 0u;
        std::uint32_t mask = 0u;
        const Sample *const offsets = pattern(samples_);
        for (std::uint32_t s = 0u; s < samples_; s++) {
            const std::int64_t sx = std::int64_t(px) * subpixels + subpixels / 2 + offsets[s].x * (subpixels / 16);
            const std::int64_t sy = std::int64_t(py) * subpixels + subpixels / 2 + offsets[s].y * (subpixels / 16);
            if (covers(sx, sy)) mask |= 1u << s;
        }
        return mask;
    }

    // Samples of the pixel exactly on one of the triangle's edges.
    std::uint32_t on_edge(std::uint32_t px, std::uint32_t py) const
    {
        if (!valid_) return 0u;
        std::uint32_t mask = 0u;
        const Sample *const offsets = pattern(samples_);
        for (std::uint32_t s = 0u; s < samples_; s++) {
            const std::int64_t sx = std::int64_t(px) * subpixels + subpixels / 2 + offsets[s].x * (subpixels / 16);
            const std::int64_t sy = std::int64_t(py) * subpixels + subpixels / 2 + offsets[s].y * (subpixels / 16);
            for (std::uint32_t e = 0u; e < 3u; e++) {
                const std::uint32_t b = (e + 1u) % 3u;
                if ((x_[b] - x_[e]) * (sy - y_[e]) - (y_[b] - y_[e]) * (sx - x_[e]) == 0) mask |= 1u << s;
            }
        }
        return mask;
    }

private:
    void swap(std::uint32_t a, std::uint32_t b)
    {
        std::int64_t t = x_[a];
        x_[a] = x_[b];
        x_[b] = t;
        t = y_[a];
        y_[a] = y_[b];
        y_[b] = t;
        for (double(&plane)[3] : clip_) {
            const double d = plane[a];
            plane[a] = plane[b];
            plane[b] = d;
        }
    }

    bool covers(std::int64_t sx, std::int64_t sy) const
    {
        std::int64_t edge[3];
        for (std::uint32_t e = 0u; e < 3u; e++) {
            const std::uint32_t b = (e + 1u) % 3u;
            const std::int64_t dx = x_[b] - x_[e];
            const std::int64_t dy = y_[b] - y_[e];
            edge[e] = dx * (sy - y_[e]) - dy * (sx - x_[e]);
            const bool top_left = dy < 0 || (dy == 0 && dx > 0);
            if (edge[e] < 0 || (edge[e] == 0 && !top_left)) return false;
        }
        const double total = double(edge[0] + edge[1] + edge[2]);
        for (const double(&plane)[3] : clip_) {
            const double d = (double(edge[1]) * plane[0] + double(edge[2]) * plane[1] + double(edge[0]) * plane[2]) / total;
            if (d < 0.0) return false;
        }
        return true;
    }

    std::uint32_t samples_;
    bool          valid_;
    std::int64_t  x_[3];
    std::int64_t  y_[3];
    double        clip_[2][3];
};

enum class Verdict { inside, open, outside };

// Of two verdicts on a sample, the one that overrules: outside, then open.
Verdict later(Verdict a, Verdict b) { return b > a ? b : a; }

// A triangle as D3D rasterizes it once it has clipped it to the guard band
// and snapped what is left. An edge between two
// vertices in the rasterizer's range is decided exactly in fixed point with
// the top-left rule, as ReferenceTriangle decides it. An edge D3D clips runs
// through points its clipper computed and snapped: a sample within
// clip_tolerance of the line the edge lies on may go either way, and so may
// a sample within clip_tolerance of the near or far plane. Elsewhere each is
// decided by the plane through the vertices in clip space.
class ClipReference {
public:
    ClipReference(const Triangle &triangle, std::uint32_t samples, Depth depth)
        : samples_(samples), depth_(depth), orientation_(0)
    {
        bool all_in_range = true;
        for (std::uint32_t i = 0u; i < 3u; i++) {
            const Vertex &v = triangle.v[i];
            const float w = float(v.w);
            clip_[i][0] = double(float(v.x / 32.0 - 1.0) * w);
            clip_[i][1] = double(float(1.0 - v.y / 32.0) * w);
            clip_[i][2] = double(w);
            z_[i] = double(float(v.z) * w);
            x_[i] = static_cast<std::int64_t>(std::nearbyint(v.x * double(subpixels)));
            y_[i] = static_cast<std::int64_t>(std::nearbyint(v.y * double(subpixels)));
            in_range_[i] = v.w > 0.0 && std::fabs(v.x) < rasterizer_range && std::fabs(v.y) < rasterizer_range;
            all_in_range = all_in_range && in_range_[i];
        }
        for (std::uint32_t k = 0u; k < 3u; k++) {
            const double(&a)[3] = clip_[(k + 1u) % 3u];
            const double(&b)[3] = clip_[(k + 2u) % 3u];
            cofactor_[k][0] = a[1] * b[2] - a[2] * b[1];
            cofactor_[k][1] = a[2] * b[0] - a[0] * b[2];
            cofactor_[k][2] = a[0] * b[1] - a[1] * b[0];
        }
        det_ = clip_[0][0] * cofactor_[0][0] + clip_[0][1] * cofactor_[0][1] + clip_[0][2] * cofactor_[0][2];
        const std::int64_t area = (x_[1] - x_[0]) * (y_[2] - y_[0]) - (y_[1] - y_[0]) * (x_[2] - x_[0]);
        // With y pointing down, a triangle in clip space wound one way
        // around the eye faces the other way on screen.
        if (all_in_range) orientation_ = area > 0 ? 1 : area < 0 ? -1 : 0;
        else orientation_ = det_ < 0.0 ? 1 : det_ > 0.0 ? -1 : 0;
    }

    void judge(std::uint32_t px, std::uint32_t py, std::uint32_t &covered, std::uint32_t &open) const
    {
        covered = 0u;
        open = 0u;
        if (orientation_ == 0) return;
        const Sample *const offsets = pattern(samples_);
        for (std::uint32_t s = 0u; s < samples_; s++) {
            const std::int64_t sx = std::int64_t(px) * subpixels + subpixels / 2 + offsets[s].x * (subpixels / 16);
            const std::int64_t sy = std::int64_t(py) * subpixels + subpixels / 2 + offsets[s].y * (subpixels / 16);
            const double at[3] = {double(sx) / double(32 * subpixels) - 1.0, 1.0 - double(sy) / double(32 * subpixels),
                                  1.0};
            Verdict verdict = Verdict::inside;
            for (std::uint32_t e = 0u; e < 3u; e++) {
                const std::uint32_t a = e, b = (e + 1u) % 3u;
                if (in_range_[a] && in_range_[b]) {
                    if (!exactly_inside(a, b, sx, sy)) verdict = Verdict::outside;
                } else {
                    verdict = later(verdict, side(cofactor_[(e + 2u) % 3u], at));
                }
            }
            if (depth_ == Depth::clipped) {
                double near[3] = {0.0, 0.0, 0.0};
                for (std::uint32_t i = 0u; i < 3u; i++)
                    for (std::uint32_t c = 0u; c < 3u; c++) near[c] += z_[i] * cofactor_[i][c];
                const double far[3] = {-near[0], -near[1], det_ - near[2]};
                verdict = later(later(verdict, side(near, at)), side(far, at));
            }
            if (verdict == Verdict::inside) covered |= 1u << s;
            if (verdict == Verdict::open) open |= 1u << s;
        }
    }

private:

    // Which side of a plane in clip space, over the triangle's determinant, a
    // point in normalized device coordinates is on, with a band around it.
    Verdict side(const double (&plane)[3], const double (&at)[3]) const
    {
        const double value = plane[0] * at[0] + plane[1] * at[1] + plane[2] * at[2];
        const double slope = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1]) / 32.0;
        if (std::fabs(value) < clip_tolerance * slope) return Verdict::open;
        return value / det_ >= 0.0 ? Verdict::inside : Verdict::outside;
    }

    bool exactly_inside(std::uint32_t a, std::uint32_t b, std::int64_t sx, std::int64_t sy) const
    {
        const std::int64_t dx = x_[b] - x_[a];
        const std::int64_t dy = y_[b] - y_[a];
        const std::int64_t edge = (dx * (sy - y_[a]) - dy * (sx - x_[a])) * orientation_;
        const bool top_left = orientation_ > 0 ? dy < 0 || (dy == 0 && dx > 0) : dy > 0 || (dy == 0 && dx < 0);
        return edge > 0 || (edge == 0 && top_left);
    }

    std::uint32_t samples_;
    Depth         depth_;
    std::int64_t  orientation_;
    double        clip_[3][3];
    double        z_[3];
    double        cofactor_[3][3];
    double        det_;
    std::int64_t  x_[3];
    std::int64_t  y_[3];
    bool          in_range_[3];
};

class Scene {
public:
    Scene() : count_(0u) {}

    void add(const Vertex &a, const Vertex &b, const Vertex &c)
    {
        CHECK(count_ < max_triangles);
        if (count_ < max_triangles) triangles_[count_++] = Triangle{{a, b, c}};
    }

    void quad(double x0, double y0, double x1, double y1)
    {
        add(point(x0, y0), point(x1, y0), point(x1, y1));
        add(point(x0, y0), point(x1, y1), point(x0, y1));
    }

    static Vertex point(double x, double y) { return Vertex{x, y, 1.0, 1.0, 1.0, 0.0}; }

    std::uint32_t count() const { return count_; }
    const Triangle &triangle(std::uint32_t index) const { return triangles_[index]; }

    enum class Combine { logic_or, logic_xor, write };

    void expect(std::uint32_t samples, Combine combine, std::uint32_t clear, std::uint32_t *pixels) const
    {
        for (std::uint32_t i = 0u; i < size * size; i++) pixels[i] = clear;
        for (std::uint32_t t = 0u; t < count_; t++) {
            const ReferenceTriangle reference(triangles_[t], samples);
            for (std::uint32_t y = 0u; y < size; y++) {
                for (std::uint32_t x = 0u; x < size; x++) {
                    const std::uint32_t mask = reference.coverage(x, y);
                    if (mask == 0u) continue;
                    std::uint32_t &pixel = pixels[y * size + x];
                    pixel = combine == Combine::logic_or ? pixel | mask
                          : combine == Combine::logic_xor ? pixel ^ mask
                          : mask;
                }
            }
        }
    }

private:
    Triangle      triangles_[max_triangles];
    std::uint32_t count_;
};

Scene hairlines()
{
    Scene scene;
    for (std::uint32_t i = 0u; i < 8u; i++) {
        const double y = 2.0 + 3.0 * i + double(i) / 16.0;
        const double width = double(1u + i) / 32.0;
        scene.quad(1.0 + i / 8.0, y, 62.5, y + width);
        const double x = 2.0 + 3.0 * i + double(i) / 16.0 + 1.0 / 32.0;
        scene.quad(x, 26.0, x + width, 62.0 - i / 4.0);
    }
    for (std::uint32_t i = 0u; i < 4u; i++) {
        const double x0 = 28.0 + 8.0 * i, y0 = 27.0 + i / 16.0;
        const double x1 = 36.0 + 6.0 * i, y1 = 62.0;
        scene.add(Scene::point(x0, y0), Scene::point(x1, y1), Scene::point(x1 + 1.0 / 16.0, y1));
        scene.add(Scene::point(x0, y0), Scene::point(x1 + 1.0 / 16.0, y1), Scene::point(x0 + 1.0 / 16.0, y0));
    }
    return scene;
}

Scene tiling()
{
    Scene scene;
    constexpr std::uint32_t columns = 6u, rows = 6u;
    Vertex grid[rows + 1u][columns + 1u];
    std::uint32_t seed = 12345u;
    for (std::uint32_t r = 0u; r <= rows; r++) {
        for (std::uint32_t c = 0u; c <= columns; c++) {
            seed = seed * 1664525u + 1013904223u;
            const bool inside = r > 0u && r < rows && c > 0u && c < columns;
            const double jx = inside ? double(int(seed >> 8u & 0x1ffu) - 256) / 256.0 : 0.0;
            const double jy = inside ? double(int(seed >> 20u & 0x1ffu) - 256) / 256.0 : 0.0;
            grid[r][c] = Scene::point(4.5 + 9.0 * c + 3.0 / 16.0 + jx, 4.5 + 9.0 * r - 5.0 / 16.0 + jy);
        }
    }
    for (std::uint32_t r = 0u; r < rows; r++) {
        for (std::uint32_t c = 0u; c < columns; c++) {
            const Vertex &a = grid[r][c], &b = grid[r][c + 1u], &d = grid[r + 1u][c], &e = grid[r + 1u][c + 1u];
            if ((r + c) % 2u == 0u) {
                scene.add(a, b, e);
                scene.add(a, e, d);
            } else {
                scene.add(a, b, d);
                scene.add(b, e, d);
            }
        }
    }
    return scene;
}

Scene clipped()
{
    Scene scene;
    const auto at = [](double x, double y) {
        return Vertex{x, y, x - 20.0 - 1.0 / 32.0, 40.0 + 1.0 / 64.0 - 0.5 * x - y, 1.0, 0.0};
    };
    scene.add(at(2.0, 3.0), at(61.0, 9.0), at(30.0, 60.0));
    scene.add(at(5.0, 50.0), at(55.0, 62.0), at(40.0, 35.0));
    return scene;
}

Scene perspective()
{
    Scene scene;
    const Scene sources[2] = {tiling(), clipped()};
    std::uint32_t index = 0u;
    for (const Scene &source : sources) {
        for (std::uint32_t t = 0u; t < source.count(); t++) {
            Vertex v[3];
            for (std::uint32_t i = 0u; i < 3u; i++) {
                v[i] = source.triangle(t).v[i];
                v[i].w = double(1u << (index++ % 3u));
                v[i].clip0 *= v[i].w;
                v[i].clip1 *= v[i].w;
            }
            scene.add(v[0], v[1], v[2]);
        }
    }
    return scene;
}

Scene varyings()
{
    Scene scene;
    const auto at = [](double x, double y, double a, double b, double w) { return Vertex{x, y, a, b, w, 0.0}; };
    scene.add(at(4.0, 4.0, 0.0, 7.0, 1.0), at(30.0, 6.5, 20.0, 13.0, 4.0), at(8.25, 28.0, 10.0, 21.0, 2.0));
    scene.add(at(34.0, 4.0, 5.0, 3.0, 1.0), at(35.0, 5.5, 15.0, 5.0, 1.0), at(60.0, 30.0, 25.0, 4.0, 4.0));
    scene.add(at(36.5, 36.0, 2.0, 9.0, 2.0), at(60.0, 40.25, 12.0, 8.0, 1.0), at(40.0, 60.0, 30.0, 6.0, 4.0));
    scene.add(at(10.25, 40.25, 1.0, 11.0, 1.0), at(10.875, 42.375, 2.0, 14.0, 1.5), at(12.125, 40.5, 3.0, 12.0, 1.25));
    return scene;
}

Scene between_subpixels()
{
    const Scene source = varyings();
    Scene scene;
    for (std::uint32_t t = 0u; t < source.count(); t++) {
        Vertex v[3];
        for (std::uint32_t i = 0u; i < 3u; i++) {
            v[i] = source.triangle(t).v[i];
            v[i].x += double(int((3u * t + i) % 5u) - 2) * 0.45 / double(subpixels);
            v[i].y += double(int((7u * t + 2u * i) % 5u) - 2) * 0.45 / double(subpixels);
            v[i].clip0 *= 4.0;
        }
        scene.add(v[0], v[1], v[2]);
    }
    return scene;
}

// Slivers whose plane turns edge-on within a pixel of them: past its short
// edge the plane is behind the eye, yet D3D covers samples up to the edge.
Scene horizon()
{
    Scene scene;
    for (std::uint32_t i = 0u; i < 6u; i++) {
        const double x = 4.0 + 10.0 * i + double(i) / 64.0;
        scene.add(Vertex{x, 2.0, 1.0, 1.0, 1.0, 0.0}, Vertex{x + 7.0, 61.0, 1.0, 1.0, 2.0, 0.0},
                  Vertex{x + 3.0 / 32.0 + double(i) / 16.0, 2.0 + double(i) / 8.0, 1.0, 1.0, 8.0, 0.0});
    }
    return scene;
}

Scene slivers()
{
    Scene scene;
    for (std::uint32_t i = 0u; i < 6u; i++) {
        const double x = 4.0 + 10.0 * i + double(i) / 64.0;
        scene.add(Scene::point(x, 2.0), Scene::point(x + 7.0, 61.0), Scene::point(x + 3.0 / 32.0, 2.0));
    }
    return scene;
}

// A mesh of cells split along alternating diagonals, each triangle wound its
// own way, whose vertical and horizontal edges run through a sample of the 4,
// 8 or 16 sample pattern in every pixel they cross, and three fans of eight
// triangles around a vertex on a sample of one of those patterns, whose edges
// run through that sample of every pixel they cross. Each vertex has its own w.
Scene shared_edges()
{
    constexpr double columns[] = {4.5 + 2.0 / 16.0, 12.5 + 1.0 / 16.0, 20.5 - 6.0 / 16.0, 28.5 + 5.0 / 16.0,
                                  36.5 - 3.0 / 16.0};
    constexpr double rows[] = {4.5 - 6.0 / 16.0,  12.5 + 3.0 / 16.0, 20.5 + 2.0 / 16.0, 28.5 - 5.0 / 16.0,
                               36.5 + 6.0 / 16.0, 44.5 + 1.0 / 16.0, 52.5 - 2.0 / 16.0, 60.5 + 7.0 / 16.0};
    constexpr double fans[3][2] = {{48.5 + 6.0 / 16.0, 12.5 - 2.0 / 16.0},
                                   {48.5 + 5.0 / 16.0, 32.5 + 1.0 / 16.0},
                                   {48.5 + 1.0 / 16.0, 52.5 + 1.0 / 16.0}};
    constexpr double ring[8][2] = {{6.0, 0.0}, {6.0, 6.0}, {0.0, 6.0}, {-6.0, 6.0}, {-6.0, 0.0}, {-6.0, -6.0},
                                   {0.0, -6.0}, {6.0, -6.0}};
    const auto       at = [](double x, double y) {
        const double w = double(1u << ((std::uint32_t(x) + std::uint32_t(y)) % 3u));
        return Vertex{x, y, w, w, w, 0.0};
    };
    Scene scene;
    for (std::uint32_t j = 0u; j + 1u < sizeof rows / sizeof rows[0]; j++)
        for (std::uint32_t i = 0u; i + 1u < sizeof columns / sizeof columns[0]; i++) {
            const Vertex a = at(columns[i], rows[j]), b = at(columns[i + 1u], rows[j]);
            const Vertex c = at(columns[i], rows[j + 1u]), d = at(columns[i + 1u], rows[j + 1u]);
            if ((i + j) % 2u) {
                scene.add(a, b, d);
                scene.add(a, c, d);
            } else {
                scene.add(b, a, c);
                scene.add(b, d, c);
            }
        }
    for (const double(&center)[2] : fans)
        for (std::uint32_t k = 0u; k < 8u; k++) {
            const double(&from)[2] = ring[k];
            const double(&to)[2] = ring[(k + 1u) % 8u];
            const Vertex middle = at(center[0], center[1]);
            const Vertex first = at(center[0] + from[0], center[1] + from[1]);
            const Vertex second = at(center[0] + to[0], center[1] + to[1]);
            if (k % 2u) scene.add(middle, first, second);
            else scene.add(second, first, middle);
        }
    return scene;
}

// Fans of eight triangles around a vertex in the viewport, wound both ways,
// whose union covers all of it: one on the plane w = 1 + y / 2 tilted away
// from the eye, whose vertices below y = -2 lie behind it, and one reaching
// ten million pixels out, past any guard band.
Scene ground_fan()
{
    constexpr double ring[8][2] = {{8.0, 0.0},  {8.0, 8.0},   {0.0, 8.0},  {-8.0, 8.0},
                                   {-8.0, 0.0}, {-8.0, -8.0}, {0.0, -8.0}, {8.0, -8.0}};
    const auto       on_plane = [](double x, double y) {
        const double w = 1.0 + 0.5 * y;
        return Vertex{(x / w + 1.0) * 32.0, (1.0 - y / w) * 32.0, 1.0, 1.0, w, 0.0};
    };
    Scene        scene;
    const Vertex middle = on_plane(0.3, 0.2);
    for (std::uint32_t k = 0u; k < 8u; k++) {
        const Vertex first = on_plane(ring[k][0], ring[k][1]);
        const Vertex second = on_plane(ring[(k + 1u) % 8u][0], ring[(k + 1u) % 8u][1]);
        if (k % 2u) scene.add(middle, first, second);
        else scene.add(second, first, middle);
    }
    return scene;
}

Scene far_fan()
{
    constexpr double reach = 1.0e7;
    constexpr double ring[8][2] = {{1.0, 0.0},  {1.0, 1.0},   {0.0, 1.0},  {-1.0, 1.0},
                                   {-1.0, 0.0}, {-1.0, -1.0}, {0.0, -1.0}, {1.0, -1.0}};
    const Vertex     middle = Vertex{31.3 + 1.0 / 64.0, 33.7, 1.0, 1.0, 1.0, 0.0};
    const auto       out = [&middle](std::uint32_t k) {
        const double w = double(1u << (k % 3u));
        return Vertex{middle.x + reach * ring[k % 8u][0], middle.y + reach * ring[k % 8u][1], w, w, w, 0.0};
    };
    Scene scene;
    for (std::uint32_t k = 0u; k < 8u; k++) {
        if (k % 2u) scene.add(middle, out(k), out(k + 1u));
        else scene.add(out(k + 1u), out(k), middle);
    }
    return scene;
}

// A triangle with a vertex behind the eye: D3D draws what lies past the edge
// between the other two, between their edges to the vertex behind, which it
// clips to the guard band in the viewport.
Scene behind_one()
{
    Scene scene;
    scene.add(Vertex{10.3, 30.6, 1.0, 1.0, 1.0, 0.0}, Vertex{54.2, 25.1, 1.0, 1.0, 2.0, 0.0},
              Vertex{32.0, 0.0, 1.0, 1.0, -1.0, 0.0});
    return scene;
}

// With two vertices behind the eye, a wedge from the vertex in front.
Scene behind_two()
{
    Scene scene;
    scene.add(Vertex{40.7, 40.3, 1.0, 1.0, 1.5, 0.0}, Vertex{2.0, 63.0, 1.0, 1.0, -0.5, 0.0},
              Vertex{63.0, 62.0, 1.0, 1.0, -2.0, 0.0});
    return scene;
}

// A triangle reaching ten million pixels down, past any guard band.
Scene past_the_guard_band()
{
    Scene scene;
    scene.add(Vertex{5.5, 10.25, 1.0, 1.0, 1.0, 0.0}, Vertex{60.1, 20.7, 1.0, 1.0, 1.0, 0.0},
              Vertex{30.0, 1.0e7, 1.0, 1.0, 1.0, 0.0});
    return scene;
}

Scene steep_behind_the_eye()
{
    Scene scene;
    scene.add(Vertex{10.25, 30.5, 0.0, 3.0, 1.0, 0.0}, Vertex{54.25, 25.0, 2400.0, 5.0, 2.0, 0.0},
              Vertex{32.0, 0.0, 600.0, 7.0, -1.0, 0.0});
    return scene;
}

Scene steep_past_the_guard_band()
{
    Scene scene;
    scene.add(Vertex{5.5, 10.25, 0.0, 9.0, 1.0, 0.0}, Vertex{60.0, 20.75, 2000.0, 4.0, 1.0, 0.0},
              Vertex{30.0, 1.0e7, 1000.0, 6.0, 1.0, 0.0});
    return scene;
}

Scene in_range_between_subpixels(const Scene &source)
{
    Scene scene;
    Vertex v[3];
    for (std::uint32_t i = 0u; i < 3u; i++) {
        v[i] = source.triangle(0u).v[i];
        if (v[i].w <= 0.0 || std::fabs(v[i].x) >= rasterizer_range || std::fabs(v[i].y) >= rasterizer_range) continue;
        const double shift = (i == 0u ? 0.45 : -0.45) / double(subpixels);
        v[i].x += shift;
        v[i].y -= shift;
    }
    scene.add(v[0], v[1], v[2]);
    return scene;
}

// A triangle in front of the eye whose depth runs from -0.5 to 1.5, past the
// near and the far plane in the viewport, and one with a vertex behind the
// eye that crosses the far plane in front of it.
Scene through_the_depth_range()
{
    Scene scene;
    scene.add(Vertex{4.0, 4.0, 1.0, 1.0, 1.0, -0.5}, Vertex{60.0, 10.0, 1.0, 1.0, 2.0, 1.5},
              Vertex{20.0, 60.0, 1.0, 1.0, 1.5, 0.5});
    return scene;
}

Scene behind_past_the_far_plane()
{
    // Depth over w runs from 0.5 at the top of the viewport to 1.5 at its
    // bottom, past the far plane below y = 48.
    const auto at = [](double x, double y, double w) { return Vertex{x, y, 1.0, 1.0, w, y / 32.0 - 0.5}; };
    Scene      scene;
    scene.add(at(10.3, 30.6, 1.0), at(54.2, 25.1, 2.0), at(32.0, 0.0, -1.0));
    return scene;
}

class TirRig {
public:
    explicit TirRig(av::D3dLoopback &wire) : wire_(wire), depth_(Depth::clipped) {}

    void make()
    {
        ResourceDesc texture = {};
        texture.dimension = 3u;
        texture.width = size;
        texture.height = size;
        texture.depth_or_array = 1u;
        texture.mip_levels = 1u;
        texture.format = format_r32_uint;
        texture.sample_count = 1u;
        texture.bind_flags = bind_render_target;
        CHECK(av_d3d_CreateResource(wire_, target_id, texture, 0u, 0u, 0u));
        texture.bind_flags = bind_unordered_access;
        CHECK(av_d3d_CreateResource(wire_, uav_texture_id, texture, 0u, 0u, 0u));
        ViewDesc view = {};
        view.resource = target_id;
        view.format = format_r32_uint;
        view.dimension = view_texture2d;
        CHECK(av_d3d_CreateRenderTargetView(wire_, target_view_id, view));
        texture.format = format_r32g32b32a32;
        texture.bind_flags = bind_render_target;
        CHECK(av_d3d_CreateResource(wire_, value_target_id, texture, 0u, 0u, 0u));
        view.resource = value_target_id;
        view.format = format_r32g32b32a32;
        CHECK(av_d3d_CreateRenderTargetView(wire_, value_target_view_id, view));
        view.format = format_r32_uint;
        view.resource = uav_texture_id;
        CHECK(av_d3d_CreateUnorderedAccessView(wire_, uav_view_id, view));

        ResourceDesc buffer = {};
        buffer.dimension = 1u;
        buffer.width = sizeof(WireVertex) * 3u * max_triangles;
        buffer.bind_flags = bind_vertex;
        CHECK(av_d3d_CreateResource(wire_, vertices_id, buffer, 0u, 0u, 0u));

        CHECK(av_d3d_CreateShader(wire_, vs_id, 0u, tir_vs::inputs_count, tir_vs::inputs, tir_vs::outputs_count,
                                   tir_vs::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr, 0xffffffffu, tir_vs::tokens,
                                   sizeof(tir_vs::tokens)));
        CHECK(av_d3d_CreateShader(wire_, coverage_ps_id, 4u, tir_coverage_ps::inputs_count, tir_coverage_ps::inputs,
                                   tir_coverage_ps::outputs_count, tir_coverage_ps::outputs, 0u, nullptr, 0u, nullptr,
                                   0u, nullptr, 0xffffffffu, tir_coverage_ps::tokens,
                                   sizeof(tir_coverage_ps::tokens)));
        CHECK(av_d3d_CreateShader(wire_, uav_ps_id, 4u, tir_uav_ps::inputs_count, tir_uav_ps::inputs,
                                   tir_uav_ps::outputs_count, tir_uav_ps::outputs, 0u, nullptr, 0u, nullptr, 0u,
                                   nullptr, 0xffffffffu, tir_uav_ps::tokens, sizeof(tir_uav_ps::tokens)));
        CHECK(av_d3d_CreateShader(wire_, clip_ps_id, 4u, tir_clip_ps::inputs_count, tir_clip_ps::inputs,
                                   tir_clip_ps::outputs_count, tir_clip_ps::outputs, 0u, nullptr, 0u, nullptr, 0u,
                                   nullptr, 0xffffffffu, tir_clip_ps::tokens, sizeof(tir_clip_ps::tokens)));
        CHECK(av_d3d_CreateShader(wire_, attribute_vs_id, 0u, tir_attribute_vs::inputs_count, tir_attribute_vs::inputs,
                                   tir_attribute_vs::outputs_count, tir_attribute_vs::outputs, 0u, nullptr, 0u,
                                   nullptr, 0u, nullptr, 0xffffffffu, tir_attribute_vs::tokens,
                                   sizeof(tir_attribute_vs::tokens)));
        CHECK(av_d3d_CreateShader(wire_, eval_ps_id, 4u, tir_eval_ps::inputs_count, tir_eval_ps::inputs,
                                   tir_eval_ps::outputs_count, tir_eval_ps::outputs, 0u, nullptr, 0u, nullptr, 0u,
                                   nullptr, 0xffffffffu, tir_eval_ps::tokens, sizeof(tir_eval_ps::tokens)));
        CHECK(av_d3d_CreateShader(wire_, varying_vs_id, 0u, tir_varying_vs::inputs_count, tir_varying_vs::inputs,
                                   tir_varying_vs::outputs_count, tir_varying_vs::outputs, 0u, nullptr, 0u, nullptr,
                                   0u, nullptr, 0xffffffffu, tir_varying_vs::tokens, sizeof(tir_varying_vs::tokens)));
        CHECK(av_d3d_CreateShader(wire_, varying_ps_id, 4u, tir_varying_ps::inputs_count, tir_varying_ps::inputs,
                                   tir_varying_ps::outputs_count, tir_varying_ps::outputs, 0u, nullptr, 0u, nullptr,
                                   0u, nullptr, 0xffffffffu, tir_varying_ps::tokens, sizeof(tir_varying_ps::tokens)));
        CHECK(av_d3d_CreateShader(wire_, clip_value_ps_id, 4u, tir_clip_value_ps::inputs_count,
                                   tir_clip_value_ps::inputs, tir_clip_value_ps::outputs_count,
                                   tir_clip_value_ps::outputs, 0u, nullptr, 0u, nullptr, 0u, nullptr, 0xffffffffu,
                                   tir_clip_value_ps::tokens, sizeof(tir_clip_value_ps::tokens)));
        const InputElement elements[2] = {{0u, 0u, format_r32g32b32a32, 0u, 0u, 0u},
                                          {0u, 16u, format_r32g32, 0u, 0u, 1u}};
        CHECK(av_d3d_CreateInputLayout(wire_, layout_id, 2u, elements));
        const InputElement position[1] = {{0u, 0u, format_r32g32, 0u, 0u, 0u}};
        CHECK(av_d3d_CreateInputLayout(wire_, attribute_layout_id, 1u, position));

        make_blend(blend_or_id, true, logic_op_or);
        make_blend(blend_xor_id, true, logic_op_xor);
        make_blend(blend_write_id, false, 0u);

        make_rasterizer(rasterizer_normal_id, 0u, Depth::clipped);
        for (std::uint32_t samples : forced_counts) {
            make_rasterizer(rasterizer_forced_base_id + samples, samples, Depth::clipped);
            make_rasterizer(rasterizer_unclipped_base_id + samples, samples, Depth::unclipped);
        }
        CHECK_EQ(wire_.refused(), 0u);
    }

    void draw_to_target(const Scene &scene, std::uint32_t samples, std::uint32_t blend, std::uint32_t clear,
                        std::uint32_t *pixels, std::uint32_t ps = coverage_ps_id)
    {
        const std::uint32_t targets[1] = {target_view_id};
        CHECK(av_d3d_SetRenderTargets(wire_, 1u, targets, 0u, 1u, 0u, nullptr));
        CHECK(av_d3d_ClearRenderTargetView(wire_, target_view_id, Float4{{float(clear), 0.0f, 0.0f, 0.0f}}));
        CHECK(av_d3d_SetShader(wire_, 4u, ps));
        CHECK(av_d3d_SetBlendState(wire_, blend, Float4{{0.0f, 0.0f, 0.0f, 0.0f}}, 0xffffffffu));
        draw(scene, samples);
        read(target_id, pixels);
    }

    void draw_attribute(const Scene &scene, std::uint32_t samples, std::uint32_t *pixels)
    {
        const std::uint32_t targets[1] = {target_view_id};
        CHECK(av_d3d_SetRenderTargets(wire_, 1u, targets, 0u, 1u, 0u, nullptr));
        CHECK(av_d3d_ClearRenderTargetView(wire_, target_view_id, Float4{{0.0f, 0.0f, 0.0f, 0.0f}}));
        CHECK(av_d3d_SetShader(wire_, 4u, eval_ps_id));
        CHECK(av_d3d_SetBlendState(wire_, blend_or_id, Float4{{0.0f, 0.0f, 0.0f, 0.0f}}, 0xffffffffu));
        draw(scene, samples, attribute_vs_id, attribute_layout_id);
        read(target_id, pixels);
    }

    void draw_values(const Scene &scene, std::uint32_t samples, std::uint32_t vs, std::uint32_t ps, float *values)
    {
        const std::uint32_t targets[1] = {value_target_view_id};
        CHECK(av_d3d_SetRenderTargets(wire_, 1u, targets, 0u, 1u, 0u, nullptr));
        CHECK(av_d3d_ClearRenderTargetView(wire_, value_target_view_id,
                                           Float4{{unwritten, unwritten, unwritten, unwritten}}));
        CHECK(av_d3d_SetShader(wire_, 4u, ps));
        CHECK(av_d3d_SetBlendState(wire_, blend_write_id, Float4{{0.0f, 0.0f, 0.0f, 0.0f}}, 0xffffffffu));
        draw(scene, samples, vs);
        constexpr std::uint64_t half = size * size * 2u * sizeof(float);
        for (std::uint64_t offset = 0u; offset < 2u * half; offset += half) {
            std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
            std::uint64_t bytes = 0u;
            CHECK(av_d3d_ReadSubresourceRange(wire_, value_target_id, 0u, offset, &hresult, &row_pitch, &depth_pitch,
                                              reinterpret_cast<unsigned char *>(values) + offset, half, &bytes));
            CHECK_EQ(hresult, 0u);
            CHECK_EQ(row_pitch, size * 4u * std::uint32_t(sizeof(float)));
            CHECK_EQ(bytes, half);
        }
        CHECK_EQ(wire_.refused(), 0u);
    }

    // Whether the draws that follow clip depth, as DepthClipEnable asks.
    void rasterize(Depth depth) { depth_ = depth; }

    void draw_to_uav(const Scene &scene, std::uint32_t samples, std::uint32_t *pixels)
    {
        const UavBinding uav = {uav_view_id, 0xffffffffu};
        CHECK(av_d3d_SetRenderTargets(wire_, 0u, nullptr, 0u, 0u, 1u, &uav));
        CHECK(av_d3d_ClearUnorderedAccessViewUint(wire_, uav_view_id, Uint4{{0u, 0u, 0u, 0u}}));
        CHECK(av_d3d_SetShader(wire_, 4u, uav_ps_id));
        draw(scene, samples);
        read(uav_texture_id, pixels);
    }

private:
    std::uint32_t rasterizer_id(std::uint32_t samples) const
    {
        if (samples == 0u) return rasterizer_normal_id;
        return (depth_ == Depth::clipped ? rasterizer_forced_base_id : rasterizer_unclipped_base_id) + samples;
    }

    void make_blend(std::uint32_t id, bool logic, std::uint32_t op)
    {
        BlendDesc desc = {};
        for (RenderTargetBlend &target : desc.targets) {
            target.logic_op_enable = logic ? 1u : 0u;
            target.logic_op = op;
            target.src_blend = blend_one;
            target.dest_blend = blend_zero;
            target.blend_op = blend_op_add;
            target.src_blend_alpha = blend_one;
            target.dest_blend_alpha = blend_zero;
            target.blend_op_alpha = blend_op_add;
            target.write_mask = 0xfu;
        }
        CHECK(av_d3d_CreateBlendState(wire_, id, desc));
    }

    void make_rasterizer(std::uint32_t id, std::uint32_t samples, Depth depth)
    {
        RasterizerDesc desc = {};
        desc.fill_mode = fill_solid;
        desc.cull_mode = cull_none;
        desc.depth_clip = depth == Depth::clipped ? 1u : 0u;
        desc.forced_sample_count = samples;
        CHECK(av_d3d_CreateRasterizerState(wire_, id, desc));
    }

    void draw(const Scene &scene, std::uint32_t samples, std::uint32_t vs = vs_id, std::uint32_t layout = layout_id)
    {
        static WireVertex vertices[3u * max_triangles];
        static float      positions[3u * max_triangles][2];
        const bool        attribute = vs == attribute_vs_id;
        for (std::uint32_t t = 0u; t < scene.count(); t++) {
            for (std::uint32_t i = 0u; i < 3u; i++) {
                const Vertex &v = scene.triangle(t).v[i];
                const float x = float(v.x / 32.0 - 1.0), y = float(1.0 - v.y / 32.0), w = float(v.w);
                vertices[3u * t + i] = WireVertex{x * w, y * w, float(v.z) * w, w, float(v.clip0), float(v.clip1)};
                positions[3u * t + i][0] = x;
                positions[3u * t + i][1] = y;
            }
        }
        const std::uint32_t stride = attribute ? std::uint32_t(sizeof(positions[0])) : std::uint32_t(sizeof(WireVertex));
        const std::uint32_t bytes = stride * 3u * scene.count();
        const Box written = {0u, 0u, 0u, bytes, 1u, 1u};
        CHECK(av_d3d_UpdateSubresource(wire_, vertices_id, 0u, 1u, written, 0u, 0u, 0u,
                                       attribute ? static_cast<const void *>(positions) : vertices, bytes));
        const Viewport viewport = {0.0f, 0.0f, float(size), float(size), 0.0f, 1.0f};
        CHECK(av_d3d_SetViewports(wire_, 1u, &viewport));
        CHECK(av_d3d_SetInputLayout(wire_, layout));
        const VertexBufferBinding binding = {vertices_id, stride, 0u};
        CHECK(av_d3d_SetVertexBuffers(wire_, 0u, 1u, &binding));
        CHECK(av_d3d_SetTopology(wire_, topology_triangles));
        CHECK(av_d3d_SetShader(wire_, 0u, vs));
        CHECK(av_d3d_SetRasterizerState(wire_, rasterizer_id(samples)));
        CHECK(av_d3d_Draw(wire_, 3u * scene.count(), 0u));
    }

    void read(std::uint32_t resource, std::uint32_t *pixels)
    {
        std::uint32_t hresult = 1u, row_pitch = 0u, depth_pitch = 0u;
        std::uint64_t bytes = 0u;
        CHECK(av_d3d_ReadSubresource(wire_, resource, 0u, &hresult, &row_pitch, &depth_pitch, pixels,
                                     size * size * sizeof(std::uint32_t), &bytes));
        CHECK_EQ(hresult, 0u);
        CHECK_EQ(row_pitch, size * 4u);
        CHECK_EQ(wire_.refused(), 0u);
    }

    av::D3dLoopback &wire_;
    Depth            depth_;
};

std::uint32_t mismatches(const char *what, std::uint32_t samples, const std::uint32_t *actual,
                         const std::uint32_t *expected)
{
    std::uint32_t count = 0u;
    for (std::uint32_t i = 0u; i < size * size; i++) {
        if (actual[i] == expected[i]) continue;
        if (count++ < 4u)
            std::fprintf(stderr, "%s at %u samples: pixel (%u, %u) is 0x%08x, D3D's 0x%08x\n", what, samples, i % size,
                         i / size, actual[i], expected[i]);
    }
    return count;
}

av::ObjectStorage<av::D3dBackend> backend_storage;

template <typename Judge>
void on_every_gpu(Judge judge)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    apis.open();
    std::uint32_t judged = 0u;
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++) {
        av::D3d11HostDevice *const device = apis.d3d11_device(index);
        if (device == nullptr) continue;
        CHECK_STATUS(backend_storage.construct(rig.log), av::Status::ok);
        av::D3dBackend &backend = backend_storage.object();
        av::SessionShares unshared;
        CHECK(backend.initialize(unshared, rig.imports, device));
        {
            av::D3dLoopback wire(backend, rig.imports);
            std::uint32_t hresult = 1u, level = 0u;
            CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
            CHECK_EQ(hresult, 0u);
            CHECK(level >= 0xb100u);
            TirRig tir(wire);
            tir.make();
            judge(tir);
            CHECK_EQ(wire.refused(), 0u);
            CHECK(backend.invariants_hold());
        }
        backend.shut_down();
        backend_storage.destroy();
        judged++;
    }
    if (judged == 0u) std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
}

std::uint32_t actual[size * size];
std::uint32_t expected[size * size];
std::uint32_t once[size * size];
float values[4u * size * size];

struct Barycentrics {
    double weight[3];

    Barycentrics(const Triangle &triangle, std::uint32_t px, std::uint32_t py)
    {
        const double cx = double(px) + 0.5, cy = double(py) + 0.5;
        double x[3], y[3];
        for (std::uint32_t i = 0u; i < 3u; i++) {
            const Vertex &v = triangle.v[i];
            const bool placed = v.w > 0.0 && std::fabs(v.x) < guard_band && std::fabs(v.y) < guard_band;
            x[i] = placed ? std::nearbyint(v.x * double(subpixels)) / double(subpixels) : v.x;
            y[i] = placed ? std::nearbyint(v.y * double(subpixels)) / double(subpixels) : v.y;
        }
        const double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        weight[0] = ((x[1] - cx) * (y[2] - cy) - (y[1] - cy) * (x[2] - cx)) / area;
        weight[1] = ((x[2] - cx) * (y[0] - cy) - (y[2] - cy) * (x[0] - cx)) / area;
        weight[2] = 1.0 - weight[0] - weight[1];
    }

    bool inside() const { return weight[0] >= 0.0 && weight[1] >= 0.0 && weight[2] >= 0.0; }

    double screen(const Triangle &triangle, double Vertex::*input) const
    {
        double sum = 0.0;
        for (std::uint32_t i = 0u; i < 3u; i++) sum += weight[i] * (triangle.v[i].*input);
        return sum;
    }

    double perspective(const Triangle &triangle, double Vertex::*input) const
    {
        double sum = 0.0, over_w = 0.0;
        for (std::uint32_t i = 0u; i < 3u; i++) {
            sum += weight[i] * (triangle.v[i].*input) / triangle.v[i].w;
            over_w += weight[i] / triangle.v[i].w;
        }
        return sum / over_w;
    }
};

void expect_varyings(const Triangle &triangle, const Barycentrics &at, double *want)
{
    want[0] = at.perspective(triangle, &Vertex::clip0);
    want[1] = at.screen(triangle, &Vertex::clip0);
    want[2] = triangle.v[0].clip1;
    want[3] = 1.0;
}

void expect_clipped_varyings(const Triangle &triangle, const Barycentrics &at, double *want)
{
    const bool level = triangle.v[0].w == triangle.v[1].w && triangle.v[1].w == triangle.v[2].w;
    want[0] = at.perspective(triangle, &Vertex::clip0);
    want[1] = level ? at.screen(triangle, &Vertex::clip0) : std::nan("");
    want[2] = triangle.v[0].clip1;
    want[3] = 1.0;
}

void expect_clip_values(const Triangle &triangle, const Barycentrics &at, double *want)
{
    want[0] = at.perspective(triangle, &Vertex::clip0);
    want[1] = at.perspective(triangle, &Vertex::clip1);
    want[2] = 0.0;
    want[3] = 1.0;
}

void judge_value(const char *what, std::uint32_t samples, std::uint32_t px, std::uint32_t py, const double *want,
                 std::uint32_t &wrong, std::uint32_t unjudged_if_nan = 0u)
{
    const float *pixel = &values[4u * (py * size + px)];
    bool matches = true;
    for (std::uint32_t i = 0u; i < 4u; i++) {
        const bool unjudged = (unjudged_if_nan >> i & 1u) != 0u && std::isnan(want[i]);
        matches = matches && (unjudged || std::fabs(pixel[i] - want[i]) <= value_tolerance);
    }
    if (matches) return;
    if (wrong++ < 4u)
        std::fprintf(stderr, "%s at %u samples: pixel (%u, %u) is (%g, %g, %g, %g), D3D's (%g, %g, %g, %g)\n", what,
                     samples, px, py, pixel[0], pixel[1], pixel[2], pixel[3], want[0], want[1], want[2], want[3]);
}

// Each pixel holds what the last triangle with a sample of the pattern in it
// wrote at the pixel center, extrapolated where the center is outside it.
template <typename Expect>
std::uint32_t wrong_values(const char *what, const Scene &scene, std::uint32_t samples, Expect expect,
                           std::uint32_t &outside)
{
    std::uint32_t wrong = 0u;
    for (std::uint32_t py = 0u; py < size; py++) {
        for (std::uint32_t px = 0u; px < size; px++) {
            double want[4] = {unwritten, unwritten, unwritten, unwritten};
            for (std::uint32_t t = 0u; t < scene.count(); t++) {
                if (ReferenceTriangle(scene.triangle(t), samples).coverage(px, py) == 0u) continue;
                const Barycentrics at(scene.triangle(t), px, py);
                expect(scene.triangle(t), at, want);
                outside += at.inside() ? 0u : 1u;
            }
            judge_value(what, samples, px, py, want, wrong);
        }
    }
    return wrong;
}

std::uint32_t wrong_clipped_values(const char *what, const Scene &scene, std::uint32_t samples,
                                   std::uint32_t &covered_pixels)
{
    const Triangle &triangle = scene.triangle(0u);
    const ClipReference reference(triangle, samples, Depth::clipped);
    std::uint32_t wrong = 0u;
    for (std::uint32_t py = 0u; py < size; py++) {
        for (std::uint32_t px = 0u; px < size; px++) {
            std::uint32_t covered = 0u, open = 0u;
            reference.judge(px, py, covered, open);
            const bool written = values[4u * (py * size + px) + 3u] != unwritten;
            double want[4] = {unwritten, unwritten, unwritten, unwritten};
            if (covered != 0u || (open != 0u && written))
                expect_clipped_varyings(triangle, Barycentrics(triangle, px, py), want);
            covered_pixels += covered != 0u ? 1u : 0u;
            judge_value(what, samples, px, py, want, wrong, screen_value);
        }
    }
    return wrong;
}

// Samples a scene drawn with OR covers where D3D decides them otherwise,
// judging only the samples D3D decides.
std::uint32_t wrong_clipped(const char *what, const Scene &scene, std::uint32_t samples, Depth depth,
                            std::uint32_t &covered_samples)
{
    std::uint32_t wrong = 0u;
    for (std::uint32_t i = 0u; i < size * size; i++) {
        std::uint32_t covered = 0u, open = 0u;
        for (std::uint32_t t = 0u; t < scene.count(); t++) {
            std::uint32_t inside = 0u, either = 0u;
            ClipReference(scene.triangle(t), samples, depth).judge(i % size, i / size, inside, either);
            covered |= inside;
            open |= either;
        }
        open &= ~covered;
        covered_samples += std::uint32_t(__builtin_popcount(covered));
        if ((actual[i] & ~open) == covered) continue;
        if (wrong++ < 4u)
            std::fprintf(stderr, "%s at %u samples: pixel (%u, %u) is 0x%08x, D3D's 0x%08x, either way at 0x%08x\n",
                         what, samples, i % size, i / size, actual[i], covered, open);
    }
    return wrong;
}

// Drawn with XOR as well, a single triangle covers what it covers with OR:
// no pixel gets two fragments of it, as where the rasterizer splits what it
// clips into triangles.
void expect_each_sample_once(TirRig &rig, const char *what, const Scene &scene, std::uint32_t samples)
{
    std::memcpy(expected, actual, sizeof(expected));
    rig.draw_to_target(scene, samples, blend_xor_id, 0u, actual);
    CHECK_EQ(mismatches(what, samples, actual, expected), 0u);
}

}

TEST(d3d_tir_device, hairlines_or_into_a_single_sample_target_cover_the_forced_pattern)
{
    const Scene scene = hairlines();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : forced_counts) {
            rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
            scene.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("hairlines", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, a_tiling_drawn_with_xor_counts_every_sample_on_a_shared_edge_once)
{
    const Scene scene = tiling();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : multisample_counts) {
            rig.draw_to_target(scene, samples, blend_xor_id, 0u, actual);
            scene.expect(samples, Scene::Combine::logic_xor, 0u, expected);
            CHECK_EQ(mismatches("tiling", samples, actual, expected), 0u);
            CHECK_EQ(actual[30u * size + 30u], (1u << samples) - 1u);
        }
    });
}

// Every sample of the pattern in the triangles' union is covered exactly once,
// including the samples on the edges and vertices they share: a sample
// covered twice cancels itself in the target the triangles XOR into.
TEST(d3d_tir_device, a_sample_on_an_edge_or_vertex_triangles_share_is_covered_exactly_once)
{
    const Scene scene = shared_edges();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : multisample_counts) {
            scene.expect(samples, Scene::Combine::logic_or, 0u, expected);
            scene.expect(samples, Scene::Combine::logic_xor, 0u, once);
            CHECK_EQ(mismatches("shared edges once", samples, once, expected), 0u);
            std::uint32_t on_edges = 0u;
            for (std::uint32_t t = 0u; t < scene.count(); t++) {
                const ReferenceTriangle reference(scene.triangle(t), samples);
                for (std::uint32_t i = 0u; i < size * size; i++)
                    on_edges += std::uint32_t(__builtin_popcount(reference.on_edge(i % size, i / size) &
                                                                 reference.coverage(i % size, i / size)));
            }
            CHECK(on_edges > size);
            rig.draw_to_target(scene, samples, blend_xor_id, 0u, actual);
            CHECK_EQ(mismatches("shared edges", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, clip_distances_clip_each_sample_of_the_forced_pattern)
{
    const Scene scene = clipped();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : high_counts) {
            rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
            scene.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("clipped", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, a_pixel_with_no_covered_sample_runs_no_pixel_shader)
{
    const Scene scene = slivers();
    on_every_gpu([&](TirRig &rig) {
        rig.draw_to_target(scene, 16u, blend_write_id, untouched, actual);
        scene.expect(16u, Scene::Combine::write, untouched, expected);
        CHECK_EQ(mismatches("slivers", 16u, actual, expected), 0u);
        std::uint32_t written = 0u;
        for (std::uint32_t i = 0u; i < size * size; i++) written += actual[i] != untouched ? 1u : 0u;
        CHECK(written > 0u);
    });
}

TEST(d3d_tir_device, a_triangle_whose_plane_turns_edge_on_beside_it_still_covers_the_forced_pattern)
{
    const Scene scene = horizon();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : high_counts) {
            rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
            scene.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("horizon", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, uav_only_rendering_covers_the_forced_pattern_as_a_render_target_does)
{
    const Scene lines = hairlines();
    const Scene clips = clipped();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : multisample_counts) {
            rig.draw_to_uav(lines, samples, actual);
            lines.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("uav hairlines", samples, actual, expected), 0u);
            rig.draw_to_uav(clips, samples, actual);
            clips.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("uav clipped", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, a_draw_without_a_forced_count_after_an_emulated_one_rasterizes_at_one_sample)
{
    const Scene scene = tiling();
    on_every_gpu([&](TirRig &rig) {
        rig.draw_to_target(scene, 16u, blend_or_id, 0u, actual);
        CHECK_EQ(actual[30u * size + 30u], 0xffffu);
        rig.draw_to_target(scene, 0u, blend_or_id, 0u, actual);
        std::uint32_t covered = 0u;
        for (std::uint32_t i = 0u; i < size * size; i++) {
            CHECK(actual[i] <= 1u);
            covered += actual[i];
        }
        CHECK(covered > 2700u && covered < 3100u);
        rig.draw_to_target(scene, 16u, blend_xor_id, 0u, actual);
        scene.expect(16u, Scene::Combine::logic_xor, 0u, expected);
        CHECK_EQ(mismatches("tiling again", 16u, actual, expected), 0u);
    });
}

TEST(d3d_tir_device, interpolation_by_sample_index_reads_the_forced_pattern)
{
    Scene scene;
    scene.quad(4.0, 4.0, 60.0, 60.0);
    on_every_gpu([&](TirRig &rig) {
        rig.draw_attribute(scene, 16u, actual);
        std::uint32_t wrong = 0u;
        for (std::uint32_t y = 0u; y < size; y++) {
            for (std::uint32_t x = 0u; x < size; x++) {
                const bool inside = x >= 4u && x < 60u && y >= 4u && y < 60u;
                wrong += actual[y * size + x] == (inside ? 16u * x : 0u) ? 0u : 1u;
            }
        }
        CHECK_EQ(wrong, 0u);
    });
}

TEST(d3d_tir_device, triangles_in_perspective_snap_and_clip_as_d3d_projects_them)
{
    const Scene scene = perspective();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : high_counts) {
            rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
            scene.expect(samples, Scene::Combine::logic_or, 0u, expected);
            CHECK_EQ(mismatches("perspective", samples, actual, expected), 0u);
        }
    });
}

TEST(d3d_tir_device, every_covered_pixel_gets_its_inputs_interpolated_as_the_pixel_shader_declares_them)
{
    const Scene scene = varyings();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : high_counts) {
            rig.draw_values(scene, samples, varying_vs_id, varying_ps_id, values);
            std::uint32_t outside = 0u;
            CHECK_EQ(wrong_values("varyings", scene, samples, expect_varyings, outside), 0u);
            CHECK(outside > 20u);
        }
    });
}

TEST(d3d_tir_device, inputs_are_interpolated_from_the_vertices_snapped_to_the_rasterizers_fixed_point)
{
    const Scene scene = between_subpixels();
    on_every_gpu([&](TirRig &rig) {
        for (std::uint32_t samples : high_counts) {
            rig.draw_values(scene, samples, varying_vs_id, varying_ps_id, values);
            std::uint32_t outside = 0u;
            CHECK_EQ(wrong_values("between subpixels", scene, samples, expect_varyings, outside), 0u);
            CHECK(outside > 20u);
        }
    });
}

TEST(d3d_tir_device, a_triangle_clipped_to_the_guard_band_has_its_inputs_interpolated_from_its_plane)
{
    const Scene scenes[4] = {steep_behind_the_eye(), steep_past_the_guard_band(),
                             in_range_between_subpixels(steep_behind_the_eye()),
                             in_range_between_subpixels(steep_past_the_guard_band())};
    on_every_gpu([&](TirRig &rig) {
        for (const Scene &scene : scenes) {
            for (std::uint32_t samples : high_counts) {
                rig.draw_values(scene, samples, varying_vs_id, varying_ps_id, values);
                std::uint32_t covered = 0u;
                CHECK_EQ(wrong_clipped_values("clipped varyings", scene, samples, covered), 0u);
                CHECK(covered > 1024u);
            }
        }
    });
}

TEST(d3d_tir_device, a_pixel_shader_reads_clip_distances_interpolated_to_the_pixel_center)
{
    const Scene scenes[2] = {clipped(), perspective()};
    on_every_gpu([&](TirRig &rig) {
        for (const Scene &scene : scenes) {
            rig.draw_values(scene, 16u, vs_id, clip_value_ps_id, values);
            std::uint32_t outside = 0u;
            CHECK_EQ(wrong_values("clip values", scene, 16u, expect_clip_values, outside), 0u);
            CHECK(outside > 0u);
        }
    });
}

TEST(d3d_tir_device, a_pixel_shader_reading_clip_distances_still_sees_the_forced_pattern)
{
    const Scene scene = clipped();
    on_every_gpu([&](TirRig &rig) {
        rig.draw_to_target(scene, 16u, blend_or_id, 0u, actual, clip_ps_id);
        scene.expect(16u, Scene::Combine::logic_or, 0u, expected);
        CHECK_EQ(mismatches("clip reader", 16u, actual, expected), 0u);
    });
}

// Fans whose union is the whole viewport, of triangles reaching behind the
// eye or past the guard band, which D3D clips: drawn with XOR, every sample
// is covered exactly once, the samples on the edges they share included.
TEST(d3d_tir_device, a_fan_reaching_behind_the_eye_or_past_the_guard_band_covers_every_sample_once)
{
    const Scene fans[2] = {ground_fan(), far_fan()};
    on_every_gpu([&](TirRig &rig) {
        for (const Scene &fan : fans) {
            for (std::uint32_t samples : multisample_counts) {
                rig.draw_to_target(fan, samples, blend_xor_id, 0u, actual);
                for (std::uint32_t i = 0u; i < size * size; i++) expected[i] = (1u << samples) - 1u;
                CHECK_EQ(mismatches("fan", samples, actual, expected), 0u);
            }
        }
    });
}

TEST(d3d_tir_device, a_triangle_clipped_to_the_guard_band_covers_the_samples_d3d_covers)
{
    const Scene scenes[3] = {behind_one(), behind_two(), past_the_guard_band()};
    on_every_gpu([&](TirRig &rig) {
        for (const Scene &scene : scenes) {
            for (std::uint32_t samples : high_counts) {
                rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
                std::uint32_t covered = 0u;
                CHECK_EQ(wrong_clipped("clipped", scene, samples, Depth::clipped, covered), 0u);
                CHECK(covered > 4096u);
                expect_each_sample_once(rig, "clipped with xor", scene, samples);
            }
        }
    });
}

TEST(d3d_tir_device, depth_clipping_clips_each_sample_of_the_forced_pattern)
{
    const Scene scenes[2] = {through_the_depth_range(), behind_past_the_far_plane()};
    on_every_gpu([&](TirRig &rig) {
        for (const Scene &scene : scenes) {
            for (std::uint32_t samples : high_counts) {
                std::uint32_t clipped = 0u, unclipped = 0u;
                rig.rasterize(Depth::clipped);
                rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
                CHECK_EQ(wrong_clipped("depth clipped", scene, samples, Depth::clipped, clipped), 0u);
                expect_each_sample_once(rig, "depth clipped with xor", scene, samples);
                rig.rasterize(Depth::unclipped);
                rig.draw_to_target(scene, samples, blend_or_id, 0u, actual);
                CHECK_EQ(wrong_clipped("depth unclipped", scene, samples, Depth::unclipped, unclipped), 0u);
                expect_each_sample_once(rig, "depth unclipped with xor", scene, samples);
                CHECK(clipped > 2048u);
                CHECK(unclipped > clipped + 2048u);
            }
        }
        rig.rasterize(Depth::clipped);
    });
}
