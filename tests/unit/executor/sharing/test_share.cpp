#include "device/abi/av_executor.h"
#include "executor/owned_fd.hpp"
#include "executor/sharing/driver_uuids.hpp"
#include "executor/sharing/share.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/sharing/share_holder.hpp"
#include "executor/sharing/shared_image_shape.hpp"
#include "harness/executor/mock_session_backend.hpp"
#include "harness/framework/test_registry.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

using av::MockSessionBackend;
using av::OwnedFd;
using av::Share;
using av::ShareHolder;
using av::ShareOrigin;
using av::SharedImageShape;

namespace {

void keep(Share &share, std::uint32_t handle_kind, OwnedFd &descriptor, const av::DriverUuids &exporter = {})
{ av::SharedPayload payload;
  payload.keep(handle_kind, descriptor, exporter);
  share.keep_payload(payload);
  CHECK(!payload.held()); }

}

TEST(share, names_its_object)
{ const Share share(3u, 0x2Au, 7u, 4096u, ShareOrigin::d3d12);
  CHECK_EQ(share.domain(), 3u);
  CHECK_EQ(share.id(), 0x2Au);
  CHECK_EQ(share.kind(), 7u);
  CHECK_EQ(share.size(), 4096u);
  CHECK(share.origin() == ShareOrigin::d3d12);
  CHECK(!share.exported());
  CHECK_EQ(share.payload().handle_kind(), 0u);
  CHECK(share.holders() == nullptr);
  CHECK(share.publisher() == nullptr);
  CHECK(!share.shape().described());
  CHECK(share.direct3d().resource() == nullptr); }

TEST(share, accepts_only_its_own_kind_and_size)
{ const Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  CHECK(share.accepts(7u, 4096u));
  CHECK(!share.accepts(8u, 4096u));
  CHECK(!share.accepts(7u, 8192u));
  CHECK(!share.accepts(7u, 4095u)); }

TEST(share, a_direct3d_share_is_described_once_it_is_published_by_handle)
{ Share share(1u, 1u, 0u, 0u, ShareOrigin::d3d11);
  CHECK(!share.accepts(7u, 4096u));
  share.describe(7u, 4096u);
  CHECK(share.accepts(7u, 4096u)); }

TEST(share, the_guest_holds_it_until_its_driver_lets_go)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  CHECK(share.guest_holds());
  CHECK(!share.unheld());
  share.let_go_by_guest();
  CHECK(!share.guest_holds());
  CHECK(share.unheld()); }

TEST(share, a_pinned_share_is_held)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  share.let_go_by_guest();
  share.pin();
  share.pin();
  CHECK(!share.unheld());
  share.unpin();
  CHECK(!share.unheld());
  share.unpin();
  CHECK(share.unheld());
  share.unpin();
  CHECK(share.unheld()); }

TEST(share, holders_come_and_go_in_any_order)
{ MockSessionBackend a, b, c, stranger;
  ShareHolder first(a, 0u, 1u, 0u);
  ShareHolder second(b, 0u, 2u, 0u);
  ShareHolder third(c, 0u, 3u, 0u);
  Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  share.let_go_by_guest();
  share.hold(first);
  share.hold(second);
  share.hold(third);
  CHECK(!share.unheld());
  CHECK(share.holder_of(a) == &first);
  CHECK(share.holder_of(b) == &second);
  CHECK(share.holder_of(c) == &third);
  CHECK(share.holder_of(stranger) == nullptr);
  share.unhold(second);
  CHECK(share.holder_of(b) == nullptr);
  CHECK(share.holder_of(a) == &first);
  CHECK(share.holder_of(c) == &third);
  CHECK(second.next() == nullptr);
  share.unhold(second);
  share.unhold(third);
  CHECK(share.holders() == &first);
  share.unhold(first);
  CHECK(share.holders() == nullptr);
  CHECK(share.unheld()); }

TEST(share, one_session_holds_it_once_for_each_thing_it_is_made_into)
{ MockSessionBackend session, other;
  ShareHolder       plain(session, 0u, 0x9001u, 0xD1u);
  ShareHolder       device(session, 0x7001u, 0x7001u, 0xD2u);
  ShareHolder       semaphore(session, 0x7002u, 0x7002u, 0xD3u);
  Share             share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  share.hold(plain);
  share.hold(device);
  share.hold(semaphore);
  CHECK(share.holder_into(session, 0u) == &plain);
  CHECK(share.holder_into(session, 0x7001u) == &device);
  CHECK(share.holder_into(session, 0x7002u) == &semaphore);
  CHECK(share.holder_into(session, 0x7003u) == nullptr);
  CHECK(share.holder_into(other, 0u) == nullptr);
  CHECK(share.holder_answered(session, 0x9001u) == &plain);
  CHECK(share.holder_answered(session, 0x7002u) == &semaphore);
  CHECK(share.holder_answered(session, 0x9002u) == nullptr);
  CHECK(share.holder_answered(other, 0x9001u) == nullptr);
  share.unhold(device);
  CHECK(share.holder_into(session, 0x7001u) == nullptr);
  CHECK(share.holder_answered(session, 0x7001u) == nullptr);
  CHECK(share.holder_into(session, 0x7002u) == &semaphore);
  share.unhold(plain);
  share.unhold(semaphore);
  CHECK(share.holders() == nullptr); }

TEST(share, keeps_one_descriptor_it_owns_until_it_is_dropped)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  const int made = ::memfd_create("share", MFD_CLOEXEC);
  CHECK(made >= 0);
  OwnedFd descriptor(made);
  keep(share, AV_SHARED_HANDLE_DMA_BUF, descriptor);
  CHECK(!descriptor.held());
  CHECK(share.exported());
  CHECK_EQ(share.payload().dma_buf(), made);
  CHECK_EQ(share.payload().handle_kind(), AV_SHARED_HANDLE_DMA_BUF);
  CHECK(::fcntl(made, F_GETFD) != -1);
  share.drop_payload();
  CHECK(!share.exported());
  CHECK_EQ(share.payload().dma_buf(), -1);
  CHECK_EQ(::fcntl(made, F_GETFD), -1);
  share.drop_payload();
  CHECK(!share.exported()); }

TEST(share, a_descriptor_kept_again_closes_the_one_before)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  const int first = ::memfd_create("share", MFD_CLOEXEC);
  const int second = ::memfd_create("share", MFD_CLOEXEC);
  OwnedFd   one(first);
  OwnedFd   two(second);
  keep(share, AV_SHARED_HANDLE_OPAQUE_FD, one);
  keep(share, AV_SHARED_HANDLE_DMA_BUF, two);
  CHECK_EQ(share.payload().dma_buf(), second);
  CHECK_EQ(share.payload().handle_kind(), AV_SHARED_HANDLE_DMA_BUF);
  CHECK_EQ(::fcntl(first, F_GETFD), -1); }

TEST(share, hands_its_opaque_payload_only_to_an_importer_of_the_exporting_driver_and_device)
{ constexpr std::uint8_t driver[av::DriverUuids::bytes] = {0xD1u, 1u, 2u, 3u};
  constexpr std::uint8_t device[av::DriverUuids::bytes] = {0xDEu, 4u, 5u, 6u};
  constexpr std::uint8_t elsewhere[av::DriverUuids::bytes] = {0xEEu, 7u};
  const av::DriverUuids exporter(driver, device);
  Share     share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  const int made = ::memfd_create("share", MFD_CLOEXEC);
  OwnedFd   descriptor(made);
  keep(share, AV_SHARED_HANDLE_OPAQUE_FD, descriptor, exporter);
  CHECK_EQ(share.payload().opaque_for(av::DriverUuids(driver, device)), made);
  CHECK_EQ(share.payload().opaque_for(av::DriverUuids(driver, elsewhere)), -1);
  CHECK_EQ(share.payload().opaque_for(av::DriverUuids(elsewhere, device)), -1);
  CHECK_EQ(share.payload().opaque_for(av::DriverUuids()), -1);
  CHECK_EQ(share.payload().dma_buf(), -1); }

TEST(share, remembers_the_image_the_publisher_described)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  CHECK(!share.shape().described());
  share.describe_image(SharedImageShape(64u, 32u, 87u, 256u));
  CHECK(share.shape().described());
  CHECK_EQ(share.shape().width(), 64u);
  CHECK_EQ(share.shape().height(), 32u);
  CHECK_EQ(share.shape().pitch(), 256u); }

TEST(share, remembers_its_publisher_without_being_held_by_it)
{ MockSessionBackend session;
  Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  CHECK(share.publisher() == nullptr);
  share.publish_by(&session);
  CHECK(share.publisher() == &session);
  share.let_go_by_guest();
  CHECK(share.unheld());
  share.publish_by(nullptr);
  CHECK(share.publisher() == nullptr); }

TEST(share, is_indexed_until_a_reset_unindexes_it)
{ Share share(1u, 1u, 7u, 4096u, ShareOrigin::object);
  CHECK(share.indexed());
  share.unindex();
  CHECK(!share.indexed()); }

TEST(share, an_importer_is_handed_no_more_than_the_memory_its_descriptor_exports)
{ Share lying(1u, 1u, 7u, 256u << 20, ShareOrigin::object);
  CHECK_EQ(lying.importable(), 256u << 20);
  const int small = ::memfd_create("share", MFD_CLOEXEC);
  CHECK(small >= 0);
  CHECK_EQ(::ftruncate(small, 4096), 0);
  OwnedFd four_kib(small);
  keep(lying, AV_SHARED_HANDLE_DMA_BUF, four_kib);
  CHECK_EQ(lying.importable(), 4096u);
  CHECK_EQ(lying.size(), 256u << 20);
  CHECK(lying.accepts(7u, 256u << 20));
  lying.drop_payload();
  CHECK_EQ(lying.importable(), 256u << 20);

  Share honest(1u, 2u, 7u, 1000u, ShareOrigin::object);
  const int page = ::memfd_create("share", MFD_CLOEXEC);
  CHECK_EQ(::ftruncate(page, 4096), 0);
  OwnedFd padded(page);
  keep(honest, AV_SHARED_HANDLE_DMA_BUF, padded);
  CHECK_EQ(honest.importable(), 1000u);

  Share unmeasured(1u, 3u, 7u, 8192u, ShareOrigin::object);
  int ends[2] = {-1, -1};
  CHECK_EQ(::pipe(ends), 0);
  ::close(ends[1]);
  OwnedFd piped(ends[0]);
  keep(unmeasured, AV_SHARED_HANDLE_DMA_BUF, piped);
  CHECK_EQ(unmeasured.importable(), 8192u); }
