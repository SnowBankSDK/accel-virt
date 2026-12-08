#include "executor/vulkan/command_ranges.hpp"
#include "executor/vulkan/image_subresources.hpp"
#include "executor/vulkan/vulkan_addresses.hpp"
#include "executor/vulkan/vulkan_query_pools.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t device = 0x1u;
constexpr std::uint64_t small = 0x100u;
constexpr std::uint64_t large = 0x200u;
constexpr std::uint64_t unknown = 0x2A0u;
constexpr std::uint64_t picture = 0x300u;
constexpr std::uint64_t mipped = 0x400u;
constexpr std::uint64_t compressed = 0x500u;
constexpr std::uint64_t words = 0x580u;
constexpr std::uint64_t volume = 0x600u;
constexpr std::uint64_t solid = 0x680u;
constexpr std::uint64_t sampled = 0x700u;
constexpr std::uint64_t planar = 0x800u;
constexpr std::uint64_t depth = 0x900u;
constexpr std::uint64_t occlusion = 0xA00u;
constexpr std::uint64_t stamps = 0xB00u;
constexpr std::uint64_t measured = 0xC00u;
constexpr std::uint64_t small_bytes = 4096u;
constexpr std::uint64_t large_bytes = 1u << 20;
constexpr std::uint64_t far = std::uint64_t{1} << 40;
constexpr std::uint64_t draw_bytes = sizeof(VkDrawIndirectCommand);

template <typename Handle> Handle as(std::uint64_t handle) { return reinterpret_cast<Handle>(handle); }

VkImageCreateInfo image_of(VkImageType type, VkFormat format, VkExtent3D extent, std::uint32_t mips,
                           std::uint32_t layers, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                           VkImageCreateFlags flags = 0u)
{ VkImageCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  create.flags = flags;
  create.imageType = type;
  create.format = format;
  create.extent = extent;
  create.mipLevels = mips;
  create.arrayLayers = layers;
  create.samples = samples;
  return create; }

VkQueryPoolCreateInfo pool_of(VkQueryType type, std::uint32_t queries)
{ VkQueryPoolCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  create.queryType = type;
  create.queryCount = queries;
  return create; }

VkImageSubresourceLayers layers(VkImageAspectFlags aspect, std::uint32_t mip, std::uint32_t first, std::uint32_t count)
{ return VkImageSubresourceLayers{aspect, mip, first, count}; }

VkImageSubresourceRange range(VkImageAspectFlags aspect, std::uint32_t mip, std::uint32_t levels, std::uint32_t first,
                              std::uint32_t count)
{ return VkImageSubresourceRange{aspect, mip, levels, first, count}; }

VkBufferImageCopy upload(VkDeviceSize offset, VkImageSubresourceLayers named, VkOffset3D at, VkExtent3D extent,
                         std::uint32_t row_length = 0u)
{ return VkBufferImageCopy{offset, row_length, 0u, named, at, extent}; }

VkImageCopy copy_of(VkImageSubresourceLayers from, VkOffset3D from_at, VkImageSubresourceLayers to, VkOffset3D to_at,
                    VkExtent3D extent)
{ return VkImageCopy{from, from_at, to, to_at, extent}; }

VkImageViewCreateInfo view_of(std::uint64_t image, VkImageViewType type, VkImageSubresourceRange viewed)
{ VkImageViewCreateInfo create = {};
  create.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  create.image = as<VkImage>(image);
  create.viewType = type;
  create.subresourceRange = viewed;
  return create; }

constexpr VkImageAspectFlags color = VK_IMAGE_ASPECT_COLOR_BIT;

class Rig {
public:
    Rig() : addresses_(platform_), images_(platform_), queries_(platform_), ranges_(addresses_, images_, queries_)
    { CHECK(addresses_.note_buffer(device, small, small_bytes));
      CHECK(addresses_.note_buffer(device, large, large_bytes));
      take(picture, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {64u, 64u, 1u}, 1u, 1u));
      take(mipped, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {64u, 64u, 1u}, 7u, 4u));
      take(compressed, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, {64u, 64u, 1u}, 1u, 1u));
      take(words, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_R32G32_UINT, {16u, 16u, 1u}, 1u, 1u));
      take(volume, image_of(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, {32u, 32u, 8u}, 2u, 1u, VK_SAMPLE_COUNT_1_BIT,
                            VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT));
      take(solid, image_of(VK_IMAGE_TYPE_3D, VK_FORMAT_R8G8B8A8_UNORM, {32u, 32u, 8u}, 1u, 1u));
      take(sampled, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_UNORM, {64u, 64u, 1u}, 1u, 1u, VK_SAMPLE_COUNT_4_BIT));
      take(planar, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, {64u, 64u, 1u}, 1u, 1u));
      take(depth, image_of(VK_IMAGE_TYPE_2D, VK_FORMAT_D24_UNORM_S8_UINT, {64u, 64u, 1u}, 1u, 1u));
      CHECK_STATUS(queries_.take(occlusion, device, pool_of(VK_QUERY_TYPE_OCCLUSION, 8u)), av::Status::ok);
      CHECK_STATUS(queries_.take(stamps, device, pool_of(VK_QUERY_TYPE_TIMESTAMP, 4u)), av::Status::ok);
      CHECK_STATUS(queries_.take(measured, device, pool_of(VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, 4u)),
                   av::Status::ok); }

    const av::CommandRanges &ranges() const { return ranges_; }

    bool sound() const { return addresses_.invariants_hold() && images_.invariants_hold() && queries_.invariants_hold(); }

private:
    void take(std::uint64_t image, const VkImageCreateInfo &create)
    { CHECK_STATUS(images_.take(image, device, create), av::Status::ok); }

    av::MockPlatform        platform_;
    av::VulkanAddresses     addresses_;
    av::ImageSubresources   images_;
    av::VulkanQueryPools    queries_;
    av::CommandRanges       ranges_;
};

}

TEST(command_ranges, a_fill_from_an_offset_past_its_buffer_is_refused_even_for_the_whole_size)
{ Rig rig;
  CHECK(!rig.ranges().range(as<VkBuffer>(small), 8192u, VK_WHOLE_SIZE));
  CHECK(!rig.ranges().range(as<VkBuffer>(small), small_bytes, VK_WHOLE_SIZE));
  CHECK(rig.ranges().range(as<VkBuffer>(small), small_bytes - 4u, VK_WHOLE_SIZE));
  CHECK(rig.ranges().range(as<VkBuffer>(small), 4000u, 96u));
  CHECK(!rig.ranges().range(as<VkBuffer>(small), 4000u, 97u));
  CHECK(!rig.ranges().range(as<VkBuffer>(unknown), 0u, 4u));
  CHECK(rig.sound()); }

TEST(command_ranges, a_buffer_copy_must_fit_both_buffers_and_never_names_the_whole_size)
{ Rig rig;
  const VkBufferCopy giant = {0u, 0u, std::uint64_t{1} << 30};
  const VkBufferCopy fits = {small_bytes - 16u, large_bytes - 16u, 16u};
  const VkBufferCopy whole = {0u, 0u, VK_WHOLE_SIZE};
  const VkBufferCopy wraps = {8u, 0u, ~std::uint64_t{0} - 4u};
  CHECK(!rig.ranges().copies(as<VkBuffer>(small), as<VkBuffer>(large), 1u, &giant));
  CHECK(rig.ranges().copies(as<VkBuffer>(small), as<VkBuffer>(large), 1u, &fits));
  CHECK(!rig.ranges().copies(as<VkBuffer>(large), as<VkBuffer>(small), 1u, &fits));
  CHECK(!rig.ranges().copies(as<VkBuffer>(small), as<VkBuffer>(large), 1u, &whole));
  CHECK(!rig.ranges().copies(as<VkBuffer>(large), as<VkBuffer>(large), 1u, &wraps));
  CHECK(!rig.ranges().copies(as<VkBuffer>(small), as<VkBuffer>(large), 1u, nullptr));
  VkCopyBufferInfo2 copy = {};
  const VkBufferCopy2 region = {VK_STRUCTURE_TYPE_BUFFER_COPY_2, nullptr, 0u, 0u, std::uint64_t{1} << 30};
  copy.srcBuffer = as<VkBuffer>(large);
  copy.dstBuffer = as<VkBuffer>(small);
  copy.regionCount = 1u;
  copy.pRegions = &region;
  CHECK(!rig.ranges().copies(copy)); }

TEST(command_ranges, indirect_records_are_read_stride_apart_from_their_offset)
{ Rig rig;
  const VkBuffer buffer = as<VkBuffer>(small);
  CHECK(!rig.ranges().records(buffer, far, 1u, 0u, draw_bytes));
  CHECK(rig.ranges().records(buffer, 0u, 256u, 16u, draw_bytes));
  CHECK(!rig.ranges().records(buffer, 0u, 257u, 16u, draw_bytes));
  CHECK(rig.ranges().records(buffer, small_bytes - draw_bytes, 1u, 0xFFFFu, draw_bytes));
  CHECK(!rig.ranges().records(buffer, small_bytes - draw_bytes + 4u, 1u, 0u, draw_bytes));
  CHECK(!rig.ranges().records(buffer, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 20u));
  CHECK(rig.ranges().records(buffer, far, 0u, 16u, draw_bytes));
  CHECK(!rig.ranges().records(as<VkBuffer>(unknown), 0u, 0u, 16u, draw_bytes));
  CHECK(rig.ranges().word(buffer, small_bytes - 4u));
  CHECK(!rig.ranges().word(buffer, small_bytes - 3u)); }

TEST(command_ranges, an_index_buffer_is_held_to_its_buffer_and_unbound_only_at_offset_zero)
{ Rig rig;
  CHECK(rig.ranges().indices(VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE));
  CHECK(!rig.ranges().indices(VK_NULL_HANDLE, 4u, VK_WHOLE_SIZE));
  CHECK(!rig.ranges().indices(as<VkBuffer>(small), far, VK_WHOLE_SIZE));
  CHECK(!rig.ranges().indices(as<VkBuffer>(small), 0u, 8192u));
  CHECK(rig.ranges().indices(as<VkBuffer>(small), 2u, VK_WHOLE_SIZE)); }

TEST(command_ranges, vertex_bindings_may_be_null_at_zero_but_feedback_buffers_must_be_buffers)
{ Rig rig;
  const VkBuffer buffers[2] = {as<VkBuffer>(small), VK_NULL_HANDLE};
  const VkDeviceSize inside[2] = {small_bytes - 4u, 0u};
  const VkDeviceSize past[2] = {small_bytes, 0u};
  const VkDeviceSize null_moved[2] = {0u, 4u};
  const VkDeviceSize sizes[2] = {4u, VK_WHOLE_SIZE};
  const VkDeviceSize long_sizes[2] = {5u, VK_WHOLE_SIZE};
  CHECK(rig.ranges().vertices(2u, buffers, inside, nullptr));
  CHECK(rig.ranges().vertices(2u, buffers, inside, sizes));
  CHECK(!rig.ranges().vertices(2u, buffers, inside, long_sizes));
  CHECK(!rig.ranges().vertices(2u, buffers, past, nullptr));
  CHECK(!rig.ranges().vertices(2u, buffers, null_moved, nullptr));
  CHECK(!rig.ranges().vertices(1u, buffers, nullptr, nullptr));
  CHECK(rig.ranges().feedback(1u, buffers, inside, sizes));
  CHECK(!rig.ranges().feedback(2u, buffers, inside, nullptr));
  CHECK(!rig.ranges().feedback(1u, buffers, past, nullptr));
  CHECK(rig.ranges().counters(2u, buffers, inside));
  CHECK(rig.ranges().counters(2u, nullptr, nullptr));
  CHECK(rig.ranges().counters(1u, buffers, nullptr));
  CHECK(!rig.ranges().counters(1u, buffers, past)); }

TEST(command_ranges, buffer_descriptors_and_views_name_bytes_inside_their_buffer)
{ Rig rig;
  const VkDescriptorBufferInfo infos[2] = {{as<VkBuffer>(small), 0u, VK_WHOLE_SIZE}, {VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE}};
  const VkDescriptorBufferInfo past = {as<VkBuffer>(small), small_bytes, VK_WHOLE_SIZE};
  VkWriteDescriptorSet write = {};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
  write.descriptorCount = 2u;
  write.pBufferInfo = infos;
  CHECK(rig.ranges().writes(write));
  write.descriptorCount = 1u;
  write.pBufferInfo = &past;
  CHECK(!rig.ranges().writes(write));
  write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
  CHECK(rig.ranges().writes(write));
  write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  write.pBufferInfo = nullptr;
  CHECK(!rig.ranges().writes(write));
  CHECK(rig.ranges().described(VK_NULL_HANDLE, 0u, VK_WHOLE_SIZE));
  CHECK(!rig.ranges().described(as<VkBuffer>(small), 0u, small_bytes + 1u));
  VkBufferViewCreateInfo view = {};
  view.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
  view.buffer = as<VkBuffer>(small);
  view.offset = 256u;
  view.range = VK_WHOLE_SIZE;
  CHECK(rig.ranges().view(view));
  view.offset = small_bytes;
  CHECK(!rig.ranges().view(view));
  view.offset = 0u;
  view.range = small_bytes + 16u;
  CHECK(!rig.ranges().view(view)); }

TEST(command_ranges, a_buffer_to_image_copy_past_the_image_s_levels_or_texels_or_the_buffer_is_refused)
{ Rig rig;
  const VkBuffer buffer = as<VkBuffer>(large);
  const VkImage image = as<VkImage>(picture);
  const VkBufferImageCopy whole = upload(0u, layers(color, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy deep_mip = upload(0u, layers(color, 1000u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy far_texels = upload(0u, layers(color, 0u, 0u, 1u), {1 << 30, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy one_over = upload(0u, layers(color, 0u, 0u, 1u), {1, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy far_layer = upload(0u, layers(color, 0u, 1u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy at_end = upload(large_bytes - 64u * 64u * 4u, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                          {64u, 64u, 1u});
  const VkBufferImageCopy past_end = upload(large_bytes - 64u * 64u * 4u + 4u, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                            {64u, 64u, 1u});
  const VkBufferImageCopy long_rows = upload(0u, layers(color, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u}, 8192u);
  CHECK(rig.ranges().loads(buffer, image, 1u, &whole));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &deep_mip));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &far_texels));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &one_over));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &far_layer));
  CHECK(rig.ranges().loads(buffer, image, 1u, &at_end));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &past_end));
  CHECK(!rig.ranges().loads(buffer, image, 1u, &long_rows));
  CHECK(!rig.ranges().loads(as<VkBuffer>(small), image, 1u, &whole));
  CHECK(!rig.ranges().stores(image, as<VkBuffer>(small), 1u, &whole));
  CHECK(rig.ranges().stores(image, buffer, 1u, &whole));
  CHECK(!rig.ranges().loads(buffer, as<VkImage>(sampled), 1u, &whole));
  CHECK(!rig.ranges().loads(buffer, as<VkImage>(unknown), 1u, &whole)); }

TEST(command_ranges, a_mip_level_shrinks_the_texels_a_copy_may_name)
{ Rig rig;
  const VkBufferImageCopy level_three = upload(0u, layers(color, 3u, 2u, 2u), {0, 0, 0}, {8u, 8u, 1u});
  const VkBufferImageCopy too_wide = upload(0u, layers(color, 3u, 0u, 1u), {0, 0, 0}, {9u, 8u, 1u});
  const VkBufferImageCopy remaining = upload(0u, layers(color, 6u, 1u, VK_REMAINING_ARRAY_LAYERS), {0, 0, 0},
                                             {1u, 1u, 1u});
  const VkBufferImageCopy no_layers = upload(0u, layers(color, 0u, 0u, 0u), {0, 0, 0}, {1u, 1u, 1u});
  CHECK(rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(mipped), 1u, &level_three));
  CHECK(!rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(mipped), 1u, &too_wide));
  CHECK(rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(mipped), 1u, &remaining));
  CHECK(!rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(mipped), 1u, &no_layers)); }

TEST(command_ranges, a_plane_copies_the_plane_s_own_subsampled_texels_and_bytes)
{ Rig rig;
  const VkBufferImageCopy chroma = upload(0u, layers(VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u, 1u), {0, 0, 0}, {32u, 32u, 1u});
  const VkBufferImageCopy wide_chroma =
      upload(0u, layers(VK_IMAGE_ASPECT_PLANE_1_BIT, 0u, 0u, 1u), {0, 0, 0}, {33u, 32u, 1u});
  const VkBufferImageCopy luma = upload(0u, layers(VK_IMAGE_ASPECT_PLANE_0_BIT, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy late_luma =
      upload(1u, layers(VK_IMAGE_ASPECT_PLANE_0_BIT, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy third = upload(0u, layers(VK_IMAGE_ASPECT_PLANE_2_BIT, 0u, 0u, 1u), {0, 0, 0}, {1u, 1u, 1u});
  const VkBufferImageCopy whole = upload(0u, layers(color, 0u, 0u, 1u), {0, 0, 0}, {1u, 1u, 1u});
  CHECK(rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &chroma));
  CHECK(!rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &wide_chroma));
  CHECK(rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &luma));
  CHECK(!rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &late_luma));
  CHECK(!rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &third));
  CHECK(!rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(planar), 1u, &whole)); }

TEST(command_ranges, a_depth_or_stencil_copy_names_one_aspect_the_format_has)
{ Rig rig;
  const VkBufferImageCopy stencil = upload(0u, layers(VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy both = upload(0u, layers(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 0u, 1u),
                                        {0, 0, 0}, {64u, 64u, 1u});
  const VkBufferImageCopy colour = upload(0u, layers(color, 0u, 0u, 1u), {0, 0, 0}, {64u, 64u, 1u});
  CHECK(rig.ranges().loads(as<VkBuffer>(small), as<VkImage>(depth), 1u, &stencil));
  CHECK(!rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(depth), 1u, &both));
  CHECK(!rig.ranges().loads(as<VkBuffer>(large), as<VkImage>(depth), 1u, &colour)); }

TEST(command_ranges, an_image_copy_moves_texel_blocks_one_for_one_between_formats)
{ Rig rig;
  const VkImageCopy blocks = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                     {64u, 64u, 1u});
  const VkImageCopy shifted = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {1, 0, 0},
                                      {64u, 64u, 1u});
  const VkImageCopy partial = copy_of(layers(color, 0u, 0u, 1u), {60, 60, 0}, layers(color, 0u, 0u, 1u), {15, 15, 0},
                                      {4u, 4u, 1u});
  CHECK(rig.ranges().copies(as<VkImage>(compressed), as<VkImage>(words), 1u, &blocks));
  CHECK(!rig.ranges().copies(as<VkImage>(compressed), as<VkImage>(words), 1u, &shifted));
  CHECK(rig.ranges().copies(as<VkImage>(compressed), as<VkImage>(words), 1u, &partial));
  const VkImageCopy texels = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                     {16u, 16u, 1u});
  const VkImageCopy too_many = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                       {17u, 16u, 1u});
  CHECK(rig.ranges().copies(as<VkImage>(words), as<VkImage>(compressed), 1u, &texels));
  CHECK(!rig.ranges().copies(as<VkImage>(words), as<VkImage>(compressed), 1u, &too_many));
  CHECK(!rig.ranges().copies(as<VkImage>(picture), as<VkImage>(sampled), 1u, &texels)); }

TEST(command_ranges, a_copy_between_a_volume_and_layers_counts_slices_as_layers)
{ Rig rig;
  const VkImageCopy slices = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 4u), {0, 0, 0},
                                     {32u, 32u, 4u});
  const VkImageCopy more_slices = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 6}, layers(color, 0u, 0u, 4u), {0, 0, 0},
                                          {32u, 32u, 4u});
  const VkImageCopy mismatch = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 3u), {0, 0, 0},
                                       {32u, 32u, 4u});
  const VkImageCopy flat_depth = copy_of(layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                         {8u, 8u, 2u});
  CHECK(rig.ranges().copies(as<VkImage>(solid), as<VkImage>(mipped), 1u, &slices));
  CHECK(!rig.ranges().copies(as<VkImage>(solid), as<VkImage>(mipped), 1u, &more_slices));
  CHECK(!rig.ranges().copies(as<VkImage>(solid), as<VkImage>(mipped), 1u, &mismatch));
  CHECK(!rig.ranges().copies(as<VkImage>(picture), as<VkImage>(mipped), 1u, &flat_depth)); }

TEST(command_ranges, a_resolve_goes_from_many_samples_to_one_and_a_blit_stays_inside_both_images)
{ Rig rig;
  const VkImageResolve resolve = {layers(color, 0u, 0u, 1u), {0, 0, 0}, layers(color, 0u, 0u, 1u), {0, 0, 0},
                                  {64u, 64u, 1u}};
  CHECK(rig.ranges().resolves(as<VkImage>(sampled), as<VkImage>(picture), 1u, &resolve));
  CHECK(!rig.ranges().resolves(as<VkImage>(picture), as<VkImage>(picture), 1u, &resolve));
  CHECK(!rig.ranges().resolves(as<VkImage>(sampled), as<VkImage>(sampled), 1u, &resolve));
  VkImageBlit blit = {layers(color, 0u, 0u, 1u), {{0, 0, 0}, {64, 64, 1}}, layers(color, 2u, 1u, 1u),
                      {{16, 16, 0}, {0, 0, 1}}};
  CHECK(rig.ranges().blits(as<VkImage>(picture), as<VkImage>(mipped), 1u, &blit));
  blit.dstOffsets[0].x = 17;
  CHECK(!rig.ranges().blits(as<VkImage>(picture), as<VkImage>(mipped), 1u, &blit));
  blit.dstOffsets[0].x = -1;
  CHECK(!rig.ranges().blits(as<VkImage>(picture), as<VkImage>(mipped), 1u, &blit));
  blit.dstOffsets[0].x = 0;
  blit.dstSubresource.layerCount = 2u;
  CHECK(!rig.ranges().blits(as<VkImage>(picture), as<VkImage>(mipped), 1u, &blit));
  CHECK(!rig.ranges().blits(as<VkImage>(sampled), as<VkImage>(picture), 1u, &blit)); }

TEST(command_ranges, a_clear_or_barrier_range_past_the_image_s_levels_or_layers_is_refused)
{ Rig rig;
  const VkImageSubresourceRange far_layer = range(color, 0u, 1u, 4096u, 1u);
  const VkImageSubresourceRange everything = range(color, 0u, VK_REMAINING_MIP_LEVELS, 0u, VK_REMAINING_ARRAY_LAYERS);
  const VkImageSubresourceRange no_levels = range(color, 0u, 0u, 0u, 1u);
  const VkImageSubresourceRange deep = range(color, 5u, 3u, 0u, 1u);
  const VkImageSubresourceRange wrong_aspect = range(VK_IMAGE_ASPECT_DEPTH_BIT, 0u, 1u, 0u, 1u);
  const VkImageSubresourceRange depth_stencil =
      range(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0u, 1u, 0u, 1u);
  CHECK(!rig.ranges().ranges(as<VkImage>(picture), 1u, &far_layer));
  CHECK(rig.ranges().ranges(as<VkImage>(mipped), 1u, &everything));
  CHECK(!rig.ranges().ranges(as<VkImage>(mipped), 1u, &no_levels));
  CHECK(!rig.ranges().ranges(as<VkImage>(mipped), 1u, &deep));
  CHECK(!rig.ranges().ranges(as<VkImage>(picture), 1u, &wrong_aspect));
  CHECK(rig.ranges().ranges(as<VkImage>(depth), 1u, &depth_stencil));
  CHECK(!rig.ranges().ranges(as<VkImage>(depth), 1u, &everything));
  VkImageMemoryBarrier image_barrier = {};
  image_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  image_barrier.image = as<VkImage>(picture);
  image_barrier.subresourceRange = far_layer;
  VkBufferMemoryBarrier buffer_barrier = {};
  buffer_barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  buffer_barrier.buffer = as<VkBuffer>(small);
  buffer_barrier.size = VK_WHOLE_SIZE;
  CHECK(rig.ranges().barriers(1u, &buffer_barrier, 0u, nullptr));
  CHECK(!rig.ranges().barriers(1u, &buffer_barrier, 1u, &image_barrier));
  buffer_barrier.offset = small_bytes;
  CHECK(!rig.ranges().barriers(1u, &buffer_barrier, 0u, nullptr));
  VkImageMemoryBarrier2 image_barrier2 = {};
  image_barrier2.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  image_barrier2.image = as<VkImage>(mipped);
  image_barrier2.subresourceRange = everything;
  VkDependencyInfo dependency = {};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.imageMemoryBarrierCount = 1u;
  dependency.pImageMemoryBarriers = &image_barrier2;
  CHECK(rig.ranges().barriers(1u, &dependency));
  image_barrier2.subresourceRange = deep;
  CHECK(!rig.ranges().barriers(1u, &dependency));
  VkHostImageLayoutTransitionInfo transition = {};
  transition.sType = VK_STRUCTURE_TYPE_HOST_IMAGE_LAYOUT_TRANSITION_INFO;
  transition.image = as<VkImage>(picture);
  transition.subresourceRange = far_layer;
  CHECK(!rig.ranges().transitions(1u, &transition));
  transition.subresourceRange = everything;
  CHECK(rig.ranges().transitions(1u, &transition)); }

TEST(command_ranges, an_image_view_past_its_image_s_levels_is_refused_and_a_flat_view_of_a_volume_names_slices)
{ Rig rig;
  CHECK(!rig.ranges().view(view_of(picture, VK_IMAGE_VIEW_TYPE_2D, range(color, 200u, 1u, 0u, 1u))));
  CHECK(rig.ranges().view(view_of(mipped, VK_IMAGE_VIEW_TYPE_2D_ARRAY, range(color, 2u, VK_REMAINING_MIP_LEVELS, 1u, 3u))));
  CHECK(!rig.ranges().view(view_of(mipped, VK_IMAGE_VIEW_TYPE_2D_ARRAY, range(color, 0u, 1u, 1u, 4u))));
  CHECK(rig.ranges().view(view_of(volume, VK_IMAGE_VIEW_TYPE_2D_ARRAY, range(color, 0u, 1u, 0u, 8u))));
  CHECK(!rig.ranges().view(view_of(volume, VK_IMAGE_VIEW_TYPE_2D_ARRAY, range(color, 0u, 1u, 0u, 9u))));
  CHECK(rig.ranges().view(view_of(volume, VK_IMAGE_VIEW_TYPE_2D, range(color, 1u, 1u, 3u, 1u))));
  CHECK(!rig.ranges().view(view_of(volume, VK_IMAGE_VIEW_TYPE_2D, range(color, 1u, 1u, 4u, 1u))));
  CHECK(!rig.ranges().view(view_of(volume, VK_IMAGE_VIEW_TYPE_2D_ARRAY, range(color, 0u, 2u, 0u, 1u))));
  CHECK(!rig.ranges().view(view_of(solid, VK_IMAGE_VIEW_TYPE_2D, range(color, 0u, 1u, 0u, 1u))));
  CHECK(rig.ranges().view(view_of(solid, VK_IMAGE_VIEW_TYPE_3D, range(color, 0u, 1u, 0u, 1u))));
  CHECK(!rig.ranges().view(view_of(solid, VK_IMAGE_VIEW_TYPE_3D, range(color, 0u, 1u, 1u, 1u))));
  CHECK(!rig.ranges().view(view_of(unknown, VK_IMAGE_VIEW_TYPE_2D, range(color, 0u, 1u, 0u, 1u)))); }

TEST(command_ranges, a_sliced_view_names_slices_of_one_level_of_a_volume)
{ Rig rig;
  VkImageViewSlicedCreateInfoEXT slices = {};
  slices.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_SLICED_CREATE_INFO_EXT;
  slices.sliceOffset = 2u;
  slices.sliceCount = VK_REMAINING_3D_SLICES_EXT;
  VkImageViewCreateInfo view = view_of(solid, VK_IMAGE_VIEW_TYPE_3D, range(color, 0u, 1u, 0u, 1u));
  view.pNext = &slices;
  CHECK(rig.ranges().view(view));
  slices.sliceCount = 7u;
  CHECK(!rig.ranges().view(view));
  slices.sliceOffset = 8u;
  slices.sliceCount = 1u;
  CHECK(!rig.ranges().view(view));
  VkImageViewCreateInfo flat = view_of(picture, VK_IMAGE_VIEW_TYPE_2D, range(color, 0u, 1u, 0u, 1u));
  slices.sliceOffset = 0u;
  flat.pNext = &slices;
  CHECK(!rig.ranges().view(flat)); }

TEST(command_ranges, recorded_queries_must_lie_in_their_pool_and_suit_its_type)
{ Rig rig;
  const VkQueryPool pool = as<VkQueryPool>(occlusion);
  CHECK(!rig.ranges().queries(pool, 0u, 0x10000000u));
  CHECK(rig.ranges().queries(pool, 0u, 8u));
  CHECK(!rig.ranges().queries(pool, 8u, 0u));
  CHECK(!rig.ranges().stamps(as<VkQueryPool>(stamps), 0x00FFFFFFu, 1u));
  CHECK(rig.ranges().stamps(as<VkQueryPool>(stamps), 3u, 1u));
  CHECK(!rig.ranges().stamps(pool, 0u, 1u));
  CHECK(!rig.ranges().begins(pool, 1000000u, 1u));
  CHECK(rig.ranges().begins(pool, 7u, 1u));
  CHECK(!rig.ranges().begins(as<VkQueryPool>(stamps), 0u, 1u));
  CHECK(!rig.ranges().begins(as<VkQueryPool>(unknown), 0u, 1u));
  CHECK(rig.ranges().describes(as<VkQueryPool>(measured), 0u, 4u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR));
  CHECK(!rig.ranges().describes(as<VkQueryPool>(measured), 2u, 4u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR));
  CHECK(!rig.ranges().describes(as<VkQueryPool>(measured), 0u, 1u, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SIZE_KHR));
  CHECK(!rig.ranges().describes(pool, 0u, 1u, VK_QUERY_TYPE_OCCLUSION)); }

TEST(command_ranges, a_query_in_a_multiview_subpass_takes_a_slot_for_every_view)
{ Rig rig;
  CHECK(rig.ranges().begins(as<VkQueryPool>(occlusion), 6u, 2u));
  CHECK(!rig.ranges().begins(as<VkQueryPool>(occlusion), 7u, 2u));
  CHECK(rig.ranges().stamps(as<VkQueryPool>(stamps), 0u, 4u));
  CHECK(!rig.ranges().stamps(as<VkQueryPool>(stamps), 1u, 4u)); }

TEST(command_ranges, query_results_are_copied_only_into_the_room_after_their_offset)
{ Rig rig;
  const VkQueryPool pool = as<VkQueryPool>(occlusion);
  const VkBuffer buffer = as<VkBuffer>(small);
  CHECK(rig.ranges().results(pool, 0u, 8u, buffer, small_bytes - 32u, 4u, 0u));
  CHECK(!rig.ranges().results(pool, 0u, 8u, buffer, small_bytes - 31u, 4u, 0u));
  CHECK(!rig.ranges().results(pool, 0u, 8u, buffer, far, 4u, 0u));
  CHECK(!rig.ranges().results(pool, 0u, 9u, buffer, 0u, 4u, 0u));
  CHECK(!rig.ranges().results(pool, 0u, 1u, as<VkBuffer>(unknown), 0u, 4u, 0u)); }
