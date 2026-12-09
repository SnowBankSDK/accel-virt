#include "device/abi/av_executor.h"
#include "executor/owned_fd.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

using av::DriverUuids;
using av::OwnedFd;
using av::SharedPayload;

namespace {

constexpr std::uint8_t driver[DriverUuids::bytes] = {0x4Eu, 0x56u};
constexpr std::uint8_t device[DriverUuids::bytes] = {0x30u, 0x37u};
constexpr std::uint8_t second_gpu[DriverUuids::bytes] = {0x30u, 0x38u};
constexpr std::uint8_t mesa[DriverUuids::bytes] = {0x4Du, 0x45u};

int made_file(std::uint64_t bytes)
{ const int fd = ::memfd_create("payload", MFD_CLOEXEC);
  CHECK(fd >= 0);
  CHECK_EQ(::ftruncate(fd, static_cast<off_t>(bytes)), 0);
  return fd; }

bool open_descriptor(int fd) { return fd >= 0 && ::fcntl(fd, F_GETFD) != -1; }

}

TEST(shared_payload, holds_nothing_until_it_keeps_a_descriptor)
{ const SharedPayload payload;
  CHECK(!payload.held());
  CHECK_EQ(payload.handle_kind(), 0u);
  CHECK_EQ(payload.extent(), 0u);
  CHECK_EQ(payload.dma_buf(), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1); }

TEST(shared_payload, an_opaque_payload_is_handed_only_to_its_exporting_driver_and_device)
{ const int     made = made_file(4096u);
  OwnedFd       descriptor(made);
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_OPAQUE_FD, descriptor, DriverUuids(driver, device));
  CHECK(!descriptor.held());
  CHECK(payload.held());
  CHECK_EQ(payload.handle_kind(), AV_SHARED_HANDLE_OPAQUE_FD);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), made);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, second_gpu)), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids(mesa, device)), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids()), -1);
  CHECK_EQ(payload.dma_buf(), -1); }

TEST(shared_payload, an_opaque_payload_of_an_unnamed_exporter_is_handed_to_no_one)
{ OwnedFd       descriptor(made_file(4096u));
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_OPAQUE_FD, descriptor, DriverUuids());
  CHECK(payload.held());
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids()), -1); }

TEST(shared_payload, a_dma_buf_is_any_importers_and_never_an_opaque_payload)
{ const int     made = made_file(4096u);
  OwnedFd       descriptor(made);
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_DMA_BUF, descriptor, DriverUuids(driver, device));
  CHECK_EQ(payload.dma_buf(), made);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1); }

TEST(shared_payload, a_handle_kind_it_does_not_know_is_handed_to_no_one)
{ OwnedFd       descriptor(made_file(4096u));
  SharedPayload payload;
  payload.keep(7u, descriptor, DriverUuids(driver, device));
  CHECK(payload.held());
  CHECK_EQ(payload.dma_buf(), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1); }

TEST(shared_payload, measures_the_memory_its_descriptor_exports_when_kept)
{ OwnedFd       sized(made_file(8192u));
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_DMA_BUF, sized, DriverUuids());
  CHECK_EQ(payload.extent(), 8192u);
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe(ends), 0);
  ::close(ends[1]);
  OwnedFd piped(ends[0]);
  payload.keep(AV_SHARED_HANDLE_DMA_BUF, piped, DriverUuids());
  CHECK_EQ(payload.extent(), 0u); }

TEST(shared_payload, keeping_again_closes_the_descriptor_before_and_takes_the_new_exporter)
{ const int     first = made_file(4096u);
  const int     second = made_file(4096u);
  OwnedFd       one(first);
  OwnedFd       two(second);
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_OPAQUE_FD, one, DriverUuids(driver, device));
  payload.keep(AV_SHARED_HANDLE_OPAQUE_FD, two, DriverUuids(driver, second_gpu));
  CHECK(!open_descriptor(first));
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, second_gpu)), second); }

TEST(shared_payload, an_adopted_payload_keeps_its_descriptor_kind_extent_and_exporter_and_leaves_the_source_empty)
{ const int     made = made_file(12288u);
  OwnedFd       descriptor(made);
  SharedPayload exported;
  exported.keep(AV_SHARED_HANDLE_OPAQUE_FD, descriptor, DriverUuids(driver, device));
  SharedPayload kept;
  kept.adopt(exported);
  CHECK(!exported.held());
  CHECK_EQ(exported.handle_kind(), 0u);
  CHECK_EQ(exported.extent(), 0u);
  CHECK_EQ(exported.opaque_for(DriverUuids(driver, device)), -1);
  CHECK_EQ(kept.handle_kind(), AV_SHARED_HANDLE_OPAQUE_FD);
  CHECK_EQ(kept.extent(), 12288u);
  CHECK_EQ(kept.opaque_for(DriverUuids(driver, device)), made);
  CHECK(open_descriptor(made)); }

TEST(shared_payload, a_dropped_payload_closes_its_descriptor_and_forgets_its_exporter)
{ const int     made = made_file(4096u);
  OwnedFd       descriptor(made);
  SharedPayload payload;
  payload.keep(AV_SHARED_HANDLE_OPAQUE_FD, descriptor, DriverUuids(driver, device));
  payload.drop();
  CHECK(!payload.held());
  CHECK(!open_descriptor(made));
  CHECK_EQ(payload.handle_kind(), 0u);
  CHECK_EQ(payload.extent(), 0u);
  CHECK_EQ(payload.opaque_for(DriverUuids(driver, device)), -1);
  payload.drop();
  CHECK(!payload.held()); }
