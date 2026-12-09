#include "executor/sharing/driver_uuids.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::DriverUuids;

namespace {

constexpr std::uint8_t driver[DriverUuids::bytes] = {0x10u, 0x11u, 0x12u, 0x13u, 0x14u, 0x15u, 0x16u, 0x17u,
                                                     0x18u, 0x19u, 0x1Au, 0x1Bu, 0x1Cu, 0x1Du, 0x1Eu, 0x1Fu};
constexpr std::uint8_t device[DriverUuids::bytes] = {0x20u, 0x21u, 0x22u, 0x23u, 0x24u, 0x25u, 0x26u, 0x27u,
                                                     0x28u, 0x29u, 0x2Au, 0x2Bu, 0x2Cu, 0x2Du, 0x2Eu, 0x2Fu};
constexpr std::uint8_t nothing[DriverUuids::bytes] = {};

}

TEST(driver_uuids, a_driver_and_device_are_the_same_only_with_both_uuids_equal_in_every_byte)
{ const DriverUuids named(driver, device);
  CHECK(named.known());
  CHECK(named.same(DriverUuids(driver, device)));
  for (std::uint32_t byte = 0u; byte < DriverUuids::bytes; byte++) {
      std::uint8_t other_driver[DriverUuids::bytes];
      std::uint8_t other_device[DriverUuids::bytes];
      for (std::uint32_t index = 0u; index < DriverUuids::bytes; index++) {
          other_driver[index] = driver[index];
          other_device[index] = device[index];
      }
      other_driver[byte] ^= 0x80u;
      other_device[byte] ^= 0x01u;
      CHECK(!named.same(DriverUuids(other_driver, device)));
      CHECK(!named.same(DriverUuids(driver, other_device)));
      CHECK(!DriverUuids(other_driver, device).same(named));
  } }

TEST(driver_uuids, the_driver_and_the_device_are_not_interchangeable)
{ CHECK(!DriverUuids(driver, device).same(DriverUuids(device, driver))); }

TEST(driver_uuids, a_driver_that_names_no_uuid_is_unknown_and_never_the_same_as_any)
{ const DriverUuids unnamed;
  CHECK(!unnamed.known());
  CHECK(!unnamed.same(unnamed));
  CHECK(!unnamed.same(DriverUuids(driver, device)));
  CHECK(!DriverUuids(driver, device).same(unnamed));
  const DriverUuids zero_driver(nothing, device);
  const DriverUuids zero_device(driver, nothing);
  CHECK(!zero_driver.known());
  CHECK(!zero_device.known());
  CHECK(!zero_driver.same(DriverUuids(nothing, device)));
  CHECK(!DriverUuids(nullptr, device).known());
  CHECK(!DriverUuids(driver, nullptr).known()); }

TEST(driver_uuids, a_copy_names_the_same_driver_and_device)
{ DriverUuids copied;
  copied = DriverUuids(driver, device);
  CHECK(copied.known());
  CHECK(copied.same(DriverUuids(driver, device)));
  copied = DriverUuids();
  CHECK(!copied.known()); }
