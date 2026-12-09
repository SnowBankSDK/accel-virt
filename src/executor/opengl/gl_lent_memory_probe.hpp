#ifndef AV_GL_LENT_MEMORY_PROBE_HPP
#define AV_GL_LENT_MEMORY_PROBE_HPP

#include <stdint.h>

namespace av {

class GlHostImport;
class MemoryExporter;

// Whether a GL takes the memory a guest lends it as a memory object, asked of the driver once with memory of a type
// the guest may be lent, made by the GPU's own exporter. EXT_external_objects_fd defines one handle type, an
// OPAQUE_FD of the same driver and device, and every lent block is the exporter's dma-buf: Mesa takes one and
// NVIDIA 620 refuses it, so only the driver can say.
class GlLentMemoryProbe {
public:
    GlLentMemoryProbe(MemoryExporter &exporter, uint32_t types);
    GlLentMemoryProbe(const GlLentMemoryProbe &) = delete;
    GlLentMemoryProbe &operator=(const GlLentMemoryProbe &) = delete;

    [[nodiscard]] bool taken_by(GlHostImport &import);

private:
    MemoryExporter &exporter_;
    uint32_t        types_;
};

}

#endif
