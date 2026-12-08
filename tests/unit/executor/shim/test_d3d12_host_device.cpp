#include "executor/shim/d3d12_host_device.hpp"
#include "executor/shim/d3d12_newer_interfaces.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/executor/fake_command_list.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

namespace {

constexpr std::uint64_t table_address = 0x10000u;

}

TEST(d3d12_host_device, an_indirect_table_is_set_on_a_list_that_runs_its_own_commands)
{
    av::ExecutorLogRig     rig;
    av::D3d12HostDevice    host(rig.log.sessions());
    av::FakeCommandList    direct;
    av::FakeCommandList    compute;
    compute.type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
    CHECK(host.set_indirect_va_table(&direct, table_address));
    CHECK(host.set_indirect_va_table(&direct, 0u));
    CHECK(host.set_indirect_va_table(&compute, table_address));
}

TEST(d3d12_host_device, a_bundle_or_no_list_never_carries_an_indirect_table)
{
    av::ExecutorLogRig  rig;
    av::D3d12HostDevice host(rig.log.sessions());
    av::FakeCommandList bundle;
    bundle.type = D3D12_COMMAND_LIST_TYPE_BUNDLE;
    CHECK(!host.set_indirect_va_table(&bundle, table_address));
    CHECK(!host.set_indirect_va_table(&bundle, 0u));
    CHECK(!host.set_indirect_va_table(nullptr, table_address));
}
