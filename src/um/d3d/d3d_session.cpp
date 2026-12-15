#include "um/d3d/d3d_session.hpp"

#include "core/platform/block_source.hpp"
#include "guest/transport/host_allocation.hpp"
#include "um/d3d/d3d11_device.hpp"
#include "core/trace/function_scope.hpp"
#include "core/log/driver_log.hpp"
#include "core/log/log_line.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/escape/umd_adapter_info.hpp"
#include "guest/kmt/kmt.hpp"

namespace av::d3d {

D3dSession::D3dSession(Kmt &kmt, BlockSource &memory, DriverLog &log, uint64_t arena_size, uint32_t select_command,
                       uint32_t flush_command, const SliceOffer *offer)
    : lines_(log), memory_(memory), lock_(), placement_lock_(), connection_(kmt),
      channel_(memory, log,
               icd::ChannelShape(SubApi::d3d, ring_order, reply_bytes, staging_bytes, batch_bytes, arena_size), lock_),
      stream_(), shared_memory_(memory, channel_, lock_, kmt, log, offer, this), lease_(), query_results_(), contexts_(memory), members_(0u), ids_(),
      select_command_(select_command), flush_command_(flush_command)
{
    AV_SCOPE("D3dSession::D3dSession");
}

D3dSession::~D3dSession()
{
    AV_SCOPE("D3dSession::~D3dSession");
    close();
}

HRESULT D3dSession::join(uint32_t adapter)
{
    AV_SCOPE("D3dSession::join");
    if (members_ == 0u) {
        const HRESULT opened = open(adapter);
        if (FAILED(opened)) {
            close();
            return opened;
        }
    }
    members_++;
    return S_OK;
}

uint32_t D3dSession::packet_node(uint32_t adapter)
{
    AV_SCOPE("D3dSession::packet_node");
    // The kernel names the node this process's packets run on; one that does not answer keeps the first.
    UmdAdapterInfo info;
    return connection_.kmt().query_adapter_features(adapter, info) == Status::ok ? info.packet_node() : 0u;
}

void D3dSession::leave()
{
    AV_SCOPE("D3dSession::leave");
    if (members_ == 0u) return;
    members_--;
    if (members_ == 0u) close();
}

uint32_t D3dSession::users() const
{
    AV_SCOPE("D3dSession::users");
    return members_;
}

bool D3dSession::lost() const
{
    AV_SCOPE("D3dSession::lost");
    return channel_.lost();
}

FaultCode D3dSession::fault_code() const
{
    AV_SCOPE("D3dSession::fault_code");
    return channel_.fault_code();
}

bool D3dSession::exhausted() const
{
    AV_SCOPE("D3dSession::exhausted");
    return channel_.exhausted();
}

Status D3dSession::escape(uint8_t *data, uint32_t size)
{
    AV_SCOPE("D3dSession::escape");
    if (!connection_.opened()) return Status::invalid_state;
    return connection_.kmt().escape(connection_.adapter(), connection_.device(), 0u, data, size);
}

HRESULT D3dSession::open(uint32_t adapter)
{
    AV_SCOPE("D3dSession::open");
    if (connection_.open(adapter) != Status::ok) {
        lines_.write("no device on the adapter for a Direct3D session");
        return E_FAIL;
    }
    const Status opened = channel_.open(connection_);
    if (opened != Status::ok) return opened == Status::no_memory ? E_OUTOFMEMORY : E_FAIL;
    static_cast<void>(stream_.construct(channel_.transport()));
    static_cast<void>(lease_.construct(stream_.object(), lock_, LeaseRecord::direct3d_initial_bytes));
    stream_.object().speak_with(select_command_, flush_command_);
    uint8_t *slots = nullptr;
    uint64_t slots_at = 0u;
    if (channel_.take_query_slots(d3d11::QueryResults::slots, slots, slots_at)) query_results_.take(slots, slots_at);
    shared_memory_.open(stream_.object());
    return S_OK;
}

Status D3dSession::open_memory(uint64_t bytes, HostMemoryRequest memory, HostAllocation *&made)
{
    AV_SCOPE("D3dSession::open_memory");
    const Status opened = channel_.open_memory(bytes, memory, this, made);
    if (opened == Status::ok || !lease_.constructed() || !lease_.object().yield()) return opened;
    return channel_.open_memory(bytes, memory, this, made);
}

Status D3dSession::adopt_memory(void *address, uint64_t bytes, HostMemoryRequest memory, HostAllocation *&made)
{
    AV_SCOPE("D3dSession::adopt_memory");
    const Status adopted = channel_.adopt_memory(address, bytes, memory, this, made);
    if (adopted == Status::ok || !lease_.constructed() || !lease_.object().yield()) return adopted;
    return channel_.adopt_memory(address, bytes, memory, this, made);
}

Status D3dSession::place_memory(uint64_t bytes, HostMemoryRequest memory, uint64_t named, HostAllocation *&made)
{
    AV_SCOPE("D3dSession::place_memory");
    return channel_.place_memory(bytes, memory, this, named, made);
}

ThreadLock &D3dSession::placement_lock()
{
    AV_SCOPE("D3dSession::placement_lock");
    return placement_lock_;
}

void D3dSession::close_memory(HostAllocation &allocation)
{
    AV_SCOPE("D3dSession::close_memory");
    static_cast<void>(channel_.close_memory(allocation));
}

void D3dSession::close()
{
    AV_SCOPE("D3dSession::close");
    shared_memory_.close_streams();
    lease_.destroy();
    if (stream_.constructed()) {
        static_cast<void>(stream_.object().flush());
        stream_.destroy();
    }
    channel_.close(false);
    shared_memory_.release_pages();
    connection_.close();
}

SessionMemory &D3dSession::shared_memory()
{
    AV_SCOPE("D3dSession::shared_memory");
    return shared_memory_;
}

D3dSessionLease &D3dSession::lease()
{
    AV_SCOPE("D3dSession::lease");
    return lease_.object();
}

uint32_t D3dSession::next_id()
{
    AV_SCOPE("D3dSession::next_id");
    return ids_.next();
}

GuestConnection &D3dSession::connection()
{
    AV_SCOPE("D3dSession::connection");
    return connection_;
}

BlockSource &D3dSession::memory()
{
    AV_SCOPE("D3dSession::memory");
    return memory_;
}

uint32_t D3dSession::select_command() const
{
    AV_SCOPE("D3dSession::select_command");
    return select_command_;
}

uint32_t D3dSession::flush_command() const
{
    AV_SCOPE("D3dSession::flush_command");
    return flush_command_;
}

d3d::D3dCommandStream &D3dSession::stream()
{
    AV_SCOPE("D3dSession::stream");
    return stream_.object();
}

d3d11::QueryResults &D3dSession::query_results()
{
    AV_SCOPE("D3dSession::query_results");
    return query_results_;
}

KmtBlobArena *D3dSession::arena()
{
    AV_SCOPE("D3dSession::arena");
    return channel_.arena();
}

DriverLog &D3dSession::log()
{
    AV_SCOPE("D3dSession::log");
    return lines_;
}

ThreadLock &D3dSession::lock()
{
    AV_SCOPE("D3dSession::lock");
    return lock_;
}

KmtTransport &D3dSession::transport()
{
    AV_SCOPE("D3dSession::transport");
    return channel_.transport();
}

ObjectPool<d3d11::D3d11Device> &D3dSession::contexts()
{
    AV_SCOPE("D3dSession::contexts");
    return contexts_;
}

}
