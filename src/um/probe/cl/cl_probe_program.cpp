#include "um/probe/cl/cl_probe_program.hpp"

#include "core/support/status.hpp"
#include "core/trace/function_scope.hpp"
#include "guest/probe/cl_probe.hpp"

#include <windows.h>

namespace av {

ClProbeProgram::ClProbeProgram() : kmt_(), heap_(), report_(heap_, "avclprobe"), cl_()
{
    AV_SCOPE("ClProbeProgram::ClProbeProgram");
}

uint32_t ClProbeProgram::run()
{
    AV_SCOPE("ClProbeProgram::run");
    ClProbe probe(kmt_, report_, cl_);
    probe.run();
    report_.finish();
    write_report();
    return report_.failed();
}

void ClProbeProgram::write_report() const
{
    AV_SCOPE("ClProbeProgram::write_report");
    DWORD written = 0u;
    static_cast<void>(WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), report_.text(),
                                static_cast<DWORD>(report_.length()), &written, nullptr));
}

}
