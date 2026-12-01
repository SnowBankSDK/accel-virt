#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <sys/mman.h>

namespace {

// Inside the x86-64 address sanitizer's shadow gap, where libcuda places its fixed mappings.
constexpr std::uintptr_t inside_the_shadow_gap = 0x10000000000ull;
constexpr std::size_t    page_bytes = 4096u;

}

TEST(shadow_gap, a_unit_test_can_map_the_fixed_low_addresses_the_nvidia_driver_maps_for_optical_flow)
{
    void *const wanted = reinterpret_cast<void *>(inside_the_shadow_gap);
    void *const mapped = mmap(wanted, page_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                              -1, 0);
    CHECK(mapped == wanted);
    if (mapped != MAP_FAILED) CHECK_EQ(munmap(mapped, page_bytes), 0);
}
