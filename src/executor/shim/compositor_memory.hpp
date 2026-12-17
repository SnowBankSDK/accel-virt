#ifndef AV_COMPOSITOR_MEMORY_HPP
#define AV_COMPOSITOR_MEMORY_HPP

#include "executor/memory_exporter.hpp"
#include "executor/shim/i915_snoop.hpp"

#include <stdint.h>

namespace av {

class CompositorDevice;
class ExportedMemory;

class CompositorMemory final : public MemoryExporter {
public:
    explicit CompositorMemory(CompositorDevice &device);

    void     memory_properties(VkPhysicalDeviceMemoryProperties &answer) override;
    bool     exportable(uint32_t type) override;
    bool     imports_host_visible(uint32_t type) override;
    bool     imports_alike(uint32_t type) override;
    bool     maps_coherently(uint32_t type) override;
    bool     maps_coherently_write_combined(uint32_t type) override;
    [[nodiscard]] Status allocate(uint32_t type, uint64_t size, ExportedMemory &memory) override;
    [[nodiscard]] Status snoop(int fd) override;
    void     free(const ExportedMemory &memory) override;

private:
    bool                 maps_exports_uncached(uint32_t type) const;
    [[nodiscard]] Status map(uint32_t type, ExportedMemory &memory) const;

    static constexpr uint64_t probe_bytes = 0x10000u;

    CompositorDevice &device_;
    I915Snoop         snoop_;
};

}

#endif
