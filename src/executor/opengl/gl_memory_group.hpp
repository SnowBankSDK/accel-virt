#ifndef AV_GL_MEMORY_GROUP_HPP
#define AV_GL_MEMORY_GROUP_HPP

#include "device/shim/posix_lock.hpp"
#include "executor/budgeted_heap.hpp"
#include "executor/opengl/gl_buffer_stores.hpp"
#include "executor/opengl/gl_group_books.hpp"
#include "executor/opengl/gl_pinned_pages.hpp"
#include "executor/opengl/gl_reserved_buffers.hpp"
#include "executor/opengl/gl_shared_fences.hpp"
#include "executor/opengl/gl_vram_books.hpp"

#include <stdint.h>

namespace av {

class GlMemoryObjects;

class GlMemoryGroup {
public:
    static constexpr uint32_t most_members = GlPinnedPages::most_members;

    GlMemoryGroup();
    GlMemoryGroup(const GlMemoryGroup &) = delete;
    GlMemoryGroup &operator=(const GlMemoryGroup &) = delete;

    void lock();
    void unlock();

    [[nodiscard]] bool join(GlMemoryObjects &member);
    void               part(GlMemoryObjects &member);

    GlSharedFences    &fences();
    GlReservedBuffers &reserved_buffers();
    GlVramBooks       &vram_books();
    GlGroupBooks      &group_books();
    GlBufferStores    &buffer_stores();
    GlPinnedPages     &pinned_pages();
    uint32_t         members() const;
    GlMemoryObjects *at(uint32_t index) const;

private:
    PosixLock        lock_;
    GlMemoryObjects *members_[most_members];
    uint32_t         count_;
    GlSharedFences   fences_;
    GlReservedBuffers reserved_;
    BudgetedHeap      heap_;
    GlVramBooks       vram_;
    GlGroupBooks      books_;
    GlBufferStores    stores_;
    GlPinnedPages     pins_;
};

}

#endif
