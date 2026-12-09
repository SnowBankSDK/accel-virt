#include "executor/opengl/gl_error_queue.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/submission/gl_error_word.hpp"

namespace av {

namespace {

constexpr uint32_t gl_context_lost = 0x0507u;

}

GlErrorQueue::GlErrorQueue(const glproto::RealGl &gl, GlErrorWord &word)
    : gl_(gl), word_(word), marked_(word.word()), lost_(false)
{
    AV_SCOPE("GlErrorQueue::GlErrorQueue");
}

void GlErrorQueue::collect()
{
    AV_SCOPE("GlErrorQueue::collect");
    for (uint32_t flag = 0u; flag < most_collected; flag++) {
        const uint32_t error = take();
        if (error == 0u) break;
        word_.record(error);
    }
}

// The executor's own queries raise errors the guest never made, so they are taken off the context and dropped: the
// first is answered, the rest are gone.
uint32_t GlErrorQueue::drain()
{
    AV_SCOPE("GlErrorQueue::drain");
    const uint32_t first = take();
    for (uint32_t flag = 1u; first != 0u && flag < most_collected && take() != 0u; flag++) {
    }
    return first;
}

uint32_t GlErrorQueue::take()
{
    AV_SCOPE("GlErrorQueue::take");
    if (gl_.glGetError == nullptr) return 0u;
    const uint32_t error = gl_.glGetError();
    if (error == gl_context_lost) lost_ = true;
    return error;
}

void GlErrorQueue::record(uint32_t error)
{
    AV_SCOPE("GlErrorQueue::record");
    word_.record(error);
}

// A backend serves one session after another in its slot, and each session's guest counts the published errors from
// zero: none the last session counted may stay in the word the next one reads.
void GlErrorQueue::restart()
{
    AV_SCOPE("GlErrorQueue::restart");
    word_ = GlErrorWord();
    marked_ = word_.word();
    lost_ = false;
}

// The guest asks whether one call of its own was refused without taking the error from the client: the counts it reads
// move as before, and the call's error is told apart from the ones before it by the counts they had already reached.
void GlErrorQueue::mark()
{
    AV_SCOPE("GlErrorQueue::mark");
    collect();
    marked_ = word_.word();
}

uint32_t GlErrorQueue::since_mark()
{
    AV_SCOPE("GlErrorQueue::since_mark");
    collect();
    const GlErrorWord marked(marked_);
    for (uint32_t kind = 0u; kind < GlErrorWord::kinds; kind++)
        if (word_.count(kind) != marked.count(kind)) return GlErrorWord::first_error + kind;
    return 0u;
}

bool GlErrorQueue::lost() const
{
    AV_SCOPE("GlErrorQueue::lost");
    return lost_;
}

bool GlErrorQueue::invariants_hold() const
{
    AV_SCOPE("GlErrorQueue::invariants_hold");
    return !lost_ || gl_.glGetError != nullptr;
}

}
