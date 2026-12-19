#ifndef AV_LENT_PAGES_HPP
#define AV_LENT_PAGES_HPP

#include "device/abi/av_executor.h"
#include "executor/host_memory_source.hpp"
#include "executor/memory_budget_rule.hpp"
#include "executor/shim/host_heap.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/mock_memory_exporter.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <cstdint>
#include <unistd.h>

namespace av {

// Memory the guest lent, as a session's import holds it: the source keeps each piece while the guest does, and whoever
// takes one holds a reference that keeps it mapped until given back.
class LentPages {
public:
    static constexpr std::uint32_t domain = 3u;
    static constexpr std::uint64_t pieces = 4u;
    static constexpr std::uint64_t piece_bytes = 0x4000u;

    LentPages() : exporter_(), heap_(), rule_(), source_(exporter_, heap_, rule_), made_(0u)
    {
        exporter_.add_type(MockMemoryExporter::host_visible | MockMemoryExporter::host_coherent, true);
        VkPhysicalDeviceMemoryProperties table = {};
        exporter_.memory_properties(table);
        rule_.learn(table);
        const HostMemoryRequest upload(HostMemoryRequest::Kind::upload, 0u);
        for (std::uint64_t key = 1u; key <= pieces; key++) {
            AvHostMemory memory{-1, 0u, 0u};
            made_ += source_.allocate(domain, key, piece_bytes, upload, memory) == Status::ok ? 1u : 0u;
            if (memory.fd >= 0) close(memory.fd);
        }
    }

    SourceMemory &take(std::uint64_t key) { return *source_.acquire(domain, key); }
    void          give_back(std::uint64_t key) { source_.free(domain, key); }
    std::uint32_t made() const { return made_; }
    std::uint32_t unmapped() const { return exporter_.frees(); }

private:
    MockMemoryExporter exporter_;
    HostHeap           heap_;
    MemoryBudgetRule   rule_;
    HostMemorySource   source_;
    std::uint32_t      made_;
};

}

#endif
