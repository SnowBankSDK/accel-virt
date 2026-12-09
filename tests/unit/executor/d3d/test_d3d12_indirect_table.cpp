#include "executor/d3d/d3d12_address_map.hpp"
#include "executor/d3d/d3d12_indirect_table.hpp"
#include "executor/gpu_range_table.hpp"
#include "harness/executor/counted_child.hpp"
#include "harness/executor/fake_device.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/platform/mock_platform.hpp"

#include <cstdint>
#include <cstring>

using av::D3d12AddressMap;
using av::D3d12IndirectTable;
using av::GpuRangeTable;
using av::Status;

namespace {

constexpr std::uint64_t table_address = 0xB0000000u;

class TableBuffer final : public av::CountedChild<ID3D12Resource> {
public:
    HRESULT STDMETHODCALLTYPE Map(UINT, const D3D12_RANGE *, void **mapped) override
    {
        maps++;
        *mapped = refuse_map ? nullptr : bytes;
        return refuse_map ? E_FAIL : S_OK;
    }
    void STDMETHODCALLTYPE Unmap(UINT, const D3D12_RANGE *) override { unmaps++; }
    D3D12_RESOURCE_DESC *STDMETHODCALLTYPE GetDesc(D3D12_RESOURCE_DESC *answer) override
    {
        *answer = D3D12_RESOURCE_DESC{};
        return answer;
    }
    D3D12_GPU_VIRTUAL_ADDRESS STDMETHODCALLTYPE GetGPUVirtualAddress() override { return table_address; }
    HRESULT STDMETHODCALLTYPE WriteToSubresource(UINT, const D3D12_BOX *, const void *, UINT, UINT) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE ReadFromSubresource(void *, UINT, UINT, UINT, const D3D12_BOX *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetHeapProperties(D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS *) override
    {
        return E_NOTIMPL;
    }

    alignas(16) std::uint8_t bytes[4096] = {};
    bool          refuse_map = false;
    std::uint32_t maps = 0u;
    std::uint32_t unmaps = 0u;
};

struct Rig {
    av::MockPlatform   platform;
    D3d12AddressMap    addresses{platform};
    TableBuffer        buffer;
    av::FakeDevice     device;
    D3d12IndirectTable table{addresses};
};

}

TEST(d3d12_indirect_table, a_table_maps_each_guest_buffer_to_its_host_address_and_nothing_else)
{ Rig rig;
  CHECK_STATUS(rig.addresses.insert(0x10000u, 0x1000u, 0xA0000000u, 1u), Status::ok);
  CHECK_STATUS(rig.addresses.insert(0x40000u, 0x100u, 0xC0000000u, 2u), Status::ok);
  rig.device.committed = &rig.buffer;
  std::uint64_t address = 0u;
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK(address == table_address);
  CHECK_EQ(rig.buffer.unmaps, 1u);
  const GpuRangeTable reader(2u);
  std::uint64_t host = 0u, room = 0u;
  CHECK(reader.lookup(rig.buffer.bytes, 0x10010u, host, room));
  CHECK(host == 0xA0000010u);
  CHECK(room == 0xFF0u);
  CHECK(reader.lookup(rig.buffer.bytes, 0x40000u, host, room));
  CHECK(host == 0xC0000000u);
  CHECK(!reader.lookup(rig.buffer.bytes, 0x11000u, host, room));
  CHECK(host == 0u);
  CHECK(room == 0u);
  std::uint64_t first_guest = 0u;
  std::memcpy(&first_guest, rig.buffer.bytes + GpuRangeTable::header_bytes, sizeof first_guest);
  CHECK(first_guest == 0x10000u); }

TEST(d3d12_indirect_table, the_table_is_made_once_and_made_again_only_when_the_buffers_change)
{ Rig rig;
  CHECK_STATUS(rig.addresses.insert(0x10000u, 0x1000u, 0xA0000000u, 1u), Status::ok);
  rig.device.committed = &rig.buffer;
  std::uint64_t address = 0u;
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK(address == table_address);
  CHECK_EQ(rig.buffer.maps, 1u);
  CHECK_EQ(rig.buffer.references(), 2u);
  CHECK_STATUS(rig.addresses.insert(0x20000u, 0x1000u, 0xB0000000u, 2u), Status::ok);
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK_EQ(rig.buffer.maps, 2u);
  CHECK_EQ(rig.buffer.references(), 2u);
  std::uint64_t host = 0u, room = 0u;
  CHECK(GpuRangeTable(2u).lookup(rig.buffer.bytes, 0x20004u, host, room));
  CHECK(host == 0xB0000004u); }

TEST(d3d12_indirect_table, forgetting_the_table_lets_go_of_it_and_the_next_use_makes_it_again)
{ Rig rig;
  rig.device.committed = &rig.buffer;
  std::uint64_t address = 0u;
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  rig.table.forget();
  CHECK_EQ(rig.buffer.references(), 1u);
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK_EQ(rig.buffer.maps, 2u);
  CHECK(address == table_address); }

TEST(d3d12_indirect_table, a_table_the_host_cannot_make_or_map_answers_nothing_and_holds_nothing)
{ Rig rig;
  std::uint64_t address = 7u;
  CHECK(rig.table.current(rig.device, address) == nullptr);
  CHECK(address == 0u);
  rig.device.committed = &rig.buffer;
  rig.buffer.refuse_map = true;
  address = 7u;
  CHECK(rig.table.current(rig.device, address) == nullptr);
  CHECK(address == 0u);
  CHECK_EQ(rig.buffer.references(), 1u);
  rig.buffer.refuse_map = false;
  CHECK(rig.table.current(rig.device, address) == &rig.buffer);
  CHECK(address == table_address); }

TEST(d3d12_indirect_table, destroying_the_table_lets_go_of_its_buffer)
{ av::MockPlatform platform;
  D3d12AddressMap    addresses(platform);
  TableBuffer        buffer;
  av::FakeDevice     device;
  device.committed = &buffer;
  {
      D3d12IndirectTable table(addresses);
      std::uint64_t address = 0u;
      CHECK(table.current(device, address) == &buffer);
      CHECK_EQ(buffer.references(), 2u);
  }
  CHECK_EQ(buffer.references(), 1u); }
