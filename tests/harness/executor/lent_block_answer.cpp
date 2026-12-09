#include "harness/executor/lent_block_answer.hpp"

#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "executor/executor_log.hpp"
#include "executor/host_memory_source.hpp"
#include "executor/opengl/gl_context_attributes.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/gl_display.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/source_memory.hpp"
#include "harness/executor/host_gl_answers.hpp"
#include "harness/icd/recording_log.hpp"
#include "proto/resources/host_memory_request.hpp"

#include <cstring>
#include <unistd.h>

namespace av {

namespace {

constexpr std::uint32_t domain = 1u;
constexpr std::uint64_t key = 0x1E47u;
constexpr std::uint64_t block_bytes = 16u * 4096u;
constexpr std::uint32_t uuid_bytes = 16u;

}

LentBlockAnswer::LentBlockAnswer(const std::uint8_t *uuid) : asked_(false), taken_(false)
{
    RecordingLog   sink;
    ExecutorLog    log(sink);
    LoaderHostApis host(log);
    host.open();
    for (std::uint32_t index = 0u; index < host.gpu_count(); index++) {
        std::uint8_t candidate[uuid_bytes] = {};
        host.gpu_uuid(index, candidate);
        if (std::memcmp(candidate, uuid, uuid_bytes) == 0) ask(host.gl_display(index), host.memory_source(index));
    }
    host.close();
}

bool LentBlockAnswer::asked() const { return asked_; }
bool LentBlockAnswer::taken() const { return taken_; }

void LentBlockAnswer::ask(const GlDisplay *display, HostMemorySource *source)
{
    if (display == nullptr || !display->open() || source == nullptr) return;
    source->honour_guest_pat();
    AvHostMemory                answered = {-1, 0u, 0u};
    const HostMemoryRequest     readback(HostMemoryRequest::Kind::readback, 0u);
    if (source->allocate(domain, key, block_bytes, readback, answered) != Status::ok) return;
    SourceMemory *const memory = source->acquire(domain, key);
    GlContext           context;
    if (memory != nullptr && context.open(*display, GlContextAttributes(nullptr), nullptr) && context.make_current()) {
        asked_ = true;
        taken_ = HostGlAnswers().takes_memory_object(answered.fd, memory->size());
        context.let_go();
    }
    context.close();
    if (memory != nullptr) source->release(*memory);
    source->free(domain, key);
    close(answered.fd);
}

}
