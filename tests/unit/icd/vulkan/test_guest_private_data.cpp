#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/vulkan/guest_private_data.hpp"

#include <cstdint>

using av::MockPlatform;
using av::Status;
using av::icd::GuestPrivateData;

namespace av::icd {

struct GuestPrivateDataProbe {
    static void add(GuestPrivateData &data, const PrivateDatum &datum)
    {
        PrivateDatum *made = nullptr;
        CHECK_STATUS(data.data_.create(made, PrivateDatum{datum}), Status::ok);
    }
};

}

using av::icd::GuestPrivateDataProbe;
using av::icd::PrivateDatum;

namespace {

constexpr std::uint64_t device = 0x1000u;
constexpr std::uint64_t slot = 0x2000u;
constexpr std::uint64_t swapchain = 0x3000u;

}

TEST(guest_private_data, a_value_set_is_read_back_and_one_never_set_reads_zero)
{ MockPlatform     platform;
  GuestPrivateData data(platform);
  CHECK_EQ(data.get(device, slot, swapchain), 0u);
  CHECK_STATUS(data.set(device, slot, swapchain, 41u), Status::ok);
  CHECK_STATUS(data.set(device, slot, swapchain, 42u), Status::ok);
  CHECK_EQ(data.get(device, slot, swapchain), 42u);
  CHECK_EQ(data.live(), 1u);
  CHECK_EQ(data.get(device, slot + 1u, swapchain), 0u);
  CHECK_EQ(data.get(device, slot, swapchain + 1u), 0u);
  CHECK_EQ(data.get(device + 1u, slot, swapchain), 0u);
  CHECK(data.invariants_hold()); }

TEST(guest_private_data, refuses_a_null_device_slot_or_object_and_answers_no_memory)
{ MockPlatform     platform;
  GuestPrivateData data(platform);
  CHECK_STATUS(data.set(0u, slot, swapchain, 1u), Status::invalid_parameter);
  CHECK_STATUS(data.set(device, 0u, swapchain, 1u), Status::invalid_parameter);
  CHECK_STATUS(data.set(device, slot, 0u, 1u), Status::invalid_parameter);
  platform.fail_allocation_at(1u);
  CHECK(data.set(device, slot, swapchain, 1u) != Status::ok);
  CHECK_EQ(data.live(), 0u);
  CHECK(data.invariants_hold()); }

TEST(guest_private_data, a_slot_an_object_or_a_device_takes_its_values_with_it)
{ MockPlatform     platform;
  GuestPrivateData data(platform);
  CHECK_STATUS(data.set(device, slot, swapchain, 1u), Status::ok);
  CHECK_STATUS(data.set(device, slot + 1u, swapchain, 2u), Status::ok);
  CHECK_STATUS(data.set(device, slot, swapchain + 1u, 3u), Status::ok);
  CHECK_STATUS(data.set(device + 1u, slot, swapchain, 4u), Status::ok);
  data.forget_slot(device, slot + 1u);
  CHECK_EQ(data.get(device, slot + 1u, swapchain), 0u);
  CHECK_EQ(data.live(), 3u);
  data.forget_object(device, swapchain);
  CHECK_EQ(data.get(device, slot, swapchain), 0u);
  CHECK_EQ(data.get(device, slot, swapchain + 1u), 3u);
  CHECK_EQ(data.get(device + 1u, slot, swapchain), 4u);
  data.forget_device(device);
  CHECK_EQ(data.live(), 1u);
  CHECK_EQ(data.get(device + 1u, slot, swapchain), 4u);
  CHECK(data.invariants_hold()); }

TEST(guest_private_data, invariants_refuse_a_value_held_twice_or_under_no_object)
{ MockPlatform     platform;
  GuestPrivateData data(platform);
  CHECK_STATUS(data.set(device, slot, swapchain, 1u), Status::ok);
  GuestPrivateDataProbe::add(data, PrivateDatum{device, slot, swapchain, 2u});
  CHECK(!data.invariants_hold());
  data.forget_device(device);
  CHECK(data.invariants_hold());
  GuestPrivateDataProbe::add(data, PrivateDatum{device, slot, 0u, 2u});
  CHECK(!data.invariants_hold()); }
