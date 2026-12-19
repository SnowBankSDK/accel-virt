#include "core/support/status.hpp"
#include "device/context/device_context_table.hpp"
#include "device/gpu/device_capset.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/context/host_ram_policy.hpp"
#include "harness/host/host_violation.hpp"
#include "device/feasibility/host_feasibility.hpp"
#include "harness/host/mock_host.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/host_ram_policy.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/context/protocol_version.hpp"

#include <cstdint>
#include <cstring>

using av::CapsetInfo;
using av::DeviceCapset;
using av::GpuIdentity;
using av::HostViolation;
using av::HostFeasibility;
using av::HostRamPolicy;
using av::MockHost;
using av::Status;
using av::SubApi;

namespace {

constexpr std::uint8_t first[GpuIdentity::uuid_bytes] = {1};
constexpr std::uint8_t second[GpuIdentity::uuid_bytes] = {2};
std::uint64_t decided(MockHost &host)
{
    return HostFeasibility(host).features();
}

}

TEST(device_capset_describe, offers_vulkan_every_ring_order_and_the_bound_gpu)
{ MockHost host;
  host.add_gpu(first);
  host.add_gpu(GpuIdentity(0x1002u, 0x744Cu, GpuIdentity::integrated_gpu, second, 1u << 30, 2u << 30, "radeon"));
  DeviceCapset capset(host);
  CHECK(!capset.described());
  capset.describe(1u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(capset.described());
  const CapsetInfo &info = capset.info();
  CHECK_EQ(info.version().major_version(), av::ProtocolVersion::current_major);
  CHECK_EQ(info.version().minor_version(), av::ProtocolVersion::current_minor);
  CHECK(info.offers(SubApi::vulkan));
  CHECK(!info.offers(SubApi::opengl));
  CHECK(!info.offers(SubApi::opencl));
  CHECK_EQ(info.max_contexts(), av::DeviceContextTable::max_contexts);
  CHECK(info.accepts_ring_order(12u) && info.accepts_ring_order(24u));
  CHECK(!info.accepts_ring_order(11u) && !info.accepts_ring_order(25u));
  CHECK(!info.has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK_EQ(info.gpu().vendor_id(), 0x1002u);
  CHECK_EQ(info.gpu().device_id(), 0x744Cu);
  CHECK_EQ(info.gpu().device_type(), GpuIdentity::integrated_gpu);
  CHECK(std::memcmp(info.gpu().uuid(), second, sizeof second) == 0);
  CHECK_EQ(info.gpu().shared_memory(), HostRamPolicy::least_budget);
  CHECK(std::strcmp(info.gpu().name(), "radeon") == 0);
  std::uint8_t bytes[CapsetInfo::encoded_size] = {};
  CHECK_STATUS(info.encode(bytes, sizeof bytes), Status::ok);
  CapsetInfo decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok); }

TEST(device_capset_describe, offers_host_visible_memory_exactly_when_there_is_a_window)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK(!capset.info().has_feature(2u));
  CHECK(!capset.info().has_feature(4u));

  MockHost windowless;
  windowless.add_gpu(first);
  DeviceCapset none(windowless);
  none.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(windowless));
  CHECK(!none.info().has_feature(CapsetInfo::feature_host_visible_memory)); }

TEST(device_capset_describe, offers_exactly_the_sub_apis_the_executor_offers)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset both(host);
  both.describe(0u, static_cast<std::uint32_t>(SubApi::opengl) | static_cast<std::uint32_t>(SubApi::opencl), 0u);
  CHECK(!both.info().offers(SubApi::vulkan));
  CHECK(both.info().offers(SubApi::opengl) && both.info().offers(SubApi::opencl));
  DeviceCapset none(host);
  none.describe(0u, 0u, 0u);
  CHECK(!none.described()); }

TEST(device_capset_describe, a_device_type_vulkan_does_not_define_is_reported_as_other)
{ MockHost host;
  host.add_gpu(GpuIdentity(1u, 2u, 7u, first, 0u, 0u, "odd"));
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), 0u);
  CHECK_EQ(capset.info().gpu().device_type(), GpuIdentity::other_gpu);
  std::uint8_t bytes[CapsetInfo::encoded_size] = {};
  CHECK_STATUS(capset.info().encode(bytes, sizeof bytes), Status::ok);
  CapsetInfo decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok); }

TEST(device_capset, describe_is_main_loop_only)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset capset(host);
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) { static_cast<DeviceCapset *>(context)->describe(0u, 1u, 0u); }, &capset,
                                 thread),
               Status::ok);
  host.join_thread(thread);
  CHECK(host.claim(HostViolation::main_loop_required));
  CHECK(host.claim(HostViolation::main_loop_required));
  CHECK(host.claim(HostViolation::main_loop_required)); }

TEST(device_capset_resolve_display, the_bit_follows_the_display_and_is_decided_once)
{ MockHost host;
  host.add_gpu(first);
  host.add_display_heads(1u);
  DeviceCapset capset(host);
  capset.describe(0u, 1u, CapsetInfo::feature_host_visible_memory);
  CHECK(!capset.display_resolved());
  CHECK(!capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout));

  capset.resolve_display(true);
  CHECK(capset.display_resolved());
  CHECK(capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout));
  CHECK(capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  capset.resolve_display(false);
  CHECK(capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout)); }

TEST(device_capset_resolve_display, a_host_with_no_gl_display_carries_no_scanout_bit)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset capset(host);
  capset.describe(0u, 1u, 0u);
  capset.resolve_display(false);
  CHECK(capset.display_resolved());
  CHECK(!capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout));
  capset.resolve_display(true);
  CHECK(!capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout)); }

TEST(device_capset_resolve_display, a_capset_nobody_described_announces_nothing)
{ MockHost host;
  DeviceCapset capset(host);
  capset.resolve_display(true);
  CHECK(capset.display_resolved());
  CHECK(!capset.described());
  CHECK(!capset.info().has_feature(CapsetInfo::feature_dmabuf_scanout)); }

TEST(device_capset_describe, names_the_gpu_without_the_host_driver_suffix)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x1002u, 0x7550u, GpuIdentity::discrete_gpu, first, 16ull << 30, 0u,
                           "AMD Radeon RX 9070 XT (RADV GFX1201)"));
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(std::strcmp(capset.info().gpu().name(), "AMD Radeon RX 9070 XT") == 0);
  CHECK_EQ(capset.info().gpu().local_memory(), 14ull << 30); }

TEST(device_capset_describe, tells_the_guest_the_capped_local_memory_so_every_budget_it_derives_is_the_cap)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x1002u, 0x7550u, GpuIdentity::discrete_gpu, first, 16ull << 30, 0u, "AMD Radeon"));
  DeviceCapset capset(host);
  capset.reserve_vram(4096u);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().gpu().local_memory(), 12ull << 30);
  CHECK_EQ(capset.info().vram_reserve_mib(), 4096u); }

namespace {

void meminfo(MockHost &host, const char *text) { host.add_file("/proc/meminfo", text, std::strlen(text)); }

}

TEST(device_capset_host_ram, the_guest_is_told_the_hosts_memory_less_its_own_ram_and_the_desktop_s_share)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x1002u, 0x7550u, GpuIdentity::discrete_gpu, first, 16ull << 30, 0u, "AMD Radeon"));
  meminfo(host, "MemTotal:       31457280 kB\nMemFree: 1 kB\n");
  host.set_guest_memory_bytes(9ull << 30);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().gpu().shared_memory(), (13ull << 30) + (1ull << 29)); }

TEST(device_capset_host_ram, a_host_with_less_available_than_the_budget_tells_the_guest_what_it_has)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x8086u, 0x46A6u, GpuIdentity::integrated_gpu, first, 12ull << 30, 0u, "Intel Iris Xe"));
  meminfo(host, "MemTotal:       16777216 kB\nMemFree: 1 kB\nMemAvailable:    9961472 kB\n");
  const char status[] = "Name:\tqemu\nVmRSS:\t 4194304 kB\nRssAnon:\t 2097152 kB\nRssFile:\t 1048576 kB\nRssShmem:\t 1048576 kB\n";
  host.add_file("/proc/self/status", status, std::strlen(status));
  host.set_guest_memory_bytes(5ull << 30);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().gpu().shared_memory(), 7ull << 30);
  CHECK_EQ(capset.info().gpu().local_memory(), 3ull << 30);
  MockHost untouched;
  untouched.add_gpu(GpuIdentity(0x8086u, 0x46A6u, GpuIdentity::integrated_gpu, first, 12ull << 30, 0u, "Intel Iris Xe"));
  meminfo(untouched, "MemTotal:       16777216 kB\nMemAvailable:    9961472 kB\n");
  untouched.set_guest_memory_bytes(5ull << 30);
  DeviceCapset whole(untouched);
  whole.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(untouched));
  CHECK_EQ(whole.info().gpu().shared_memory(), 7ull << 30);
  CHECK_EQ(whole.info().gpu().local_memory(), av::HostRamPolicy::least_video); }

TEST(device_capset_host_ram, an_explicit_reserve_replaces_the_desktop_s_auto_share)
{ MockHost host;
  host.add_gpu(first);
  meminfo(host, "MemTotal:       31457280 kB\n");
  host.set_guest_memory_bytes(9ull << 30);
  DeviceCapset capset(host);
  capset.reserve_host_ram(2048u);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().gpu().shared_memory(), 19ull << 30); }

TEST(device_capset_host_ram, a_host_whose_meminfo_cannot_be_read_or_parsed_declares_the_least_budget_and_the_least_floor)
{ MockHost without;
  without.add_gpu(first);
  without.set_guest_memory_bytes(9ull << 30);
  DeviceCapset none(without);
  none.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(without));
  CHECK_EQ(none.info().gpu().shared_memory(), HostRamPolicy::least_budget);
  CHECK_EQ(none.info().host_ram_floor(), HostRamPolicy::least_floor);
  MockHost garbled;
  garbled.add_gpu(first);
  meminfo(garbled, "nothing useful\n");
  DeviceCapset broken(garbled);
  broken.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(garbled));
  CHECK_EQ(broken.info().gpu().shared_memory(), HostRamPolicy::least_budget);
  CHECK_EQ(broken.info().host_ram_floor(), HostRamPolicy::least_floor); }

TEST(device_capset_host_ram, an_integrated_gpu_advertises_no_more_local_memory_than_the_host_ram_it_takes)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x8086u, 0x9a49u, GpuIdentity::integrated_gpu, first, 12ull << 30, 0u, "iris"));
  host.add_gpu(GpuIdentity(0x10deu, 0x2482u, GpuIdentity::discrete_gpu, second, 12ull << 30, 0u, "card"));
  meminfo(host, "MemTotal:       16777216 kB\n");
  host.set_guest_memory_bytes(8ull << 30);
  DeviceCapset integrated(host);
  integrated.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(integrated.info().gpu().shared_memory(), 4ull << 30);
  CHECK_EQ(integrated.info().gpu().local_memory(), (4ull << 30) - av::HostRamPolicy::staging_share);
  DeviceCapset discrete(host);
  discrete.describe(1u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(discrete.info().gpu().local_memory() > (4ull << 30)); }

TEST(device_capset_host_ram, a_guest_as_large_as_the_host_still_leaves_the_least_budget)
{ MockHost host;
  host.add_gpu(first);
  meminfo(host, "MemTotal:       8388608 kB\n");
  host.set_guest_memory_bytes(7ull << 30);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().gpu().shared_memory(), 1ull << 30); }

TEST(device_capset, the_guest_pat_is_announced_only_where_the_host_honours_it)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(!capset.info().has_feature(CapsetInfo::feature_guest_pat_honoured));
  MockHost honouring;
  honouring.add_gpu(first);
  honouring.honour_guest_pat();
  DeviceCapset announced(honouring);
  announced.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(honouring));
  CHECK(announced.info().has_feature(CapsetInfo::feature_guest_pat_honoured)); }

TEST(device_capset_resolve_memory, a_domain_that_shares_memory_keeps_the_feature_and_logs_nothing)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  capset.resolve_memory(true);
  CHECK(capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK_EQ(host.logged(), 0u); }

TEST(device_capset_resolve_memory, a_domain_sharing_no_memory_withdraws_the_feature_naming_the_gpu_and_guest_pat_in_one_line)
{ MockHost host;
  host.add_gpu(GpuIdentity(0x8086u, 0x3185u, GpuIdentity::integrated_gpu, first, 0u, 8ull << 30,
                           "Intel(R) UHD Graphics 600 (GLK 3)"));
  host.set_hostmem_size(0x100000u);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan),
                  decided(host) | CapsetInfo::feature_present_engine);
  capset.resolve_memory(false);
  CHECK(!capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK(capset.info().has_feature(CapsetInfo::feature_present_engine));
  CHECK_EQ(host.logged(), 1u);
  CHECK(std::strcmp(host.last_log(),
                    "virtio-gpu-av: Intel(R) UHD Graphics 600 gives the guest no host-visible memory: the "
                    "guest can map none of its memory types while the host's KVM ignores the guest's page attributes; "
                    "a host kernel whose KVM honours guest PAT lets it map the write-combined ones") == 0);
  capset.resolve_memory(false);
  CHECK_EQ(host.logged(), 1u); }

TEST(device_capset_resolve_memory, on_a_host_honouring_the_guest_pat_the_line_does_not_blame_the_page_attributes)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  host.honour_guest_pat();
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  capset.resolve_memory(false);
  CHECK(!capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK(capset.info().has_feature(CapsetInfo::feature_guest_pat_honoured));
  CHECK_EQ(host.logged(), 1u);
  CHECK(std::strcmp(host.last_log(),
                    "virtio-gpu-av: mock gpu gives the guest no host-visible memory: the executor can export none of "
                    "its memory types for the guest to map") == 0); }

TEST(device_capset_resolve_memory, without_a_window_or_a_description_there_is_nothing_to_withdraw_or_log)
{ MockHost windowless;
  windowless.add_gpu(first);
  DeviceCapset capset(windowless);
  capset.resolve_memory(false);
  CHECK(!capset.described());
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(windowless));
  capset.resolve_memory(false);
  CHECK(!capset.info().has_feature(CapsetInfo::feature_host_visible_memory));
  CHECK_EQ(windowless.logged(), 0u); }

TEST(device_capset_resolve_memory, runs_only_on_the_main_loop)
{ MockHost host;
  host.add_gpu(first);
  host.set_hostmem_size(0x100000u);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  void *thread = nullptr;
  CHECK_STATUS(host.start_thread([](void *context) { static_cast<DeviceCapset *>(context)->resolve_memory(true); },
                                 &capset, thread),
               Status::ok);
  host.join_thread(thread);
  CHECK(host.claim(HostViolation::main_loop_required));
  CHECK_EQ(host.unclaimed_violations(), 0u); }

TEST(device_capset_host_ram, the_executor_is_told_the_floor_host_memory_may_not_fall_below)
{ MockHost host;
  host.add_gpu(first);
  meminfo(host, "MemTotal:       31457280 kB\n");
  host.set_guest_memory_bytes(16ull << 30);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK_EQ(capset.info().host_ram_floor(), (2ull << 30));
  MockHost asked;
  asked.add_gpu(first);
  meminfo(asked, "MemTotal:       31457280 kB\n");
  asked.set_guest_memory_bytes(16ull << 30);
  DeviceCapset explicit_floor(asked);
  explicit_floor.reserve_host_ram(2048u);
  explicit_floor.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(asked));
  CHECK_EQ(explicit_floor.info().host_ram_floor(), 2ull << 30); }

TEST(device_capset_announce_hybrid, a_role_sets_its_own_feature_and_off_sets_none)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset capset(host);
  capset.announce_hybrid(DeviceCapset::hybrid_discrete);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  CHECK(!capset.info().has_feature(CapsetInfo::feature_hybrid_discrete));
  capset.announce_hybrid(DeviceCapset::hybrid_off);
  CHECK(!capset.info().has_feature(CapsetInfo::feature_hybrid_discrete));
  CHECK(!capset.info().has_feature(CapsetInfo::feature_hybrid_integrated));
  capset.announce_hybrid(DeviceCapset::hybrid_discrete);
  CHECK(capset.info().has_feature(CapsetInfo::feature_hybrid_discrete));
  CHECK(!capset.info().has_feature(CapsetInfo::feature_hybrid_integrated));
  std::uint8_t bytes[CapsetInfo::encoded_size] = {};
  CHECK_STATUS(capset.info().encode(bytes, sizeof bytes), Status::ok);
  CapsetInfo decoded;
  CHECK_STATUS(decoded.decode(bytes, sizeof bytes), Status::ok);
  CHECK(decoded.has_feature(CapsetInfo::feature_hybrid_discrete)); }

TEST(device_capset_announce_hybrid, the_integrated_role_sets_the_integrated_feature)
{ MockHost host;
  host.add_gpu(first);
  DeviceCapset capset(host);
  capset.describe(0u, static_cast<std::uint32_t>(SubApi::vulkan), decided(host));
  capset.announce_hybrid(DeviceCapset::hybrid_integrated);
  CHECK(capset.info().has_feature(CapsetInfo::feature_hybrid_integrated));
  CHECK(!capset.info().has_feature(CapsetInfo::feature_hybrid_discrete)); }
