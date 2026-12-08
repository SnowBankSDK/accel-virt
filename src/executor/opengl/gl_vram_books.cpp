#include "executor/opengl/gl_vram_books.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

namespace {

constexpr uint32_t texture_slots = 0x100u;
constexpr uint32_t most_levels = 32u;
constexpr uint64_t most_names = 1u << 20u;

uint64_t key_of(GlVramBooks::Kind kind, uint32_t name, uint32_t slot)
{
    AV_SCOPE("key_of");
    return (static_cast<uint64_t>(kind) << 56u) | (static_cast<uint64_t>(name) << 8u) | slot;
}

}

GlVramBooks::GlVramBooks(BlockSource &blocks)
    : lock_(), vram_(), host_(), sizes_(blocks, Pool::paged), sparse_(blocks, Pool::paged), members_(0u), abandoned_(false)
{
    AV_SCOPE("GlVramBooks::GlVramBooks");
}

// Every context of a share group draws on one GPU, so the books take the ledgers of their first member and refuse
// a member that brings others.
bool GlVramBooks::enter(ByteLedger *vram, ByteLedger *host)
{
    AV_SCOPE("GlVramBooks::enter");
    lock_.acquire();
    const bool fits = members_ == 0u || (vram_.bound_to(vram) && host_.bound_to(host));
    if (fits && members_ == 0u) {
        vram_.bind(vram);
        host_.bind(host);
    }
    if (fits) members_++;
    lock_.release();
    return fits;
}

void GlVramBooks::leave()
{
    AV_SCOPE("GlVramBooks::leave");
    lock_.acquire();
    if (members_ != 0u && --members_ == 0u) close_books();
    lock_.release();
}

// A leaked context is never destroyed, so the objects of its share group stay in the driver after the last
// context leaves and nothing they were charged is ever given back.
void GlVramBooks::abandon()
{
    AV_SCOPE("GlVramBooks::abandon");
    lock_.acquire();
    if (members_ != 0u) {
        abandoned_ = true;
        if (--members_ == 0u) close_books();
    }
    lock_.release();
}

void GlVramBooks::close_books()
{
    AV_SCOPE("GlVramBooks::close_books");
    sizes_.clear();
    sparse_.clear();
    if (abandoned_) {
        static_cast<void>(vram_.write_off());
        static_cast<void>(host_.write_off());
    } else {
        static_cast<void>(vram_.close());
        static_cast<void>(host_.close());
    }
    abandoned_ = false;
}

VramAccount &GlVramBooks::account_for(Kind kind)
{
    AV_SCOPE("GlVramBooks::account_for");
    return kind == Kind::host_buffer ? host_ : vram_;
}

bool GlVramBooks::charge(Kind kind, uint32_t name, uint32_t slot, uint64_t bytes)
{
    AV_SCOPE("GlVramBooks::charge");
    lock_.acquire();
    const bool charged = set_row(kind, key_of(kind, name, slot), bytes);
    lock_.release();
    return charged;
}

// The row grows to the larger of what it holds and bytes, and answers what it held: a command not yet run by the
// driver may be refused, which leaves the object its old storage, so nothing is given back before the verdict.
bool GlVramBooks::raise(Kind kind, uint32_t name, uint32_t slot, uint64_t bytes, uint64_t &before)
{
    AV_SCOPE("GlVramBooks::raise");
    const uint64_t key = key_of(kind, name, slot);
    lock_.acquire();
    const uint64_t *const row = sizes_.find(key);
    before = row != nullptr ? *row : 0u;
    const bool raised = bytes <= before || set_row(kind, key, bytes);
    lock_.release();
    return raised;
}

bool GlVramBooks::set_row(Kind kind, uint64_t key, uint64_t bytes)
{
    AV_SCOPE("GlVramBooks::set_row");
    VramAccount &against = account_for(kind);
    if (bytes == 0u) {
        uint64_t freed = 0u;
        if (sizes_.take(key, freed)) against.give(freed);
        return true;
    }
    uint64_t *const row = sizes_.find(key);
    const uint64_t  before = row != nullptr ? *row : 0u;
    if (row == nullptr && sizes_.count() >= most_rows) return false;
    if (bytes > before && !against.take(bytes - before)) return false;
    if (bytes < before) against.give(before - bytes);
    uint32_t position = 0u;
    if (row != nullptr) *row = bytes;
    else if (sizes_.insert(key, bytes, position) != Status::ok) {
        against.give(bytes);
        return false;
    }
    return true;
}

uint64_t GlVramBooks::row(Kind kind, uint32_t name, uint32_t slot)
{
    AV_SCOPE("GlVramBooks::row");
    lock_.acquire();
    const uint64_t *const found = sizes_.find(key_of(kind, name, slot));
    const uint64_t        bytes = found != nullptr ? *found : 0u;
    lock_.release();
    return bytes;
}

void GlVramBooks::forget(Kind kind, uint64_t count, const uint32_t *names)
{
    AV_SCOPE("GlVramBooks::forget");
    if (names == nullptr) return;
    const uint32_t slots = kind == Kind::texture ? texture_slots : 1u;
    VramAccount   &against = account_for(kind);
    lock_.acquire();
    for (uint64_t at = 0u; at < count && at < most_names; at++) {
        for (uint32_t slot = 0u; slot < slots; slot++) {
            uint64_t freed = 0u;
            if (sizes_.take(key_of(kind, names[at], slot), freed)) against.give(freed);
        }
        uint64_t freed = 0u;
        if (kind == Kind::texture) {
            static_cast<void>(sparse_.take(names[at], freed));
            for (uint32_t level = 0u; level < most_levels; level++)
                if (sizes_.take(key_of(Kind::commitment, names[at], level), freed)) vram_.give(freed);
        }
        if (kind == Kind::buffer && sizes_.take(key_of(Kind::host_buffer, names[at], 0u), freed)) host_.give(freed);
    }
    lock_.release();
}

bool GlVramBooks::texel_of(uint32_t name, uint64_t &bytes)
{
    AV_SCOPE("GlVramBooks::texel_of");
    lock_.acquire();
    const uint64_t *const found = sparse_.find(name);
    bytes = found != nullptr ? *found : 0u;
    lock_.release();
    return found != nullptr;
}

void GlVramBooks::make_sparse(uint32_t name, uint64_t texel_bytes)
{
    AV_SCOPE("GlVramBooks::make_sparse");
    lock_.acquire();
    uint32_t        position = 0u;
    uint64_t *const found = sparse_.find(name);
    if (found != nullptr) *found = texel_bytes;
    else static_cast<void>(sparse_.insert(name, texel_bytes, position));
    lock_.release();
}

void GlVramBooks::make_dense(uint32_t name)
{
    AV_SCOPE("GlVramBooks::make_dense");
    lock_.acquire();
    uint64_t unused = 0u;
    static_cast<void>(sparse_.take(name, unused));
    lock_.release();
}

uint64_t GlVramBooks::held() const
{
    AV_SCOPE("GlVramBooks::held");
    return vram_.held();
}

uint64_t GlVramBooks::host_held() const
{
    AV_SCOPE("GlVramBooks::host_held");
    return host_.held();
}

uint32_t GlVramBooks::objects()
{
    AV_SCOPE("GlVramBooks::objects");
    lock_.acquire();
    const uint32_t rows = sizes_.count();
    lock_.release();
    return rows;
}

uint32_t GlVramBooks::members()
{
    AV_SCOPE("GlVramBooks::members");
    lock_.acquire();
    const uint32_t joined = members_;
    lock_.release();
    return joined;
}

bool GlVramBooks::invariants_hold()
{
    AV_SCOPE("GlVramBooks::invariants_hold");
    lock_.acquire();
    uint64_t total = 0u;
    uint64_t resident = 0u;
    sizes_.for_each([&total, &resident](uint64_t key, const uint64_t &bytes) {
        if ((key >> 56u) == static_cast<uint64_t>(Kind::host_buffer)) resident += bytes;
        else total += bytes;
    });
    const bool sound = total == vram_.held() && resident == host_.held() && sizes_.invariants_hold() &&
                       sparse_.invariants_hold() && sizes_.count() <= most_rows && (members_ != 0u || !abandoned_);
    lock_.release();
    return sound;
}

}
