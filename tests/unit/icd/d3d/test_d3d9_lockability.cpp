#include "harness/framework/test_registry.hpp"
#include "icd/d3d/d3d9_lockability.hpp"

#include <stdint.h>

using av::d3d::D3d9Lockability;

namespace {

constexpr uint32_t render_target = 0x1u;
constexpr uint32_t z_buffer = 0x2u;
constexpr uint32_t not_lockable = 0x80u;
constexpr uint32_t texture = 0x10000u;
constexpr uint32_t plain = 0u;
constexpr uint32_t single_sample = 0u;
constexpr uint32_t non_maskable = 1u;
constexpr uint32_t four_samples = 4u;
constexpr uint32_t a8r8g8b8 = 21u;
constexpr uint32_t d16_lockable = 70u;
constexpr uint32_t d32 = 71u;
constexpr uint32_t d24s8 = 75u;
constexpr uint32_t d16 = 80u;
constexpr uint32_t d32f_lockable = 82u;
constexpr uint32_t d32_lockable = 84u;
constexpr uint32_t s8_lockable = 85u;

}

TEST(d3d9_lockability, a_render_target_locks_only_when_made_lockable)
{
    CHECK(D3d9Lockability(render_target, a8r8g8b8, single_sample).lockable());
    CHECK(!D3d9Lockability(render_target | not_lockable, a8r8g8b8, single_sample).lockable());
}

TEST(d3d9_lockability, an_offscreen_plain_surface_always_locks)
{
    CHECK(D3d9Lockability(plain, a8r8g8b8, single_sample).lockable());
    CHECK(D3d9Lockability(plain, d16_lockable, single_sample).lockable());
    CHECK(D3d9Lockability(texture, a8r8g8b8, single_sample).lockable());
}

TEST(d3d9_lockability, a_depth_surface_locks_only_in_a_lockable_depth_format)
{
    const uint32_t lockable[] = {d16_lockable, d32f_lockable, d32_lockable, s8_lockable};
    for (const uint32_t format : lockable) CHECK(D3d9Lockability(z_buffer, format, single_sample).lockable());
    const uint32_t unlockable[] = {d16, d32, d24s8, a8r8g8b8, d16_lockable - 1u, d16_lockable + 1u,
                                   d32f_lockable - 1u, d32f_lockable + 1u, s8_lockable + 1u};
    for (const uint32_t format : unlockable) CHECK(!D3d9Lockability(z_buffer, format, single_sample).lockable());
    CHECK(!D3d9Lockability(z_buffer | not_lockable, d16_lockable, single_sample).lockable());
    CHECK_EQ(D3d9Lockability::format_d16_lockable, d16_lockable);
    CHECK_EQ(D3d9Lockability::format_d32f_lockable, d32f_lockable);
    CHECK_EQ(D3d9Lockability::format_d32_lockable, d32_lockable);
    CHECK_EQ(D3d9Lockability::format_s8_lockable, s8_lockable);
}

TEST(d3d9_lockability, no_multisampled_surface_locks_whatever_else_it_is)
{
    const uint32_t multisampled[] = {non_maskable, four_samples};
    for (const uint32_t samples : multisampled) {
        CHECK(!D3d9Lockability(render_target, a8r8g8b8, samples).lockable());
        CHECK(!D3d9Lockability(plain, a8r8g8b8, samples).lockable());
        CHECK(!D3d9Lockability(z_buffer, d16_lockable, samples).lockable());
    }
}
