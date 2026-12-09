#include "executor/shim/gl_texture_modifiers.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::GlTextureModifiers;

namespace {

constexpr std::uint32_t dxgi_r16g16b16a16_float = 10u;
constexpr std::uint32_t dxgi_r8g8b8a8_unorm = 28u;
constexpr std::uint32_t dxgi_r8g8b8a8_unorm_srgb = 29u;
constexpr std::uint32_t dxgi_b8g8r8a8_unorm = 87u;
constexpr std::uint32_t dxgi_b8g8r8a8_unorm_srgb = 91u;
constexpr std::uint32_t dxgi_unknown_format = 0xFFFFu;
constexpr int           abgr8888 = 0x34324241;
constexpr int           argb8888 = 0x34325241;
constexpr std::uint64_t linear = 0u;
constexpr std::uint64_t block_linear_a = 0x0300000000606010ull;
constexpr std::uint64_t block_linear_b = 0x0300000000606014ull;
constexpr std::uint64_t block_linear_c = 0x0300000000606015ull;
constexpr std::uint64_t tiled_elsewhere = 0x0100000000000002ull;

int display = 0;
int asked_most = 0;

// An NVIDIA-like display: block-linear layouts for every target, LINEAR as an external texture only, and in ARGB
// one block-linear layout external only too.
unsigned nvidia_like(void *, int fourcc, int most, std::uint64_t *modifiers, unsigned *external, int *count)
{
    asked_most = most;
    const std::uint64_t offered[] = {block_linear_a, block_linear_b, block_linear_c, linear};
    const unsigned      only[] = {0u, 0u, fourcc == argb8888 ? 1u : 0u, 1u};
    *count = 0;
    for (int at = 0; at < 4 && at < most; at++) {
        modifiers[at] = offered[at];
        external[at] = only[at];
        *count = at + 1;
    }
    return 1u;
}

// More modifiers than anyone has room for: the display writes as many as the caller asks for and no more.
unsigned too_many(void *, int, int most, std::uint64_t *modifiers, unsigned *external, int *count)
{
    for (int at = 0; at < most; at++) {
        modifiers[at] = block_linear_a + static_cast<std::uint64_t>(at);
        external[at] = 0u;
    }
    *count = most;
    return 1u;
}

unsigned refuses(void *, int, int, std::uint64_t *, unsigned *, int *count)
{
    *count = 0;
    return 0u;
}

unsigned rows_only(void *, int fourcc, int most, std::uint64_t *modifiers, unsigned *external, int *count)
{
    *count = 0;
    if (fourcc != abgr8888 || most < 1) return 1u;
    modifiers[0] = linear;
    external[0] = 0u;
    *count = 1;
    return 1u;
}

}

TEST(gl_texture_modifiers, keeps_each_format_s_modifiers_that_are_not_external_only)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &nvidia_like);
  CHECK(modifiers.any());
  CHECK_EQ(asked_most, static_cast<int>(GlTextureModifiers::most_modifiers));
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, block_linear_a));
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, block_linear_b));
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, block_linear_c));
  CHECK(!modifiers.takes(dxgi_r8g8b8a8_unorm, linear));
  CHECK(modifiers.takes(dxgi_b8g8r8a8_unorm, block_linear_b));
  CHECK(!modifiers.takes(dxgi_b8g8r8a8_unorm, block_linear_c));
  CHECK(!modifiers.takes(dxgi_b8g8r8a8_unorm, linear));
  CHECK(!modifiers.takes(dxgi_r8g8b8a8_unorm, tiled_elsewhere)); }

TEST(gl_texture_modifiers, an_srgb_format_is_taken_as_the_unorm_format_of_its_channel_order_and_no_other_format_is)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &nvidia_like);
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm_srgb, block_linear_c));
  CHECK(!modifiers.takes(dxgi_b8g8r8a8_unorm_srgb, block_linear_c));
  CHECK(modifiers.takes(dxgi_b8g8r8a8_unorm_srgb, block_linear_a));
  CHECK(!modifiers.takes(dxgi_r16g16b16a16_float, block_linear_a));
  CHECK(!modifiers.takes(dxgi_unknown_format, block_linear_a)); }

TEST(gl_texture_modifiers, the_common_modifiers_are_the_offered_ones_the_display_takes_in_the_order_offered)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &nvidia_like);
  const std::uint64_t offered[] = {tiled_elsewhere, block_linear_c, linear, block_linear_a};
  std::uint64_t       kept[4] = {};
  CHECK_EQ(modifiers.common(dxgi_r8g8b8a8_unorm, offered, 4u, kept), 2u);
  CHECK_EQ(kept[0], block_linear_c);
  CHECK_EQ(kept[1], block_linear_a);
  std::uint64_t argb[4] = {};
  CHECK_EQ(modifiers.common(dxgi_b8g8r8a8_unorm, offered, 4u, argb), 1u);
  CHECK_EQ(argb[0], block_linear_a);
  CHECK_EQ(modifiers.common(dxgi_r8g8b8a8_unorm, offered, 1u, kept), 0u);
  CHECK_EQ(modifiers.common(dxgi_r8g8b8a8_unorm, nullptr, 4u, kept), 0u);
  CHECK_EQ(modifiers.common(dxgi_r8g8b8a8_unorm, offered, 4u, nullptr), 0u); }

TEST(gl_texture_modifiers, nothing_is_common_with_a_display_that_takes_none_of_the_offered_layouts)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &rows_only);
  const std::uint64_t offered[] = {block_linear_a, block_linear_b};
  std::uint64_t       kept[2] = {7u, 9u};
  CHECK_EQ(modifiers.common(dxgi_r8g8b8a8_unorm, offered, 2u, kept), 0u);
  CHECK_EQ(kept[0], 7u);
  CHECK_EQ(kept[1], 9u);
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, linear));
  CHECK(!modifiers.takes(dxgi_b8g8r8a8_unorm, linear)); }

TEST(gl_texture_modifiers, a_display_that_lists_more_than_there_is_room_for_fills_the_room_and_no_more)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &too_many);
  const std::uint64_t last = block_linear_a + GlTextureModifiers::most_modifiers - 1u;
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, last));
  CHECK(!modifiers.takes(dxgi_r8g8b8a8_unorm, last + 1u)); }

TEST(gl_texture_modifiers, a_display_that_answers_nothing_or_was_never_asked_takes_nothing)
{ GlTextureModifiers never;
  CHECK(!never.any());
  CHECK(!never.takes(dxgi_r8g8b8a8_unorm, linear));
  GlTextureModifiers refused;
  refused.learn(&display, &refuses);
  CHECK(!refused.any());
  GlTextureModifiers no_query;
  no_query.learn(&display, nullptr);
  CHECK(!no_query.any());
  GlTextureModifiers no_display;
  no_display.learn(nullptr, &nvidia_like);
  CHECK(!no_display.any()); }

TEST(gl_texture_modifiers, forgetting_the_display_takes_nothing_until_it_is_learned_again)
{ GlTextureModifiers modifiers;
  modifiers.learn(&display, &nvidia_like);
  modifiers.forget();
  CHECK(!modifiers.any());
  CHECK(!modifiers.takes(dxgi_r8g8b8a8_unorm, block_linear_a));
  modifiers.learn(&display, &rows_only);
  CHECK(modifiers.takes(dxgi_r8g8b8a8_unorm, linear));
  CHECK(!modifiers.takes(dxgi_r8g8b8a8_unorm, block_linear_a)); }
