#include "executor/d3d/d3d12_root_bindings.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>

using av::D3d12RootBindings;
using av::D3d12RootLayout;
using av::d3d12proto::RootParameter;

namespace {

constexpr std::uint32_t constants = 1u;
constexpr std::uint32_t graphics = 0u, compute = 1u;

D3d12RootLayout constants_of(std::uint32_t values)
{
    RootParameter parameter = {};
    parameter.type = constants;
    parameter.values = values;
    return D3d12RootLayout(&parameter, 1u, 1u);
}

}

TEST(d3d12_root_bindings, each_list_keeps_its_own_graphics_and_compute_layout)
{ av::MockPlatform platform;
  D3d12RootBindings roots(platform);
  CHECK(roots.bound(1u, graphics) == nullptr);
  CHECK_STATUS(roots.bind(1u, graphics, constants_of(4u)), av::Status::ok);
  CHECK(roots.invariants_hold());
  CHECK(roots.bound(1u, compute) == nullptr);
  CHECK(roots.bound(2u, graphics) == nullptr);
  CHECK(roots.bound(1u, graphics)->has_constants(0u, 0u, 4u));
  CHECK_STATUS(roots.bind(1u, 7u, constants_of(2u)), av::Status::ok);
  CHECK(roots.invariants_hold());
  CHECK(roots.bound(1u, compute)->has_constants(0u, 0u, 2u));
  CHECK(!roots.bound(1u, compute)->has_constants(0u, 0u, 4u));
  CHECK(roots.bound(1u, graphics)->has_constants(0u, 0u, 4u));
  CHECK_STATUS(roots.bind(1u, graphics, constants_of(1u)), av::Status::ok);
  CHECK(!roots.bound(1u, graphics)->has_constants(0u, 0u, 2u));
  CHECK_EQ(roots.lists(), 1u); }

TEST(d3d12_root_bindings, a_bundle_passes_on_only_the_layouts_it_bound)
{ av::MockPlatform platform;
  D3d12RootBindings roots(platform);
  CHECK_STATUS(roots.bind(1u, graphics, constants_of(8u)), av::Status::ok);
  CHECK_STATUS(roots.bind(2u, compute, constants_of(1u)), av::Status::ok);
  CHECK_STATUS(roots.inherit(1u, 2u), av::Status::ok);
  CHECK(roots.invariants_hold());
  CHECK(roots.bound(1u, graphics)->has_constants(0u, 0u, 8u));
  CHECK(roots.bound(1u, compute)->has_constants(0u, 0u, 1u));
  CHECK(!roots.bound(1u, compute)->has_constants(0u, 0u, 2u));
  CHECK_STATUS(roots.inherit(1u, 9u), av::Status::ok);
  CHECK(roots.bound(1u, graphics)->has_constants(0u, 0u, 8u));
  CHECK_STATUS(roots.inherit(3u, 2u), av::Status::ok);
  CHECK(roots.bound(3u, graphics) == nullptr);
  CHECK(roots.bound(3u, compute)->has_constants(0u, 0u, 1u));
  CHECK_EQ(roots.lists(), 3u); }

TEST(d3d12_root_bindings, a_forgotten_or_cleared_list_has_no_layout)
{ av::MockPlatform platform;
  D3d12RootBindings roots(platform);
  CHECK_STATUS(roots.bind(1u, graphics, constants_of(4u)), av::Status::ok);
  CHECK_STATUS(roots.bind(2u, compute, constants_of(4u)), av::Status::ok);
  roots.forget(1u);
  CHECK(roots.invariants_hold());
  CHECK(roots.bound(1u, graphics) == nullptr);
  CHECK(roots.bound(2u, compute) != nullptr);
  roots.forget(1u);
  roots.clear();
  CHECK(roots.bound(2u, compute) == nullptr);
  CHECK_EQ(roots.lists(), 0u);
  CHECK(roots.invariants_hold()); }

TEST(d3d12_root_bindings, a_list_that_cannot_be_kept_is_refused)
{ av::MockPlatform platform;
  D3d12RootBindings roots(platform);
  platform.fail_allocation_at(1u);
  CHECK_STATUS(roots.bind(1u, graphics, constants_of(4u)), av::Status::no_memory);
  CHECK(roots.bound(1u, graphics) == nullptr);
  CHECK_STATUS(roots.bind(100u, graphics, constants_of(4u)), av::Status::ok);
  std::uint32_t refused_at = 0u;
  for (std::uint32_t list = 1u; list < 64u && refused_at == 0u; list++) {
      platform.fail_allocation_at(1u);
      if (roots.inherit(list, 100u) != av::Status::ok) refused_at = list;
  }
  CHECK(refused_at != 0u);
  CHECK(roots.bound(refused_at, graphics) == nullptr);
  CHECK(roots.invariants_hold()); }
