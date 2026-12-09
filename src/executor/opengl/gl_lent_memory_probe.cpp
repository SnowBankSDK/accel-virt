#include "executor/opengl/gl_lent_memory_probe.hpp"

#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/exported_memory.hpp"
#include "executor/memory_exporter.hpp"
#include "executor/shim/gl_host_import.hpp"

namespace av {

namespace {

constexpr uint32_t type_bits = 32u;
constexpr uint64_t probe_bytes = uint64_t{64} * 1024u;

}

GlLentMemoryProbe::GlLentMemoryProbe(MemoryExporter &exporter, uint32_t types) : exporter_(exporter), types_(types)
{
    AV_SCOPE("GlLentMemoryProbe::GlLentMemoryProbe");
}

// The first type the exporter makes answers for all: what the driver judges is the handle, which every type shares.
bool GlLentMemoryProbe::taken_by(GlHostImport &import)
{
    AV_SCOPE("GlLentMemoryProbe::taken_by");
    if (!import.imports_memory()) return false;
    for (uint32_t type = 0u; type < type_bits; type++) {
        if ((types_ & (1u << type)) == 0u) continue;
        ExportedMemory made;
        if (exporter_.allocate(type, probe_bytes, made) != Status::ok) continue;
        uint32_t   name = 0u;
        const bool taken = import.import_memory(made.fd(), made.size(), name);
        if (taken) import.delete_memory(name);
        exporter_.free(made);
        return taken;
    }
    return false;
}

}
