#include "icd/d3d/shared_layout_request.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

SharedLayoutRequest::SharedLayoutRequest() : threads_{}, layouts_{}
{
    AV_SCOPE("SharedLayoutRequest::SharedLayoutRequest");
}

// A slot's layout is written by the thread that holds the slot and read by that thread alone: asked_by and
// rows_asked_by answer for the calling thread.
bool SharedLayoutRequest::ask(uint32_t thread, Layout layout)
{
    AV_SCOPE("SharedLayoutRequest::ask");
    if (thread == 0u) return false;
    uint32_t slot = slot_of(thread);
    for (uint32_t at = 0u; at < most_threads && slot == most_threads; at++) {
        uint32_t empty = 0u;
        if (__atomic_compare_exchange_n(&threads_[at], &empty, thread, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            slot = at;
    }
    if (slot == most_threads) return false;
    __atomic_store_n(&layouts_[slot], static_cast<uint32_t>(layout), __ATOMIC_RELEASE);
    return true;
}

void SharedLayoutRequest::withdraw(uint32_t thread)
{
    AV_SCOPE("SharedLayoutRequest::withdraw");
    const uint32_t slot = slot_of(thread);
    if (thread != 0u && slot != most_threads) __atomic_store_n(&threads_[slot], 0u, __ATOMIC_RELEASE);
}

bool SharedLayoutRequest::asked_by(uint32_t thread) const
{
    AV_SCOPE("SharedLayoutRequest::asked_by");
    return thread != 0u && slot_of(thread) != most_threads;
}

bool SharedLayoutRequest::rows_asked_by(uint32_t thread) const
{
    AV_SCOPE("SharedLayoutRequest::rows_asked_by");
    const uint32_t slot = thread != 0u ? slot_of(thread) : most_threads;
    return slot != most_threads &&
           __atomic_load_n(&layouts_[slot], __ATOMIC_ACQUIRE) == static_cast<uint32_t>(Layout::rows);
}

uint32_t SharedLayoutRequest::slot_of(uint32_t thread) const
{
    AV_SCOPE("SharedLayoutRequest::slot_of");
    for (uint32_t slot = 0u; slot < most_threads; slot++)
        if (__atomic_load_n(&threads_[slot], __ATOMIC_ACQUIRE) == thread) return slot;
    return most_threads;
}

}
