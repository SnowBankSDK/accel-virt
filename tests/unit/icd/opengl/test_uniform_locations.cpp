#include "core/support/status.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"
#include "icd/opengl/uniform_locations.hpp"

#include <cstdint>
#include <cstring>

using av::MockPlatform;
using av::Status;
using av::glicd::UniformLocations;

namespace av::glicd {

struct UniformLocationsProbe {
    static void plant(UniformLocations &locations, std::uint64_t key, std::uint32_t program, const char *name,
                      std::int32_t location)
    {
        UniformLocations::Entry entry = {program, location, static_cast<std::uint32_t>(std::strlen(name)), {}};
        std::memcpy(entry.name_, name, entry.length_);
        std::uint32_t slot = 0u;
        static_cast<void>(locations.entries_.insert(key, entry, slot));
    }
    static std::uint64_t key_of(const UniformLocations &locations, std::uint32_t program, const char *name)
    {
        return locations.key_of(program, name, static_cast<std::uint32_t>(std::strlen(name)));
    }
};

}

using av::glicd::UniformLocationsProbe;

TEST(uniform_locations, a_location_remembered_is_found_by_its_program_and_exact_name_only)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  std::int32_t     location = -7;
  CHECK(!locations.find(5u, "transform", location));
  CHECK_STATUS(locations.remember(5u, "transform", 4), Status::ok);
  CHECK(locations.invariants_hold());
  CHECK(locations.find(5u, "transform", location));
  CHECK_EQ(location, 4);
  location = -7;
  CHECK(!locations.find(6u, "transform", location));
  CHECK(!locations.find(5u, "transfor", location));
  CHECK(!locations.find(5u, "transforms", location));
  CHECK(!locations.find(5u, nullptr, location));
  CHECK_EQ(location, -7);
  CHECK_STATUS(locations.remember(5u, "transform", 9), Status::ok);
  CHECK(locations.find(5u, "transform", location));
  CHECK_EQ(location, 9);
  CHECK_EQ(locations.held(), 1u);
  CHECK(locations.invariants_hold()); }

TEST(uniform_locations, an_absent_uniform_a_nameless_one_and_a_name_too_long_to_keep_are_not_kept)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  char             longest[UniformLocations::longest_name + 2u] = {};
  std::memset(longest, 'u', UniformLocations::longest_name);
  CHECK_STATUS(locations.remember(5u, "missing", -1), Status::ok);
  CHECK_STATUS(locations.remember(5u, nullptr, 3), Status::ok);
  CHECK_EQ(locations.held(), 0u);
  CHECK_STATUS(locations.remember(5u, longest, 3), Status::ok);
  CHECK_EQ(locations.held(), 1u);
  longest[UniformLocations::longest_name] = 'u';
  CHECK_STATUS(locations.remember(5u, longest, 3), Status::ok);
  CHECK_EQ(locations.held(), 1u);
  std::int32_t location = -7;
  CHECK(!locations.find(5u, longest, location));
  longest[UniformLocations::longest_name] = '\0';
  CHECK(locations.find(5u, longest, location));
  CHECK_EQ(location, 3);
  CHECK(locations.invariants_hold()); }

TEST(uniform_locations, forgetting_a_program_drops_its_locations_and_no_others)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  CHECK_STATUS(locations.remember(5u, "a", 1), Status::ok);
  CHECK_STATUS(locations.remember(5u, "b", 2), Status::ok);
  CHECK_STATUS(locations.remember(6u, "a", 3), Status::ok);
  locations.forget(5u);
  CHECK(locations.invariants_hold());
  std::int32_t location = -7;
  CHECK(!locations.find(5u, "a", location));
  CHECK(!locations.find(5u, "b", location));
  CHECK(locations.find(6u, "a", location));
  CHECK_EQ(location, 3);
  CHECK_EQ(locations.held(), 1u); }

TEST(uniform_locations, a_distrusted_cache_answers_and_keeps_nothing)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  CHECK_STATUS(locations.remember(5u, "a", 1), Status::ok);
  CHECK(locations.trusted());
  locations.distrust();
  CHECK(!locations.trusted());
  std::int32_t location = -7;
  CHECK(!locations.find(5u, "a", location));
  CHECK_STATUS(locations.remember(5u, "b", 2), Status::ok);
  CHECK_EQ(locations.held(), 1u);
  CHECK_EQ(location, -7); }

TEST(uniform_locations, a_name_whose_key_another_name_holds_is_asked_again_and_then_takes_the_key)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  UniformLocationsProbe::plant(locations, UniformLocationsProbe::key_of(locations, 5u, "wanted"), 5u, "other", 1);
  std::int32_t location = -7;
  CHECK(!locations.find(5u, "wanted", location));
  CHECK_EQ(location, -7);
  CHECK(!locations.invariants_hold());
  CHECK_STATUS(locations.remember(5u, "wanted", 2), Status::ok);
  CHECK(locations.find(5u, "wanted", location));
  CHECK_EQ(location, 2);
  CHECK_EQ(locations.held(), 1u);
  CHECK(locations.invariants_hold()); }

TEST(uniform_locations, a_full_cache_keeps_no_more_and_no_memory_is_the_tables_error)
{ MockPlatform     platform;
  UniformLocations locations(platform);
  char             name[16] = {};
  for (std::uint32_t index = 0u; index < UniformLocations::most_held; index++) {
      __builtin_snprintf(name, sizeof name, "u%u", index);
      CHECK_STATUS(locations.remember(1u, name, static_cast<std::int32_t>(index)), Status::ok);
  }
  CHECK_EQ(locations.held(), UniformLocations::most_held);
  CHECK_STATUS(locations.remember(1u, "one_more", 1), Status::ok);
  CHECK_EQ(locations.held(), UniformLocations::most_held);
  std::int32_t location = -7;
  CHECK(!locations.find(1u, "one_more", location));
  CHECK(locations.invariants_hold());
  UniformLocations starved(platform);
  platform.fail_allocation_at(1u);
  CHECK(locations.held() != 0u);
  CHECK(starved.remember(1u, "a", 1) != Status::ok);
  CHECK_EQ(starved.held(), 0u); }
