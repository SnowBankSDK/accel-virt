#include "executor/sharing/shared_image_shape.hpp"
#include "executor/shim/gl_dma_buf_images.hpp"
#include "harness/executor/gl_dma_buf_images_probe.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <unistd.h>

using av::GlDmaBufImages;
using av::GlDmaBufImagesProbe;
using av::MockPlatform;
using av::SharedImageShape;

TEST(gl_dma_buf_images, a_host_with_no_image_import_takes_no_image_and_binds_none)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(!images.imports_images());
  CHECK(!images.import(7u, 1, SharedImageShape(16u, 16u, 28u, 64u)));
  CHECK(!images.covers(7u, 16u, 16u, 0x8058u));
  CHECK(!images.bind(3u, 7u));
  images.forget(7u);
  images.give_back();
  CHECK_EQ(images.count(), 0u); }

namespace {

int           last_fourcc = 0;
std::uint64_t last_modifier = 0u;
int           last_offset = -1;
int           last_pitch = -1;
unsigned      created = 0u;
unsigned destroyed = 0u;
int      sentinel = 0;

void *fake_create(void *, void *, unsigned, void *, const int *attributes)
{
    created++;
    std::uint64_t low = 0u, high = 0u;
    for (const int *at = attributes; *at != EGL_NONE; at += 2) {
        if (*at == EGL_LINUX_DRM_FOURCC_EXT) last_fourcc = at[1];
        if (*at == EGL_DMA_BUF_PLANE0_OFFSET_EXT) last_offset = at[1];
        if (*at == EGL_DMA_BUF_PLANE0_PITCH_EXT) last_pitch = at[1];
        if (*at == EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT) low = static_cast<std::uint32_t>(at[1]);
        if (*at == EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT) high = static_cast<std::uint32_t>(at[1]);
    }
    last_modifier = high << 32u | low;
    return &sentinel;
}

unsigned fake_destroy(void *, void *)
{
    destroyed++;
    return 1u;
}

void fake_target(unsigned, void *, const int *) {}

constexpr unsigned abgr8888 = 0x34324241u;
constexpr unsigned argb8888 = 0x34325241u;
constexpr uint64_t block_linear = 0x0300000000606010ull;
constexpr uint64_t tiled_elsewhere = 0x0100000000000002ull;
constexpr uint64_t linear = 0u;
constexpr uint32_t dxgi_r8g8b8a8_unorm = 28u;
constexpr uint32_t dxgi_b8g8r8a8_unorm = 87u;

// Lists a tiled modifier ahead of LINEAR, as drivers do, writing no more than the caller has room for.
unsigned listed(int most, uint64_t *modifiers, unsigned *external, int *count, uint64_t last, bool external_last)
{
    const uint64_t offered[] = {block_linear, last};
    const unsigned only[] = {0u, external_last ? 1u : 0u};
    *count = 0;
    for (int at = 0; at < 2 && at < most; at++) {
        modifiers[at] = offered[at];
        external[at] = only[at];
        *count = at + 1;
    }
    return 1u;
}

unsigned lists_rows(void *, int, int most, uint64_t *modifiers, unsigned *external, int *count)
{ return listed(most, modifiers, external, count, linear, false); }

unsigned lists_rows_as_external_only(void *, int, int most, uint64_t *modifiers, unsigned *external, int *count)
{ return listed(most, modifiers, external, count, linear, true); }

unsigned lists_argb_rows_only(void *, int fourcc, int most, uint64_t *modifiers, unsigned *external, int *count)
{ return listed(most, modifiers, external, count, linear, static_cast<unsigned>(fourcc) != argb8888); }

unsigned lists_no_rows(void *, int, int most, uint64_t *modifiers, unsigned *external, int *count)
{ return listed(most, modifiers, external, count, block_linear, false); }

unsigned answers_nothing(void *, int, int, uint64_t *, unsigned *, int *count)
{
    *count = 0;
    return 0u;
}
constexpr unsigned gl_rgba8 = 0x8058u;
constexpr unsigned gl_srgb8_alpha8 = 0x8C43u;
constexpr unsigned gl_rgb565 = 0x8D62u;

}

TEST(gl_dma_buf_images, the_srgb_formats_import_as_the_unorm_format_of_the_same_channel_order)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &lists_rows));
  CHECK(images.import(1u, 3, SharedImageShape(16u, 16u, 28u, 64u)));
  CHECK_EQ(static_cast<unsigned>(last_fourcc), abgr8888);
  CHECK(images.import(2u, 3, SharedImageShape(16u, 16u, 29u, 64u)));
  CHECK_EQ(static_cast<unsigned>(last_fourcc), abgr8888);
  CHECK(images.import(3u, 3, SharedImageShape(16u, 16u, 87u, 64u)));
  CHECK_EQ(static_cast<unsigned>(last_fourcc), argb8888);
  CHECK(images.import(4u, 3, SharedImageShape(16u, 16u, 91u, 64u)));
  CHECK_EQ(static_cast<unsigned>(last_fourcc), argb8888);
  CHECK(!images.import(5u, 3, SharedImageShape(16u, 16u, 2u, 64u)));
  images.give_back();
  GlDmaBufImagesProbe(images).uninstall(); }

TEST(gl_dma_buf_images, an_image_covers_a_texture_of_its_size_in_rgba8_or_srgb8_alpha8_and_in_no_other_format)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &lists_rows));
  CHECK(images.import(1u, 3, SharedImageShape(16u, 8u, 28u, 64u)));
  CHECK(images.covers(1u, 16u, 8u, gl_rgba8));
  CHECK(images.covers(1u, 16u, 8u, gl_srgb8_alpha8));
  CHECK(!images.covers(1u, 16u, 8u, gl_rgb565));
  CHECK(!images.covers(1u, 8u, 16u, gl_srgb8_alpha8));
  CHECK(!images.covers(2u, 16u, 8u, gl_srgb8_alpha8));
  CHECK(images.bind(5u, 1u));
  const unsigned before = destroyed;
  images.forget(1u);
  CHECK_EQ(destroyed, before + 1u);
  GlDmaBufImagesProbe(images).uninstall(); }

TEST(gl_dma_buf_images, a_format_whose_linear_rows_the_driver_takes_only_as_an_external_texture_is_not_imported)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &lists_argb_rows_only));
  const unsigned before = created;
  CHECK(!images.import(1u, 3, SharedImageShape(16u, 16u, 28u, 64u)));
  CHECK(!images.import(2u, 3, SharedImageShape(16u, 16u, 29u, 64u)));
  CHECK_EQ(created, before);
  CHECK(!images.covers(1u, 16u, 16u, gl_rgba8));
  CHECK(images.import(3u, 3, SharedImageShape(16u, 16u, 87u, 64u)));
  CHECK(images.import(4u, 3, SharedImageShape(16u, 16u, 91u, 64u)));
  CHECK_EQ(created, before + 2u);
  CHECK_EQ(static_cast<unsigned>(last_fourcc), argb8888);
  CHECK_EQ(images.count(), 2u);
  images.give_back();
  CHECK_EQ(images.count(), 0u);
  GlDmaBufImagesProbe(images).uninstall(); }

TEST(gl_dma_buf_images, a_driver_that_takes_linear_rows_in_no_format_as_a_2d_texture_imports_its_tiled_layouts_only)
{ MockPlatform platform;
  unsigned (*const answers[])(void *, int, int, uint64_t *, unsigned *, int *) = {&lists_rows_as_external_only,
                                                                                  &lists_no_rows};
  for (const auto answer : answers) {
      GlDmaBufImages images(platform);
      CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, answer));
      const unsigned before = created;
      CHECK(!images.import(1u, 3, SharedImageShape(16u, 16u, 28u, 64u)));
      CHECK(!images.import(2u, 3, SharedImageShape(16u, 16u, 87u, 64u)));
      CHECK_EQ(created, before);
      CHECK(images.import(3u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 64u, block_linear, 0u, 0u)));
      CHECK_EQ(created, before + 1u);
      CHECK_EQ(last_modifier, block_linear);
      CHECK_EQ(images.count(), 1u);
      images.give_back();
      GlDmaBufImagesProbe(images).uninstall();
  } }

TEST(gl_dma_buf_images, a_driver_that_lists_no_modifier_imports_no_image)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(!GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &answers_nothing));
  const unsigned before = created;
  CHECK(!images.import(1u, 3, SharedImageShape(16u, 16u, 28u, 64u)));
  CHECK(!images.import(2u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 64u, block_linear, 0u, 0u)));
  CHECK_EQ(created, before);
  CHECK_EQ(images.count(), 0u);
  GlDmaBufImagesProbe(images).uninstall(); }

TEST(gl_dma_buf_images, a_tiled_share_is_imported_with_its_own_modifier_offset_and_pitch)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &lists_rows));
  CHECK(images.import(1u, 3, SharedImageShape(64u, 32u, dxgi_b8g8r8a8_unorm, 512u, block_linear, 8192u, 0x28u)));
  CHECK_EQ(static_cast<unsigned>(last_fourcc), argb8888);
  CHECK_EQ(last_modifier, block_linear);
  CHECK_EQ(last_offset, 8192);
  CHECK_EQ(last_pitch, 512);
  CHECK(images.covers(1u, 64u, 32u, gl_rgba8));
  CHECK(images.import(2u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 128u, linear, 4096u, 0u)));
  CHECK_EQ(last_modifier, linear);
  CHECK_EQ(last_offset, 4096);
  CHECK_EQ(last_pitch, 128);
  images.give_back();
  GlDmaBufImagesProbe(images).uninstall(); }

TEST(gl_dma_buf_images, a_share_laid_out_in_a_way_the_display_does_not_list_never_reaches_egl)
{ MockPlatform platform;
  GlDmaBufImages images(platform);
  CHECK(GlDmaBufImagesProbe(images).install(&fake_create, &fake_destroy, &fake_target, &lists_rows));
  const unsigned before = created;
  CHECK(!images.import(1u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 64u, tiled_elsewhere, 0u, 0u)));
  CHECK(!images.import(2u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 32u, linear, 0u, 0u)));
  CHECK(!images.import(3u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 64u, block_linear, 0x80000000ull, 0u)));
  CHECK(!images.import(4u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 0x80000000u, block_linear, 0u, 0u)));
  CHECK_EQ(created, before);
  CHECK_EQ(images.count(), 0u);
  CHECK(images.import(5u, 3, SharedImageShape(16u, 16u, dxgi_r8g8b8a8_unorm, 32u, block_linear, 0u, 0u)));
  CHECK_EQ(created, before + 1u);
  images.give_back();
  GlDmaBufImagesProbe(images).uninstall(); }
