#include "executor/opengl/gl_texture_shape.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::GlTextureShape;

namespace {

constexpr std::uint32_t texture_1d = 0x0DE0u;
constexpr std::uint32_t texture_2d = 0x0DE1u;
constexpr std::uint32_t texture_3d = 0x806Fu;
constexpr std::uint32_t texture_1d_array = 0x8C18u;
constexpr std::uint32_t texture_2d_array = 0x8C1Au;
constexpr std::uint32_t texture_cube_map = 0x8513u;
constexpr std::uint32_t texture_cube_map_array = 0x9009u;
constexpr std::uint32_t texture_2d_multisample = 0x9100u;
constexpr std::uint32_t proxy_texture_2d = 0x8064u;
constexpr std::uint32_t rgba8 = 0x8058u;
constexpr std::uint32_t r8 = 0x8229u;
constexpr std::uint32_t rgba32f = 0x8814u;
constexpr std::uint32_t dxt1 = 0x83F0u;
constexpr std::uint32_t dxt5 = 0x83F3u;
constexpr std::uint32_t astc_6x6 = 0x93B4u;
constexpr std::uint32_t unlisted = 0x1908u;

}

TEST(gl_texture_shape, a_target_is_tracked_when_it_names_storage_and_has_its_binding_to_ask_after)
{ CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 4, 4, 1).binding(), 0x8069u);
  CHECK_EQ(GlTextureShape(texture_cube_map_array, rgba8, 1, 1, 4, 4, 6).binding(), 0x900Au);
  CHECK_EQ(GlTextureShape(texture_2d_multisample, rgba8, 1, 4, 4, 4, 1).binding(), 0x9104u);
  CHECK(GlTextureShape(texture_3d, rgba8, 1, 1, 4, 4, 4).tracked());
  CHECK(!GlTextureShape(proxy_texture_2d, rgba8, 1, 1, 4, 4, 1).tracked());
  CHECK(!GlTextureShape(0x8515u, rgba8, 1, 1, 4, 4, 1).tracked());
  CHECK_EQ(GlTextureShape(proxy_texture_2d, rgba8, 1, 1, 4, 4, 1).binding(), 0u); }

TEST(gl_texture_shape, an_extent_level_count_or_sample_count_below_one_or_a_chain_too_long_is_invalid)
{ CHECK(GlTextureShape(texture_2d, rgba8, 1, 1, 4, 4, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 0, 1, 4, 4, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 1, 0, 4, 4, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 1, 1, 0, 4, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 1, 1, 4, -1, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 1, 1, 4, 4, 0).valid());
  CHECK(GlTextureShape(texture_2d, rgba8, 32, 1, 4, 4, 1).valid());
  CHECK(!GlTextureShape(texture_2d, rgba8, 33, 1, 4, 4, 1).valid());
  CHECK(!GlTextureShape(proxy_texture_2d, rgba8, 1, 1, 4, 4, 1).valid());
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 0, 1, 4, 4, 1).least_bytes(), UINT64_MAX); }

TEST(gl_texture_shape, a_flat_texture_is_its_texels_and_each_level_halves_down_to_one)
{ CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 8, 4, 1).least_bytes(), 8u * 4u * 4u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 4, 1, 8, 4, 1).least_bytes(), (32u + 8u + 2u + 1u) * 4u);
  CHECK_EQ(GlTextureShape(texture_1d, r8, 3, 1, 5, 1, 1).least_bytes(), 5u + 2u + 1u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba32f, 1, 1, 3, 3, 1).least_bytes(), 9u * 16u); }

TEST(gl_texture_shape, array_layers_cube_faces_and_samples_multiply_and_never_halve)
{ CHECK_EQ(GlTextureShape(texture_1d_array, rgba8, 2, 1, 4, 3, 1).least_bytes(), (4u * 3u + 2u * 3u) * 4u);
  CHECK_EQ(GlTextureShape(texture_2d_array, rgba8, 2, 1, 4, 4, 5).least_bytes(), (16u * 5u + 4u * 5u) * 4u);
  CHECK_EQ(GlTextureShape(texture_cube_map, rgba8, 1, 1, 4, 4, 1).least_bytes(), 16u * 6u * 4u);
  CHECK_EQ(GlTextureShape(texture_cube_map_array, rgba8, 1, 1, 4, 4, 12).least_bytes(), 16u * 12u * 4u);
  CHECK_EQ(GlTextureShape(texture_3d, rgba8, 3, 1, 4, 4, 4).least_bytes(), (64u + 8u + 1u) * 4u);
  CHECK_EQ(GlTextureShape(texture_2d_multisample, rgba8, 1, 4, 4, 4, 1).least_bytes(), 16u * 4u * 4u); }

TEST(gl_texture_shape, a_compressed_texture_counts_whole_blocks)
{ CHECK_EQ(GlTextureShape(texture_2d, dxt1, 1, 1, 5, 5, 1).least_bytes(), 2u * 2u * 8u);
  CHECK_EQ(GlTextureShape(texture_2d, dxt5, 1, 1, 4, 4, 1).least_bytes(), 16u);
  CHECK_EQ(GlTextureShape(texture_2d, astc_6x6, 1, 1, 7, 6, 1).least_bytes(), 2u * 1u * 16u); }

TEST(gl_texture_shape, a_format_the_table_cannot_size_is_the_largest_number_at_any_extent_so_no_memory_holds_it)
{ constexpr std::uint32_t fxt1 = 0x86B0u, astc_3x3x3 = 0x93C0u;
  const std::uint32_t formats[] = {unlisted, fxt1, astc_3x3x3, 0u, 0xFFFFFFFFu};
  for (const std::uint32_t format : formats) {
      CHECK(GlTextureShape(texture_2d, format, 1, 1, 1, 1, 1).valid());
      CHECK_EQ(GlTextureShape(texture_2d, format, 1, 1, 1, 1, 1).least_bytes(), UINT64_MAX);
      CHECK_EQ(GlTextureShape(texture_2d_array, format, 3, 1, 64, 64, 4).least_bytes(), UINT64_MAX);
      CHECK_EQ(GlTextureShape(texture_2d_multisample, format, 1, 4, 16, 16, 1).least_bytes(), UINT64_MAX);
  } }

TEST(gl_texture_shape, the_compatibility_float_integer_snorm_and_stencil_formats_each_have_their_own_texel_size)
{ struct Row { std::uint32_t format; std::uint64_t bytes; };
  const Row rows[] = {
      {0x8816u, 4u}, {0x8817u, 4u}, {0x8818u, 4u}, {0x8819u, 8u}, {0x881Cu, 2u}, {0x881Du, 2u}, {0x881Eu, 2u},
      {0x881Fu, 4u}, {0x8D72u, 4u}, {0x8D73u, 4u}, {0x8D74u, 4u}, {0x8D75u, 8u}, {0x8D78u, 2u}, {0x8D79u, 2u},
      {0x8D7Au, 2u}, {0x8D7Bu, 4u}, {0x8D7Eu, 1u}, {0x8D7Fu, 1u}, {0x8D80u, 1u}, {0x8D81u, 2u}, {0x8D84u, 4u},
      {0x8D85u, 4u}, {0x8D86u, 4u}, {0x8D87u, 8u}, {0x8D8Au, 2u}, {0x8D8Bu, 2u}, {0x8D8Cu, 2u}, {0x8D8Du, 4u},
      {0x8D90u, 1u}, {0x8D91u, 1u}, {0x8D92u, 1u}, {0x8D93u, 2u}, {0x9014u, 1u}, {0x9015u, 1u}, {0x9016u, 2u},
      {0x9017u, 1u}, {0x9018u, 2u}, {0x9019u, 2u}, {0x901Au, 4u}, {0x901Bu, 2u}, {0x8DABu, 4u}, {0x8DACu, 5u},
      {0x804Eu, 1u}, {0x8D46u, 1u}, {0x8D47u, 1u}, {0x8D49u, 2u}};
  for (const Row &row : rows) CHECK_EQ(GlTextureShape(texture_2d, row.format, 1, 1, 4, 4, 1).least_bytes(), 16u * row.bytes); }

TEST(gl_texture_shape, a_depth_32f_stencil_8_texel_counts_five_bytes)
{ constexpr std::uint32_t depth32f_stencil8 = 0x8CADu;
  CHECK_EQ(GlTextureShape(texture_2d, depth32f_stencil8, 1, 1, 4, 4, 1).least_bytes(), 16u * 5u); }

TEST(gl_texture_shape, the_legacy_and_packed_sized_formats_each_have_their_own_texel_size)
{ struct Row { std::uint32_t format; std::uint64_t bytes; };
  const Row rows[] = {{0x2A10u, 1u}, {0x8055u, 1u}, {0x804Fu, 2u}, {0x8053u, 8u}, {0x805Au, 8u}, {0x803Bu, 1u},
                      {0x803Du, 2u}, {0x803Fu, 1u}, {0x8041u, 2u}, {0x8043u, 1u}, {0x8044u, 1u}, {0x8046u, 2u},
                      {0x8047u, 4u}, {0x804Au, 1u}, {0x804Cu, 2u}, {0x804Du, 2u}};
  for (const Row &row : rows) CHECK_EQ(GlTextureShape(texture_2d, row.format, 1, 1, 4, 4, 1).least_bytes(), 16u * row.bytes); }

TEST(gl_texture_shape, etc1_latc_and_3dc_blocks_are_four_texels_square)
{ struct Row { std::uint32_t format; std::uint64_t bytes; };
  const Row rows[] = {{0x8D64u, 8u}, {0x8C70u, 8u}, {0x8C71u, 8u}, {0x8C72u, 16u}, {0x8C73u, 16u}, {0x87F9u, 8u},
                      {0x87FAu, 16u}};
  for (const Row &row : rows) {
      CHECK_EQ(GlTextureShape(texture_2d, row.format, 1, 1, 4, 4, 1).least_bytes(), row.bytes);
      CHECK_EQ(GlTextureShape(texture_2d, row.format, 1, 1, 5, 5, 1).least_bytes(), row.bytes * 4u);
  } }

TEST(gl_texture_shape, a_footprint_that_overflows_is_the_largest_number_so_no_memory_holds_it)
{ CHECK_EQ(GlTextureShape(texture_3d, rgba32f, 1, 1, 0x7FFFFFFFFFFFFFFF, 0x7FFFFFFFFFFFFFFF, 0x7FFFFFFFFFFFFFFF)
                 .least_bytes(),
           UINT64_MAX);
  CHECK_EQ(GlTextureShape(texture_2d, rgba32f, 32, 4096, 0x7FFFFFFFFFFFFFFF, 1, 1).least_bytes(), UINT64_MAX); }

TEST(gl_texture_shape, a_sum_of_levels_past_the_largest_number_is_the_largest_number)
{ constexpr std::int64_t widest = 0x7FFFFFFFFFFFFFFF;
  constexpr std::uint32_t r16 = 0x822Au;
  CHECK_EQ(GlTextureShape(texture_1d, r16, 1, 1, widest, 1, 1).least_bytes(), 0xFFFFFFFFFFFFFFFEull);
  CHECK_EQ(GlTextureShape(texture_1d, r16, 2, 1, widest, 1, 1).least_bytes(), UINT64_MAX); }

TEST(gl_texture_shape, a_full_mipmap_chain_halves_every_edge_but_an_array_s_layers_down_to_one_texel)
{ CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1024, 1, 1).full_levels(), 11u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1, 1024, 1).full_levels(), 11u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1, 1, 1).full_levels(), 1u);
  CHECK_EQ(GlTextureShape(texture_3d, rgba8, 1, 1, 4, 4, 64).full_levels(), 7u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 4, 4, 64).full_levels(), 3u);
  CHECK_EQ(GlTextureShape(texture_2d_array, rgba8, 1, 1, 16, 16, 1024).full_levels(), 5u);
  CHECK_EQ(GlTextureShape(texture_1d_array, rgba8, 1, 1, 8, 1000, 1).full_levels(), 4u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 0x7FFFFFFFFFFFFFFF, 1, 1).full_levels(), GlTextureShape::most_levels);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 0, 4, 1).full_levels(), 0u);
  CHECK_EQ(GlTextureShape(proxy_texture_2d, rgba8, 1, 1, 4, 4, 1).full_levels(), 0u); }

TEST(gl_texture_shape, one_level_of_a_chain_is_sized_at_its_own_edges_and_unsized_past_the_chain_or_the_table)
{ CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1024, 1024, 1).level_least_bytes(0u), 4u << 20u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1024, 1024, 1).level_least_bytes(1u), 1u << 20u);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 1024, 1024, 1).level_least_bytes(10u), 4u);
  CHECK_EQ(GlTextureShape(texture_2d_array, rgba8, 1, 1, 16, 16, 8).level_least_bytes(2u), 4u * 4u * 4u * 8u);
  CHECK_EQ(GlTextureShape(texture_3d, rgba8, 1, 1, 8, 8, 8).level_least_bytes(1u), 4u * 4u * 4u * 4u);
  CHECK_EQ(GlTextureShape(texture_cube_map, rgba8, 1, 1, 64, 64, 1).level_least_bytes(1u), 6u * 32u * 32u * 4u);
  CHECK_EQ(GlTextureShape(texture_2d, dxt5, 1, 1, 8, 8, 1).level_least_bytes(1u), 16u);
  CHECK_EQ(GlTextureShape(texture_2d, dxt5, 1, 1, 8, 8, 1).level_least_bytes(2u), 16u);
  CHECK_EQ(GlTextureShape(texture_2d, unlisted, 1, 1, 8, 8, 1).level_least_bytes(0u), UINT64_MAX);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 8, 8, 1).level_least_bytes(GlTextureShape::most_levels), UINT64_MAX);
  CHECK_EQ(GlTextureShape(texture_2d, rgba8, 1, 1, 0, 8, 1).level_least_bytes(0u), UINT64_MAX); }
