#include "executor/d3d/d3d12_list_type.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::D3d12ListType;
using Work = av::D3d12ListType::Work;

namespace {

constexpr std::uint32_t direct = 0u, bundle = 1u, compute = 2u, copy = 3u, video_decode = 4u;

}

TEST(d3d12_list_type_admits, a_direct_list_takes_every_kind_of_work_and_is_the_only_one_that_runs_bundles)
{ const D3d12ListType list(direct);
  CHECK(list.admits(Work::transfer));
  CHECK(list.admits(Work::compute));
  CHECK(list.admits(Work::graphics));
  CHECK(list.admits(Work::bundles));
  CHECK(!D3d12ListType(bundle).admits(Work::bundles));
  CHECK(!D3d12ListType(compute).admits(Work::bundles));
  CHECK(!D3d12ListType(copy).admits(Work::bundles)); }

TEST(d3d12_list_type_admits, a_bundle_takes_the_work_of_the_direct_list_it_is_played_on)
{ const D3d12ListType list(bundle);
  CHECK(list.admits(Work::transfer));
  CHECK(list.admits(Work::compute));
  CHECK(list.admits(Work::graphics)); }

TEST(d3d12_list_type_admits, a_compute_list_takes_transfers_and_compute_work_and_no_graphics_work)
{ const D3d12ListType list(compute);
  CHECK(list.admits(Work::transfer));
  CHECK(list.admits(Work::compute));
  CHECK(!list.admits(Work::graphics)); }

TEST(d3d12_list_type_admits, a_copy_list_takes_transfers_alone)
{ const D3d12ListType list(copy);
  CHECK(list.admits(Work::transfer));
  CHECK(!list.admits(Work::compute));
  CHECK(!list.admits(Work::graphics)); }

TEST(d3d12_list_type_admits, a_type_the_executor_never_makes_a_list_of_takes_nothing)
{ const std::uint32_t unknown[] = {video_decode, 0xFFFFFFFFu};
  for (const std::uint32_t type : unknown) {
      const D3d12ListType list(type);
      CHECK(!list.admits(Work::transfer));
      CHECK(!list.admits(Work::compute));
      CHECK(!list.admits(Work::graphics));
      CHECK(!list.admits(Work::bundles));
  } }
