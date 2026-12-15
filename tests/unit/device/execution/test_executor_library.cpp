#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "device/execution/executor_library.hpp"
#include "proto/submission/blob_role.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"

#include <cstdint>
#include <sys/stat.h>
#include <unistd.h>

using av::ExecutorLibrary;
using av::MockExecutorOps;
using av::Status;
using av::SubApi;
using av::SurfacePoint;

namespace {

constexpr std::uint8_t some_gpu[16] = {0x42, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

class Opened {
public:
    explicit Opened(std::uint32_t sub_apis) : ops(sub_apis)
    {
        CHECK_STATUS(library.accept(&ops.table()), Status::ok);
        CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
    }

    MockExecutorOps ops;
    ExecutorLibrary library;
};

}

TEST(executor_library, the_host_ram_budget_goes_to_the_executor_with_the_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 13ull << 30, 7ull << 30, 0u, 5ull << 30), Status::ok);
  CHECK_EQ(ops.last_host_ram_bytes(), 13ull << 30);
  CHECK_EQ(ops.last_host_ram_floor_bytes(), 7ull << 30);
  CHECK_EQ(ops.last_video_bytes(), 5ull << 30);
  library.close_domain(); }

TEST(executor_library, the_domain_flags_go_to_the_executor_with_the_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, AV_DOMAIN_GUEST_PAT_HONOURED), Status::ok);
  CHECK_EQ(ops.last_domain_flags(), std::uint32_t{AV_DOMAIN_GUEST_PAT_HONOURED});
  library.close_domain(); }

TEST(executor_library_accept, a_whole_table_of_this_abi_is_available)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENCL);
  ExecutorLibrary library;
  CHECK(!library.available());
  CHECK_EQ(library.sub_apis(), 0u);
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK(library.available());
  CHECK_EQ(library.sub_apis(), AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENCL);
  CHECK_STATUS(library.accept(&ops.table()), Status::invalid_state); }

TEST(executor_library_accept, no_table_leaves_the_device_without_an_executor)
{ ExecutorLibrary library;
  CHECK_STATUS(library.accept(nullptr), Status::ok);
  CHECK(!library.available());
  CHECK_EQ(library.sub_apis(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK_EQ(library.domain(), 0u);
  CHECK(library.create(SubApi::vulkan, AvContextOptions{}, nullptr) == nullptr);
  library.close_domain(); }

TEST(executor_library, the_vram_reserve_goes_to_the_executor_with_the_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 2048u, 0u, 0u, 0u), Status::ok);
  CHECK_EQ(ops.last_vram_reserve_mib(), 2048u);
  library.close_domain(); }

TEST(executor_library_accept, another_abi_version_or_any_missing_operation_is_refused)
{ for (std::uint32_t broken = 0u; broken <= 32u; broken++) {
      MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
      AvExecutorOps  &table = ops.editable();
      switch (broken) {
      case 0u: table.abi_version = AV_EXECUTOR_ABI_VERSION - 1u; break;
      case 1u: table.sub_apis = nullptr; break;
      case 2u: table.allocate_memory = nullptr; break;
      case 25u: table.free_memory = nullptr; break;
      case 26u: table.answer_part = nullptr; break;
      case 27u: table.alias_memory = nullptr; break;
      case 3u: table.open_domain = nullptr; break;
      case 4u: table.close_domain = nullptr; break;
      case 5u: table.create = nullptr; break;
      case 6u: table.destroy = nullptr; break;
      case 7u: table.execute = nullptr; break;
      case 8u: table.end_batch = nullptr; break;
      case 9u: table.poll = nullptr; break;
      case 10u: table.gpu_progress = nullptr; break;
      case 11u: table.set_signal = nullptr; break;
      case 12u: table.import_blob = nullptr; break;
      case 13u: table.release_blob = nullptr; break;
      case 14u: table.imported_handle = nullptr; break;
      case 15u: table.share_object = nullptr; break;
      case 16u: table.open_object = nullptr; break;
      case 17u: table.close_object = nullptr; break;
      case 18u: table.release_shared = nullptr; break;
      case 19u: table.read_image = nullptr; break;
      case 20u: table.export_image = nullptr; break;
      case 21u: table.map_frame = nullptr; break;
      case 22u: table.unmap_frame = nullptr; break;
      case 23u: table.export_surface = nullptr; break;
      case 24u: table.copy_surface = nullptr; break;
      case 28u: table.sync_surface = nullptr; break;
      case 29u: table.map_surface = nullptr; break;
      case 30u: table.shares_memory = nullptr; break;
      case 32u: table.await_batch = nullptr; break;
      default: table.unmap_surface = nullptr; break;
      }
      ExecutorLibrary library;
      CHECK_STATUS(library.accept(&table), Status::invalid_parameter);
      CHECK(!library.available());
  } }

TEST(executor_library, asks_whether_the_domain_it_opened_shares_memory)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK(!library.shares_memory());
  CHECK_EQ(ops.sharing_questions(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(library.shares_memory());
  CHECK_EQ(ops.sharing_questions(), 1u);
  CHECK_EQ(ops.last_sharing_domain(), library.domain());
  ops.share_no_memory();
  CHECK(!library.shares_memory());
  CHECK_EQ(ops.last_sharing_domain(), library.domain());
  library.close_domain();
  CHECK(!library.shares_memory());
  CHECK_EQ(ops.sharing_questions(), 2u); }

TEST(executor_library, a_device_without_an_executor_shares_no_memory)
{ ExecutorLibrary library;
  CHECK_STATUS(library.accept(nullptr), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(!library.shares_memory()); }

TEST(executor_library_sub_apis, bits_the_protocol_does_not_know_are_not_offered)
{ MockExecutorOps ops(0xFFFFFFFFu);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_EQ(library.sub_apis(), 15u); }


TEST(executor_library_domain, is_opened_on_the_device_s_gpu_once_and_closed_once)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_EQ(library.domain(), 0u);
  library.close_domain();
  CHECK_EQ(ops.domains_closed(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(library.domain() != 0u);
  CHECK_EQ(ops.last_domain_gpu(), 0x42u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::invalid_state);
  CHECK_EQ(ops.domains_opened(), 1u);
  const std::uint32_t opened = library.domain();
  library.close_domain();
  CHECK_EQ(ops.domains_closed(), 1u);
  CHECK_EQ(ops.last_closed_domain(), opened);
  CHECK_EQ(library.domain(), 0u);
  library.close_domain();
  CHECK_EQ(ops.domains_closed(), 1u); }

TEST(executor_library_domain, a_gpu_the_library_has_not_got_opens_none)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ops.refuse_domain_at(1u);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::not_found);
  CHECK_EQ(library.domain(), 0u);
  CHECK(library.create(SubApi::vulkan, AvContextOptions{}, nullptr) == nullptr);
  CHECK_EQ(ops.option_creates(), 0u); }


TEST(executor_library_create, makes_an_executor_in_the_device_s_domain_with_its_options_and_share)
{ Opened opened(AV_EXECUTOR_SUB_API_OPENGL);
  AvExecutor *const first = opened.library.create(SubApi::opengl, AvContextOptions{}, nullptr);
  CHECK(first != nullptr);
  const AvContextOptions asked = {4u, 6u, AV_CONTEXT_PROFILE_CORE, AV_CONTEXT_FLAG_DEBUG, 0x77u};
  AvExecutor *const second = opened.library.create(SubApi::opengl, asked, first);
  CHECK(second != nullptr);
  const AvContextOptions seen = opened.ops.last_options();
  CHECK_EQ(seen.major, 4u);
  CHECK_EQ(seen.minor, 6u);
  CHECK_EQ(seen.profile, std::uint32_t{AV_CONTEXT_PROFILE_CORE});
  CHECK_EQ(seen.flags, std::uint32_t{AV_CONTEXT_FLAG_DEBUG});
  CHECK_EQ(seen.domain, opened.library.domain());
  CHECK(opened.ops.last_share() == first);
  CHECK(opened.ops.last_share_live());
  CHECK_EQ(opened.ops.last_sub_api(), std::uint32_t{AV_EXECUTOR_SUB_API_OPENGL});
  opened.library.destroy(second);
  opened.library.destroy(first);
  CHECK_EQ(opened.ops.destroyed(), 2u);
  CHECK_EQ(opened.ops.misuses(), 0u); }

TEST(executor_library_execute, forwards_a_command_and_its_answer)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const executor = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  const std::uint8_t payload[3] = {7u, 8u, 9u};
  std::uint8_t       reply[8] = {};
  std::size_t        produced = 0u;
  CHECK_EQ(opened.library.execute(executor, 0x10001u, payload, sizeof payload, reply, sizeof reply, produced),
           std::uint32_t{AV_EXECUTED});
  CHECK_EQ(produced, sizeof payload);
  CHECK_EQ(reply[2], 9u);
  opened.library.end_batch(executor);
  CHECK(opened.library.poll(executor) == av::HostPoll::idle);
  std::uint64_t marked = 5u, reached = 5u;
  opened.library.gpu_progress(executor, marked, reached);
  CHECK_EQ(marked, 0u);
  CHECK_EQ(reached, 0u);
  opened.library.destroy(executor);
  CHECK_EQ(opened.ops.misuses(), 0u); }

TEST(executor_library_import_blob, forwards_the_import_of_a_key_its_release_and_the_handle_it_made)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const executor = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  AvHostMemory memory = {-1, 0u, 0u};
  CHECK_STATUS(opened.library.allocate_memory(0x30u, 4096u, 1u, memory), Status::ok);
  close(memory.fd);
  CHECK_EQ(opened.library.imported_handle(executor, 0x21u), 0u);
  CHECK_EQ(opened.library.import_blob(executor, 0x21u, 0x30u, av::BlobRole()), std::uint32_t{AV_EXECUTED});
  CHECK_EQ(opened.library.imported_handle(executor, 0x21u), 0x21u | MockExecutorOps::handle_bit);
  std::uint64_t key = 0u;
  CHECK(opened.ops.import_of(0x21u, key));
  CHECK_EQ(key, 0x30u);
  CHECK_EQ(opened.library.import_blob(executor, 0x22u, 0x31u, av::BlobRole()), std::uint32_t{AV_UNDECODABLE});
  opened.library.release_blob(executor, 0x21u);
  CHECK_EQ(opened.library.imported_handle(executor, 0x21u), 0u);
  CHECK_EQ(opened.ops.released(), 1u);
  opened.library.destroy(executor);
  CHECK_EQ(opened.ops.misuses(), 0u); }


TEST(executor_library_memory, is_allocated_and_freed_in_the_device_s_domain_under_its_key)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  opened.ops.set_memory_caching(AV_MEMORY_WRITE_COMBINED);
  AvHostMemory memory = {-1, 0u, 0u};
  CHECK_STATUS(opened.library.allocate_memory(0x01000005u, 8192u, 0x302u, memory), Status::ok);
  const MockExecutorOps::MemoryRequest asked = opened.ops.last_memory_request();
  CHECK_EQ(asked.domain, opened.library.domain());
  CHECK_EQ(asked.key, 0x01000005u);
  CHECK_EQ(asked.size, 8192u);
  CHECK_EQ(asked.request, 0x302u);
  CHECK(memory.fd >= 0);
  CHECK_EQ(memory.size, 8192u);
  CHECK_EQ(memory.caching, std::uint32_t{AV_MEMORY_WRITE_COMBINED});
  struct stat file = {};
  CHECK_EQ(fstat(memory.fd, &file), 0);
  CHECK_EQ(static_cast<std::uint64_t>(file.st_size), 8192u);
  close(memory.fd);
  CHECK_EQ(opened.ops.held_memory(), 1u);
  opened.library.free_memory(0x01000005u);
  CHECK_EQ(opened.ops.memory_frees(), 1u);
  CHECK_EQ(opened.ops.held_memory(), 0u); }

TEST(executor_library_memory, a_library_with_none_to_give_or_no_domain_is_out_of_memory)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  opened.ops.refuse_memory_at(1u);
  AvHostMemory memory = {-1, 0u, 0u};
  CHECK_STATUS(opened.library.allocate_memory(1u, 4096u, 1u, memory), Status::no_memory);
  CHECK_EQ(memory.fd, -1);
  MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.allocate_memory(1u, 4096u, 1u, memory), Status::no_memory);
  library.free_memory(1u);
  CHECK_EQ(ops.memory_allocations(), 0u);
  CHECK_EQ(ops.memory_frees(), 0u);
  ExecutorLibrary none;
  CHECK_STATUS(none.accept(nullptr), Status::ok);
  CHECK_STATUS(none.allocate_memory(1u, 4096u, 1u, memory), Status::no_memory);
  none.free_memory(1u); }

TEST(executor_library_signal, an_executor_is_given_one_and_the_library_calls_it)
{ Opened opened(AV_EXECUTOR_SUB_API_OPENCL);
  AvExecutor *const executor = opened.library.create(SubApi::opencl, AvContextOptions{}, nullptr);
  static std::uint32_t woken = 0u;
  woken = 0u;
  opened.library.set_signal(executor, [](void *) { ++woken; }, nullptr);
  CHECK_EQ(opened.ops.signals_set(), 1u);
  CHECK(opened.ops.fire_signal());
  CHECK_EQ(woken, 1u);
  opened.library.set_signal(nullptr, [](void *) {}, nullptr);
  CHECK_EQ(opened.ops.signals_set(), 1u);
  opened.library.destroy(executor);
  CHECK_EQ(opened.ops.misuses(), 0u); }


TEST(executor_library_shared, shares_opens_and_closes_through_the_library)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const maker = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  AvExecutor *const reader = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  CHECK_EQ(opened.library.share_object(maker, 0x2Au, AV_SHARED_MEMORY, 4096u, 0x40u), std::uint32_t{AV_SHARED_DONE});
  std::uint64_t made = 0u;
  CHECK_EQ(opened.library.open_object(reader, 0x2Au, AV_SHARED_MEMORY, 4096u, 0u, made), std::uint32_t{AV_SHARED_DONE});
  CHECK(made != 0u);
  std::uint64_t held = 0u;
  CHECK(opened.ops.opened_as(reader, 0x2Au, held));
  CHECK_EQ(held, made);
  CHECK_EQ(opened.library.open_object(reader, 0x2Bu, AV_SHARED_MEMORY, 4096u, 0u, made), std::uint32_t{AV_SHARED_UNKNOWN});
  CHECK_EQ(made, 0u);
  opened.library.close_object(reader, 0x2Au, held);
  CHECK(!opened.ops.opened_as(reader, 0x2Au, held));
  CHECK_EQ(opened.ops.closed_objects(), 1u);
  opened.library.destroy(reader);
  opened.library.destroy(maker);
  CHECK_EQ(opened.ops.misuses(), 0u); }

TEST(executor_library_shared, an_open_that_names_nothing_is_refused_and_closed)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const maker = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  AvExecutor *const reader = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  CHECK_EQ(opened.library.share_object(maker, 0x2Au, AV_SHARED_MEMORY, 4096u, 0x40u), std::uint32_t{AV_SHARED_DONE});
  opened.ops.withhold_open_handle_at(1u);
  std::uint64_t made = 7u;
  CHECK_EQ(opened.library.open_object(reader, 0x2Au, AV_SHARED_MEMORY, 4096u, 0u, made), std::uint32_t{AV_SHARED_REFUSED});
  CHECK_EQ(made, 0u);
  CHECK_EQ(opened.ops.closed_objects(), 1u);
  opened.library.destroy(reader);
  opened.library.destroy(maker); }

TEST(executor_library_release_shared, tells_the_library_in_the_device_s_domain_only_with_one_open)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  library.release_shared(0x2Au);
  CHECK_EQ(ops.shared_releases(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  library.release_shared(0x2Au);
  library.release_shared(0u);
  CHECK_EQ(ops.shared_releases(), 2u);
  CHECK_EQ(ops.last_shared_release(), 0u);
  CHECK_EQ(ops.last_domain(), library.domain()); }


TEST(executor_library_images, are_asked_in_the_device_s_domain_and_nothing_without_one)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_D3D);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  AvExportedImage image = {};
  std::uint8_t    pixels[16] = {};
  CHECK(!library.export_image(9u, image));
  CHECK(!library.read_image(9u, pixels, 8u, 2u, 2u));
  CHECK_EQ(ops.last_domain(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(!library.export_image(9u, image));
  CHECK_EQ(ops.last_domain(), library.domain());
  CHECK(!library.read_image(9u, pixels, 8u, 2u, 2u));
  ops.editable().read_image = [](void *, std::uint32_t domain, std::uint64_t key, void *into, std::uint32_t,
                                 std::uint32_t, std::uint32_t) -> std::uint32_t {
      if (domain == 0u || key != 9u) return AV_UNKNOWN;
      static_cast<std::uint8_t *>(into)[0] = 0x5Au;
      return AV_EXECUTED;
  };
  ops.editable().export_image = [](void *, std::uint32_t domain, std::uint64_t key,
                                   AvExportedImage *exported) -> std::uint32_t {
      if (domain == 0u || key != 9u) return AV_UNKNOWN;
      exported->width = 64u;
      return AV_EXECUTED;
  };
  CHECK(library.read_image(9u, pixels, 8u, 2u, 2u));
  CHECK_EQ(pixels[0], 0x5Au);
  CHECK(library.export_image(9u, image));
  CHECK_EQ(image.width, 64u); }

TEST(executor_library_frames, are_mapped_and_unmapped_in_the_device_s_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_D3D);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  std::uint8_t      pixels[16] = {};
  const AvFrameView served = {pixels, 8u, 2u, 2u, 0u};
  ops.serve_frame(0x51u, 3u, served);
  AvFrameView view = {};
  CHECK(!library.map_frame(SurfacePoint(0x51u, 3u), 0u, view));
  library.unmap_frame(SurfacePoint(0x51u, 3u));
  CHECK_EQ(ops.frame_unmaps(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(library.map_frame(SurfacePoint(0x51u, 3u), 0u, view));
  CHECK(view.pixels == pixels);
  CHECK_EQ(ops.last_domain(), library.domain());
  CHECK(!library.map_frame(SurfacePoint(0x51u, 4u), 0u, view));
  library.unmap_frame(SurfacePoint(0x51u, 3u));
  CHECK_EQ(ops.frame_unmaps(), 1u); }

TEST(executor_library_surfaces, are_exported_and_synced_in_the_device_s_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_D3D);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  const AvExportedImage served = {5, 0u, 64u, 32u, 256u, 0u, 0x34325241u, 0u, AV_EXPORT_MODIFIER_IMPLICIT};
  ops.serve_surface(0x51u, served, 3u, 6);
  AvExportedImage image = {9, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
  std::uint64_t   writes = 9u;
  int             fd = 9;
  CHECK(!library.export_surface(0x51u, 0u, image));
  CHECK_EQ(image.fd, -1);
  CHECK(!library.sync_surface(0x51u, 0u, writes, fd));
  CHECK_EQ(writes, 0u);
  CHECK_EQ(fd, -1);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(library.export_surface(0x51u, 0u, image));
  CHECK_EQ(image.fd, 5);
  CHECK_EQ(image.width, 64u);
  CHECK(library.sync_surface(0x51u, 0u, writes, fd));
  CHECK_EQ(writes, 3u);
  CHECK_EQ(fd, 6);
  CHECK_EQ(ops.last_domain(), library.domain());
  CHECK(!library.export_surface(0x52u, 0u, image));
  CHECK_EQ(image.fd, -1);
  CHECK(!library.sync_surface(0x52u, 0u, writes, fd));
  CHECK_EQ(fd, -1); }

namespace {

std::uint32_t composed(void *, std::uint32_t, const AvScanoutPlane *, std::uint32_t, std::uint32_t, std::uint32_t,
                       AvExportedImage *)
{
    return AV_EXECUTED;
}

}

TEST(executor_library_composes, only_a_library_whose_table_composes_planes_does)
{ ExecutorLibrary none;
  CHECK(!none.composes());
  MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  AvScanoutPlane plane = {};
  AvExportedImage image = {};
  CHECK(!library.composes());
  CHECK(!library.compose_planes(&plane, 1u, 8u, 8u, image));
  ops.editable().compose_planes = composed;
  CHECK(library.composes());
  CHECK(library.compose_planes(&plane, 1u, 8u, 8u, image));
  library.close_domain();
  CHECK(library.composes());
  CHECK(!library.compose_planes(&plane, 1u, 8u, 8u, image)); }

namespace {

std::uint32_t aliased(void *, std::uint32_t, std::uint64_t, std::uint32_t, std::uint64_t, AvHostMemory *memory)
{
    *memory = AvHostMemory{7, 4096u, 1u};
    return 0u;
}

std::uint32_t unavailable_surface(void *, std::uint32_t, std::uint64_t, std::uint32_t, AvExportedImage *)
{
    return AV_EXPORT_UNAVAILABLE;
}

std::uint32_t refused_composition(void *, std::uint32_t, const AvScanoutPlane *, std::uint32_t, std::uint32_t,
                                  std::uint32_t, AvExportedImage *)
{
    return AV_UNKNOWN;
}

}

TEST(executor_library_alias_memory, needs_both_domains_and_a_library_that_aliases)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_VULKAN);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  AvHostMemory memory = {-1, 0u, 0u};
  CHECK_STATUS(library.alias_memory(1u, 5u, 2u, memory), Status::no_memory);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK_STATUS(library.alias_memory(1u, 0u, 2u, memory), Status::no_memory);
  CHECK_STATUS(library.alias_memory(1u, 5u, 2u, memory), Status::no_memory);
  CHECK_EQ(memory.fd, -1);
  ops.editable().alias_memory = aliased;
  CHECK_STATUS(library.alias_memory(1u, 5u, 2u, memory), Status::ok);
  CHECK_EQ(memory.fd, 7);
  CHECK(memory.size != 0u); }

TEST(executor_library_lose_device, a_table_without_the_operation_cannot_lose_a_device)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const executor = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  CHECK(executor != nullptr);
  opened.ops.editable().lose_device = nullptr;
  CHECK_STATUS(opened.library.lose_device(executor), Status::not_supported);
  opened.library.destroy(executor); }

TEST(executor_library_surfaces, an_export_the_library_marks_unavailable_says_so_in_the_image_it_leaves)
{ Opened opened(AV_EXECUTOR_SUB_API_D3D);
  opened.ops.editable().export_surface = unavailable_surface;
  AvExportedImage image = {9, 1u, 1u, 1u, 1u, 1u, 1u, 1u, 1u};
  CHECK(!opened.library.export_surface(0x51u, 0u, image));
  CHECK_EQ(image.fd, -1);
  CHECK_EQ(image.reserved, std::uint32_t{AV_EXPORT_UNAVAILABLE}); }

TEST(executor_library_composes, a_composition_the_library_does_not_execute_makes_no_image)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  opened.ops.editable().compose_planes = refused_composition;
  AvScanoutPlane  plane = {};
  AvExportedImage image = {};
  CHECK(opened.library.composes());
  CHECK(!opened.library.compose_planes(&plane, 1u, 8u, 8u, image)); }

TEST(executor_library_surfaces, are_copied_in_the_device_s_domain_only_with_regions_and_a_domain)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_D3D);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  ops.serve_copy(0x51u, 0x52u, true);
  const AvCopyRegion regions[2] = {{0u, 0u, 0u, 0u, 4u, 4u}, {4u, 4u, 8u, 8u, 2u, 2u}};
  CHECK(!library.copy_surface(av::SurfacePair(0x51u, 0x52u), regions, 2u, 100u));
  CHECK_EQ(ops.copies_taken(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(!library.copy_surface(av::SurfacePair(0x51u, 0x52u), nullptr, 2u, 100u));
  CHECK(!library.copy_surface(av::SurfacePair(0x51u, 0x52u), regions, 0u, 100u));
  CHECK_EQ(ops.copies_taken(), 0u);
  CHECK(library.copy_surface(av::SurfacePair(0x51u, 0x52u), regions, 2u, 100u));
  CHECK_EQ(ops.copies_taken(), 1u);
  CHECK_EQ(ops.copy_regions_taken(), 2u);
  CHECK_EQ(ops.copy_wait(), 100u);
  CHECK_EQ(ops.last_domain(), library.domain());
  CHECK(!library.copy_surface(av::SurfacePair(0x53u, 0x52u), regions, 2u, 100u));
  CHECK(!library.copy_surface(av::SurfacePair(0x51u, 0x53u), regions, 2u, 100u));
  ops.serve_copy(0x51u, 0x52u, false);
  CHECK(!library.copy_surface(av::SurfacePair(0x51u, 0x52u), regions, 2u, 100u)); }

TEST(executor_library_surfaces, are_read_in_the_device_s_domain_and_let_go)
{ MockExecutorOps ops(AV_EXECUTOR_SUB_API_D3D);
  ExecutorLibrary library;
  CHECK_STATUS(library.accept(&ops.table()), Status::ok);
  static std::uint32_t pixels[4];
  ops.serve_texture(0x51u, AvFrameView{reinterpret_cast<const std::uint8_t *>(pixels), 16u, 4u, 1u, 0u});
  AvFrameView view = {};
  CHECK(!library.map_surface(0x51u, 10u, view));
  library.unmap_surface(0x51u);
  CHECK_EQ(ops.texture_unmaps(), 0u);
  CHECK_STATUS(library.open_domain(some_gpu, 0u, 0u, 0u, 0u), Status::ok);
  CHECK(!library.map_surface(0u, 10u, view));
  CHECK(library.map_surface(0x51u, 10u, view));
  CHECK_EQ(view.width, 4u);
  CHECK(!library.map_surface(0x52u, 10u, view));
  library.unmap_surface(0x51u);
  CHECK_EQ(ops.texture_unmaps(), 1u); }

TEST(executor_library_lease, an_extension_answers_what_the_library_granted_and_a_return_reaches_it)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const executor = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  CHECK(executor != nullptr);
  opened.ops.set_lease_room(24ull << 20);
  CHECK_EQ(opened.library.extend_lease(executor, 0u, 32ull << 20, 16ull << 20), 16ull << 20);
  CHECK_EQ(opened.ops.lease_extensions(), 1u);
  CHECK_EQ(opened.ops.last_lease_least(), 16ull << 20);
  opened.library.return_lease(executor, 1u, 16ull << 20);
  CHECK_EQ(opened.ops.lease_returned(), 16ull << 20);
  CHECK_EQ(opened.ops.last_lease_kind(), 1u);
  opened.library.destroy(executor); }

TEST(executor_library_lease, a_table_without_leases_grants_every_byte_asked_and_takes_no_return)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  AvExecutor *const executor = opened.library.create(SubApi::vulkan, AvContextOptions{}, nullptr);
  CHECK(executor != nullptr);
  opened.ops.set_lease_room(0u);
  opened.ops.editable().extend_lease = nullptr;
  opened.ops.editable().return_lease = nullptr;
  CHECK_EQ(opened.library.extend_lease(executor, 0u, 64ull << 20, 1u), 64ull << 20);
  opened.library.return_lease(executor, 0u, 8ull << 20);
  CHECK_EQ(opened.ops.lease_extensions(), 0u);
  CHECK_EQ(opened.ops.lease_returned(), 0u);
  opened.library.destroy(executor); }

TEST(executor_library_thread, what_a_leaving_thread_hands_the_library_comes_back_to_it_once_the_thread_is_joined)
{ Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  void *const left = opened.library.leave_thread();
  CHECK(left != nullptr);
  CHECK_EQ(opened.ops.threads_left(), 1u);
  CHECK_EQ(opened.ops.threads_joined(), 0u);
  opened.library.thread_joined(nullptr);
  CHECK_EQ(opened.ops.threads_joined(), 0u);
  opened.library.thread_joined(left);
  CHECK_EQ(opened.ops.threads_joined(), 1u); }

TEST(executor_library_thread, without_a_table_or_its_thread_operations_a_thread_leaves_nothing_to_hand_back)
{ ExecutorLibrary none;
  CHECK(none.leave_thread() == nullptr);
  none.thread_joined(&none);
  Opened opened(AV_EXECUTOR_SUB_API_VULKAN);
  opened.ops.editable().leave_thread = nullptr;
  opened.ops.editable().thread_joined = nullptr;
  CHECK(opened.library.leave_thread() == nullptr);
  opened.library.thread_joined(&opened);
  CHECK_EQ(opened.ops.threads_left(), 0u);
  CHECK_EQ(opened.ops.threads_joined(), 0u); }
