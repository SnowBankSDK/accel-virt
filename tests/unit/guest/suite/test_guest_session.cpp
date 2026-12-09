#include "core/support/status.hpp"
#include "guest/kmt/pci_identity.hpp"
#include "guest/suite/client_descriptor.hpp"
#include "guest/suite/guest_session.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/guest/mock_kmt.hpp"
#include "proto/escape/vblank_count_record.hpp"

using av::ClientDescriptor;
using av::GuestSession;
using av::MockKmt;
using av::PciIdentity;
using av::Status;

namespace av {

struct GuestSessionProbe {
    static bool sound_with_device(GuestSession &session, std::uint32_t device)
    {
        session.device_ = device;
        return session.invariants_hold();
    }
    static void orphan(GuestSession &session, std::uint32_t count, std::uint32_t queue, std::uint32_t context)
    {
        session.allocation_count_ = count;
        session.queue_ = queue;
        session.context_ = context;
    }
    static void stray(GuestSession &session, std::uint32_t fence_object, std::uint64_t unheld_address)
    {
        session.fence_object_ = fence_object;
        session.addresses_[0] = unheld_address;
    }
    static void unheld_view(GuestSession &session, void *view) { session.views_[0] = view; }
    static void clear(GuestSession &session)
    {
        orphan(session, 0u, 0u, 0u);
        stray(session, 0u, 0u);
        unheld_view(session, nullptr);
        session.device_ = 0u;
    }
};

}

namespace {

constexpr std::uint32_t conflict_code = 0xC0000035u;

class Fixture {
public:
    Fixture() : adapter_(0u)
    {
        kmt_.add_adapter(PciIdentity(0x1AF4u, 0x1050u, 0x1AF4u, 0x5256u), 3200u);
        std::uint32_t count = 0u;
        static_cast<void>(kmt_.enumerate_adapters(&adapter_, 1u, count));
    }
    ~Fixture() { static_cast<void>(kmt_.close_adapter(adapter_)); }

    MockKmt      &kmt() { return kmt_; }
    std::uint32_t adapter() const { return adapter_; }

private:
    MockKmt       kmt_;
    std::uint32_t adapter_;
};

const ClientDescriptor descriptor(8192u);

std::uint64_t submittable(GuestSession &session)
{
    std::uint32_t index = 9u;
    std::uint64_t address = 0u;
    CHECK_STATUS(session.open_device(), Status::ok);
    CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
    CHECK_EQ(index, 0u);
    CHECK_STATUS(session.open_paging_queue(), Status::ok);
    CHECK_STATUS(session.map(index, descriptor.pages(), address), Status::ok);
    CHECK_STATUS(session.open_context(), Status::ok);
    CHECK(session.invariants_hold());
    return address;
}

}

TEST(guest_session, creates_every_object_submits_waits_and_destroys_them_in_reverse)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  CHECK(session.invariants_hold());
  const std::uint64_t address = submittable(session);
  CHECK(address != 0u);
  CHECK_STATUS(session.submit(address, 64u), Status::ok);
  CHECK_STATUS(session.wait(), Status::ok);
  CHECK_EQ(fixture.kmt().open_objects(), 6u);
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK(session.invariants_hold());
  CHECK_EQ(fixture.kmt().open_objects(), 1u);
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK_EQ(fixture.kmt().misuses(), 0u); }

TEST(guest_session, refuses_each_step_before_what_it_needs_exists)
{ Fixture fixture;
  GuestSession unbound(fixture.kmt(), 0u);
  CHECK_STATUS(unbound.open_device(), Status::invalid_state);
  GuestSession session(fixture.kmt(), fixture.adapter());
  std::uint32_t index = 0u;
  std::uint64_t address = 0u;
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::invalid_state);
  CHECK_STATUS(session.open_paging_queue(), Status::invalid_state);
  CHECK_STATUS(session.open_context(), Status::invalid_state);
  CHECK_STATUS(session.submit(0x1000u, 16u), Status::invalid_state);
  CHECK_STATUS(session.wait(), Status::invalid_state);
  CHECK_STATUS(session.open_device(), Status::ok);
  CHECK_STATUS(session.open_device(), Status::invalid_state);
  CHECK_STATUS(session.map(0u, 1u, address), Status::invalid_state);
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
  CHECK_STATUS(session.map(0u, 1u, address), Status::invalid_state);
  CHECK_STATUS(session.open_paging_queue(), Status::ok);
  CHECK_STATUS(session.open_paging_queue(), Status::invalid_state);
  CHECK_STATUS(session.map(1u, 1u, address), Status::invalid_state);
  CHECK_STATUS(session.map(0u, 1u, address), Status::ok);
  CHECK_STATUS(session.map(0u, 1u, address), Status::invalid_state);
  CHECK_EQ(address, 0u);
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
  CHECK_EQ(index, 1u);
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::invalid_state);
  CHECK_STATUS(session.open_context(), Status::ok);
  CHECK_STATUS(session.open_context(), Status::invalid_state);
  CHECK(session.invariants_hold());
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK_EQ(fixture.kmt().misuses(), 0u); }

TEST(guest_session, a_failure_at_every_call_keeps_nothing_it_did_not_get_and_leaks_nothing)
{ const MockKmt::Call calls[] = {
      MockKmt::Call::create_device, MockKmt::Call::create_allocation, MockKmt::Call::create_paging_queue,
      MockKmt::Call::make_resident, MockKmt::Call::wait_for_fence, MockKmt::Call::map_gpu_virtual_address,
      MockKmt::Call::create_context, MockKmt::Call::submit, MockKmt::Call::wait_for_context};
  for (MockKmt::Call call : calls) {
      Fixture fixture;
      { GuestSession session(fixture.kmt(), fixture.adapter());
        fixture.kmt().fail_at(call, 1u, 0xC0000001u);
        std::uint32_t index = 0u;
        std::uint64_t address = 0u;
        Status status = session.open_device();
        if (status == Status::ok) status = session.allocate(descriptor.bytes(), descriptor.size(), index);
        if (status == Status::ok) status = session.open_paging_queue();
        if (status == Status::ok) status = session.map(index, descriptor.pages(), address);
        if (status == Status::ok) status = session.open_context();
        if (status == Status::ok) status = session.submit(address, 64u);
        if (status == Status::ok) status = session.wait();
        CHECK_STATUS(status, Status::invalid_state);
        CHECK(session.invariants_hold()); }
      CHECK_EQ(fixture.kmt().open_objects(), 1u);
      CHECK_EQ(fixture.kmt().misuses(), 0u);
  }
  Fixture second_wait;
  { GuestSession session(second_wait.kmt(), second_wait.adapter());
    std::uint32_t index = 0u;
    std::uint64_t address = 0u;
    CHECK_STATUS(session.open_device(), Status::ok);
    CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
    CHECK_STATUS(session.open_paging_queue(), Status::ok);
    CHECK_STATUS(session.map(index, 0u, address), Status::invalid_parameter);
    second_wait.kmt().fail_at(MockKmt::Call::wait_for_fence, 2u, 0xC0000001u);
    CHECK_STATUS(session.map(index, descriptor.pages(), address), Status::invalid_state);
    CHECK_EQ(address, 0u);
    CHECK(session.invariants_hold());
    CHECK_STATUS(session.map(index, descriptor.pages(), address), Status::invalid_state);
    CHECK_STATUS(session.tear_down(), Status::ok);
    CHECK_EQ(second_wait.kmt().calls(MockKmt::Call::free_gpu_virtual_address), 1u); }
  CHECK_EQ(second_wait.kmt().open_objects(), 1u);
  CHECK_EQ(second_wait.kmt().misuses(), 0u); }

TEST(guest_session, zero_handles_answered_as_success_are_malformed_and_never_used)
{ const MockKmt::Call calls[] = {MockKmt::Call::create_device, MockKmt::Call::create_allocation,
                                 MockKmt::Call::create_paging_queue, MockKmt::Call::map_gpu_virtual_address,
                                 MockKmt::Call::create_context};
  for (MockKmt::Call call : calls) {
      Fixture fixture;
      { GuestSession session(fixture.kmt(), fixture.adapter());
        fixture.kmt().zero_next(call);
        std::uint32_t index = 0u;
        std::uint64_t address = 0u;
        Status status = session.open_device();
        if (status == Status::ok) status = session.allocate(descriptor.bytes(), descriptor.size(), index);
        if (status == Status::ok) status = session.open_paging_queue();
        if (status == Status::ok) status = session.map(index, descriptor.pages(), address);
        if (status == Status::ok) status = session.open_context();
        CHECK_STATUS(status, Status::malformed);
        CHECK(session.invariants_hold()); }
      CHECK_EQ(fixture.kmt().open_objects(), 1u);
      CHECK_EQ(fixture.kmt().misuses(), 0u);
  } }

TEST(guest_session, teardown_attempts_every_destruction_and_answers_the_first_failure)
{ const MockKmt::Call calls[] = {MockKmt::Call::destroy_context, MockKmt::Call::free_gpu_virtual_address,
                                 MockKmt::Call::destroy_paging_queue, MockKmt::Call::destroy_allocation,
                                 MockKmt::Call::destroy_device};
  for (MockKmt::Call call : calls) {
      Fixture fixture;
      GuestSession session(fixture.kmt(), fixture.adapter());
      static_cast<void>(submittable(session));
      fixture.kmt().fail_at(call, 1u, 0xC0000001u);
      CHECK_STATUS(session.tear_down(), Status::invalid_state);
      CHECK_EQ(session.teardown_code(), 0xC0000001u);
      CHECK(session.invariants_hold());
      CHECK_EQ(fixture.kmt().calls(MockKmt::Call::destroy_device), 1u);
  }
  Fixture both;
  GuestSession session(both.kmt(), both.adapter());
  static_cast<void>(submittable(session));
  both.kmt().fail_at(MockKmt::Call::destroy_context, 1u, 0xC0000017u);
  both.kmt().fail_at(MockKmt::Call::destroy_device, 1u, 0xC0000001u);
  CHECK_STATUS(session.tear_down(), Status::no_memory);
  CHECK_EQ(session.teardown_code(), 0xC0000017u);
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK_EQ(session.teardown_code(), 0u); }

TEST(guest_session_invariants, an_orphaned_object_a_stray_fence_object_or_an_unheld_mapping_is_caught)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  using av::GuestSessionProbe;
  GuestSessionProbe::orphan(session, 1u, 0u, 0u);
  CHECK(!GuestSessionProbe::sound_with_device(session, 0u));
  GuestSessionProbe::orphan(session, 0u, 5u, 0u);
  CHECK(!GuestSessionProbe::sound_with_device(session, 0u));
  GuestSessionProbe::orphan(session, 0u, 0u, 6u);
  CHECK(!GuestSessionProbe::sound_with_device(session, 0u));
  GuestSessionProbe::orphan(session, 0u, 0u, 0u);
  GuestSessionProbe::stray(session, 7u, 0u);
  CHECK(!GuestSessionProbe::sound_with_device(session, 9u));
  GuestSessionProbe::stray(session, 0u, 0x1000u);
  CHECK(!GuestSessionProbe::sound_with_device(session, 9u));
  GuestSessionProbe::stray(session, 0u, 0u);
  unsigned char byte = 0u;
  GuestSessionProbe::unheld_view(session, &byte);
  CHECK(!GuestSessionProbe::sound_with_device(session, 9u));
  GuestSessionProbe::clear(session);
  CHECK(session.invariants_hold()); }

TEST(guest_session_lock, refuses_a_slot_it_never_filled_or_a_second_view_of_the_same_one)
{ Fixture fixture;
  GuestSession  session(fixture.kmt(), fixture.adapter());
  void         *view = nullptr;
  std::uint32_t index = 0u;
  CHECK_STATUS(session.lock(0u, view), Status::invalid_state);
  CHECK_STATUS(session.unlock(0u), Status::invalid_state);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::lock), 0u);
  CHECK_STATUS(session.open_device(), Status::ok);
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
  CHECK_STATUS(session.unlock(index), Status::invalid_state);
  fixture.kmt().fail_at(MockKmt::Call::lock, 1u, 0xC0000001u);
  CHECK_STATUS(session.lock(index, view), Status::invalid_state);
  CHECK(view == nullptr);
  fixture.kmt().zero_next(MockKmt::Call::lock);
  CHECK_STATUS(session.lock(index, view), Status::malformed);
  CHECK(view == nullptr);
  CHECK_STATUS(session.lock(index, view), Status::ok);
  CHECK(view != nullptr);
  CHECK(session.invariants_hold());
  void *second = nullptr;
  CHECK_STATUS(session.lock(index, second), Status::invalid_state);
  CHECK(second == nullptr);
  fixture.kmt().fail_at(MockKmt::Call::unlock, 1u, 0xC0000001u);
  CHECK_STATUS(session.unlock(index), Status::invalid_state);
  CHECK(session.invariants_hold());
  CHECK_STATUS(session.unlock(index), Status::ok);
  CHECK_STATUS(session.unlock(index), Status::invalid_state);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::unlock), 2u);
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK_EQ(fixture.kmt().misuses(), 0u); }

TEST(guest_session_lock, the_teardown_gives_back_a_view_that_was_left_open)
{ Fixture fixture;
  GuestSession  session(fixture.kmt(), fixture.adapter());
  void         *view = nullptr;
  std::uint32_t index = 0u;
  CHECK_STATUS(session.open_device(), Status::ok);
  CHECK_STATUS(session.allocate(descriptor.bytes(), descriptor.size(), index), Status::ok);
  CHECK_STATUS(session.lock(index, view), Status::ok);
  CHECK_STATUS(session.tear_down(), Status::ok);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::unlock), 1u);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::destroy_allocation), 1u);
  CHECK(session.invariants_hold());
  CHECK_EQ(fixture.kmt().open_objects(), 1u);
  CHECK_EQ(fixture.kmt().misuses(), 0u); }

TEST(guest_session_await_vertical_blank, needs_the_device_and_names_it)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  CHECK_STATUS(session.await_vertical_blank(0u), Status::invalid_state);
  CHECK_STATUS(session.open_device(), Status::ok);
  CHECK_STATUS(session.await_vertical_blank(0u), Status::ok);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::wait_for_vertical_blank), 1u);
  CHECK_EQ(fixture.kmt().misuses(), 0u);
  CHECK_STATUS(session.tear_down(), Status::ok); }

namespace {

class Scribbler final : public av::AdapterEscapes {
public:
    std::uint32_t answer(std::uint8_t *data, std::uint32_t) override
    {
        data[0] = 0u;
        return 0u;
    }
};

}

TEST(guest_session_count_blanks, asks_the_adapter_alone_and_reads_back_what_the_driver_counted)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  av::VblankCountRecord count;
  CHECK_STATUS(session.count_blanks(count), Status::ok);
  CHECK_EQ(fixture.kmt().last_escape_size(), av::VblankCountRecord::encoded_size);
  CHECK_EQ(count.reported(), 0u);
  CHECK_STATUS(session.open_device(), Status::ok);
  const std::uint64_t period = MockKmt::ticks_per_second / 60u;
  const std::uint64_t blank = fixture.kmt().clock() / period + 1u;
  CHECK_STATUS(session.await_vertical_blank(0u), Status::ok);
  CHECK_STATUS(session.count_blanks(count), Status::ok);
  CHECK_EQ(count.reported(), blank);
  CHECK_EQ(count.reported_ns(), blank * period * 100u);
  CHECK_EQ(count.newest(), fixture.kmt().clock() / period);
  CHECK_EQ(fixture.kmt().misuses(), 0u);
  CHECK_STATUS(session.tear_down(), Status::ok); }

TEST(guest_session_count_blanks, a_page_caught_mid_write_is_read_again_after_a_pause)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  av::VblankCountRecord count;
  CHECK_STATUS(session.open_device(), Status::ok);
  const std::uint64_t period = MockKmt::ticks_per_second / 60u;
  const std::uint64_t blank = fixture.kmt().clock() / period + 1u;
  CHECK_STATUS(session.await_vertical_blank(0u), Status::ok);
  const std::uint32_t escapes = fixture.kmt().calls(MockKmt::Call::escape);
  fixture.kmt().fail_first(MockKmt::Call::escape, 3u, conflict_code);
  CHECK_STATUS(session.count_blanks(count), Status::ok);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::escape), escapes + 4u);
  CHECK_EQ(fixture.kmt().sleeps(), 3u);
  CHECK_EQ(count.reported(), blank);
  CHECK_STATUS(session.tear_down(), Status::ok); }

TEST(guest_session_count_blanks, a_page_held_mid_write_past_the_bound_is_said_as_a_conflict)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  av::VblankCountRecord count;
  fixture.kmt().fail_first(MockKmt::Call::escape, GuestSession::most_count_reads, conflict_code);
  CHECK_STATUS(session.count_blanks(count), Status::conflict);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::escape), GuestSession::most_count_reads);
  CHECK_EQ(fixture.kmt().sleeps(), GuestSession::most_count_reads - 1u);
  CHECK_EQ(count.newest(), 0u);
  CHECK_STATUS(session.count_blanks(count), Status::ok); }

TEST(guest_session_count_blanks, a_refusal_or_an_answer_that_is_no_count_is_said)
{ Fixture fixture;
  GuestSession session(fixture.kmt(), fixture.adapter());
  av::VblankCountRecord count;
  fixture.kmt().fail_at(MockKmt::Call::escape, 1u, 0xC0000001u);
  CHECK(session.count_blanks(count) != Status::ok);
  CHECK_EQ(fixture.kmt().calls(MockKmt::Call::escape), 1u);
  CHECK_EQ(fixture.kmt().sleeps(), 0u);
  Scribbler scribbler;
  fixture.kmt().answer_adapter_escapes(&scribbler);
  CHECK_STATUS(session.count_blanks(count), Status::malformed);
  CHECK_EQ(count.newest(), 0u); }
