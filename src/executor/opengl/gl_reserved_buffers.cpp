#include "executor/opengl/gl_reserved_buffers.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

GlReservedBuffers::Hold::Hold(GlReservedBuffers &table) : table_(table)
{
    AV_SCOPE("GlReservedBuffers::Hold::Hold");
    table_.lock_.acquire();
}

GlReservedBuffers::Hold::~Hold()
{
    AV_SCOPE("GlReservedBuffers::Hold::~Hold");
    table_.lock_.release();
}

Status GlReservedBuffers::Hold::reserve(const void *owner, uint32_t name)
{
    AV_SCOPE("GlReservedBuffers::Hold::reserve");
    if (owner == nullptr || name == 0u) return Status::invalid_parameter;
    if (table_.find(name) != capacity) return Status::invalid_state;
    if (table_.count_ == capacity) return Status::no_memory;
    table_.entries_[table_.count_++] = Entry{owner, name};
    return Status::ok;
}

bool GlReservedBuffers::Hold::release(const void *owner, uint32_t name)
{
    AV_SCOPE("GlReservedBuffers::Hold::release");
    const uint32_t at = name != 0u ? table_.find(name) : capacity;
    if (at == capacity || table_.entries_[at].owner_ != owner) return false;
    table_.remove(at);
    return true;
}

bool GlReservedBuffers::Hold::reserved(uint32_t name) const
{
    AV_SCOPE("GlReservedBuffers::Hold::reserved");
    return name != 0u && table_.find(name) != capacity;
}

GlReservedBuffers::GlReservedBuffers() : lock_(), entries_{}, count_(0u)
{
    AV_SCOPE("GlReservedBuffers::GlReservedBuffers");
}

void GlReservedBuffers::release_all(const void *owner)
{
    AV_SCOPE("GlReservedBuffers::release_all");
    lock_.acquire();
    for (uint32_t at = 0u; at < count_;) {
        if (entries_[at].owner_ == owner) remove(at);
        else at++;
    }
    lock_.release();
}

uint32_t GlReservedBuffers::count()
{
    AV_SCOPE("GlReservedBuffers::count");
    lock_.acquire();
    const uint32_t held = count_;
    lock_.release();
    return held;
}

uint32_t GlReservedBuffers::find(uint32_t name) const
{
    AV_SCOPE("GlReservedBuffers::find");
    for (uint32_t at = 0u; at < count_; at++)
        if (entries_[at].name_ == name) return at;
    return capacity;
}

void GlReservedBuffers::remove(uint32_t at)
{
    AV_SCOPE("GlReservedBuffers::remove");
    entries_[at] = entries_[--count_];
    entries_[count_] = Entry{nullptr, 0u};
}

bool GlReservedBuffers::invariants_hold()
{
    AV_SCOPE("GlReservedBuffers::invariants_hold");
    lock_.acquire();
    bool sound = count_ <= capacity;
    for (uint32_t at = 0u; sound && at < capacity; at++) {
        const Entry &entry = entries_[at];
        if (at >= count_) {
            sound = entry.owner_ == nullptr && entry.name_ == 0u;
            continue;
        }
        sound = entry.owner_ != nullptr && entry.name_ != 0u && find(entry.name_) == at;
    }
    lock_.release();
    return sound;
}

}
