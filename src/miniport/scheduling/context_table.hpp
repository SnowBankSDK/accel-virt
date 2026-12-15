#ifndef AV_CONTEXT_TABLE_HPP
#define AV_CONTEXT_TABLE_HPP

#include "core/platform/mutex.hpp"
#include "core/platform/platform.hpp"
#include "miniport/scheduling/context.hpp"
#include "miniport/scheduling/execution_nodes.hpp"
#include "core/support/object_pool.hpp"
#include "core/support/status.hpp"

#include <stdint.h>

namespace av {

class StateWriter;

class DeviceTable;
class GpuMmuGeometry;
struct ContextTableProbe;
struct DxgkargCreateContextRecord;

class ContextTable {
public:
    ContextTable(Platform &platform, DeviceTable &devices, const GpuMmuGeometry &geometry);
    ContextTable(const ContextTable &) = delete;
    ContextTable &operator=(const ContextTable &) = delete;

    [[nodiscard]] Status create(void *device, DxgkargCreateContextRecord &request);
    [[nodiscard]] Status destroy(void *context);
    Context             *find(void *context);
    Context             *followed(const Context &follower, uint32_t ring);
    uint32_t             live() const;
    uint32_t             packet_node_for(uint32_t process);

    void report(StateWriter &writer);

    bool invariants_hold() const;

private:
    static constexpr uint32_t known_flags = 0x17u;
    static constexpr uint32_t virtual_addressing = 0x4u;
    static constexpr uint32_t hw_queue_supported = 0x10u;
    static constexpr uint32_t packet_nodes = ExecutionNodes::count;
    static constexpr uint32_t hardware_queue_node = packet_nodes;
    static constexpr uint32_t node_count = packet_nodes + 1u;
    static constexpr uint32_t known_engines = 0x1u;

    Platform            &platform_;
    DeviceTable         &devices_;
    const GpuMmuGeometry &geometry_;
    Mutex                mutex_;
    ObjectPool<Context>  contexts_;

    friend struct ContextTableProbe;
};

}

#endif
