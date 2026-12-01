#include "executor/host_gpu_pin.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::HostGpuPin;

namespace {

constexpr std::uint8_t intel[16] = {0x86, 0x80, 0xa6, 0x46, 0x0c, 0, 0, 0, 0, 0x02, 0, 0, 0, 0, 0, 0};
constexpr std::uint8_t nvidia[16] = {0x7b, 0x7a, 0xd2, 0xc5, 0x42, 0x19, 0x8c, 0x80,
                                     0xc4, 0xfd, 0xa6, 0x4b, 0x87, 0x75, 0xae, 0xdb};

}

TEST(host_gpu_pin, no_pin_admits_every_gpu)
{ const char *const unpinned[] = {nullptr, ""};
  for (const char *text : unpinned) {
      const HostGpuPin pin(text);
      CHECK(pin.admits(intel));
      CHECK(pin.admits(nvidia));
  } }

TEST(host_gpu_pin, a_pin_admits_only_the_gpu_it_names)
{ const char *const named[] = {"7b7ad2c542198c80c4fda64b8775aedb", "7b7ad2c5-4219-8c80-c4fd-a64b8775aedb"};
  for (const char *text : named) {
      const HostGpuPin pin(text);
      CHECK(pin.admits(nvidia));
      CHECK(!pin.admits(intel));
      CHECK(!pin.admits(nullptr));
  } }

TEST(host_gpu_pin, a_pin_that_names_no_gpu_admits_none_rather_than_every_one)
{ const char *const unnamed[] = {"nvidia", "7b7ad2c542198c80c4fda64b8775aed", "auto"};
  for (const char *text : unnamed) {
      const HostGpuPin pin(text);
      CHECK(!pin.admits(nvidia));
      CHECK(!pin.admits(intel));
  } }
