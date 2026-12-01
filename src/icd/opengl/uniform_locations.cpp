#include "icd/opengl/uniform_locations.hpp"

#include "core/support/fnv1a_digest.hpp"
#include "core/trace/function_scope.hpp"

namespace av::glicd {

UniformLocations::UniformLocations(BlockSource &memory) : entries_(memory, Pool::paged), distrusted_(false)
{
    AV_SCOPE("UniformLocations::UniformLocations");
}

bool UniformLocations::measured(const char *name, uint32_t &length) const
{
    AV_SCOPE("UniformLocations::measured");
    length = 0u;
    if (name == nullptr) return false;
    while (length <= longest_name && name[length] != '\0') ++length;
    return length <= longest_name;
}

uint64_t UniformLocations::key_of(uint32_t program, const char *name, uint32_t length) const
{
    AV_SCOPE("UniformLocations::key_of");
    Fnv1aDigest digest(program);
    digest.add(name, length);
    return digest.value();
}

bool UniformLocations::names(const Entry &entry, uint32_t program, const char *name, uint32_t length) const
{
    AV_SCOPE("UniformLocations::names");
    return entry.program_ == program && entry.length_ == length && __builtin_memcmp(entry.name_, name, length) == 0;
}

bool UniformLocations::find(uint32_t program, const char *name, int32_t &location) const
{
    AV_SCOPE("UniformLocations::find");
    uint32_t length = 0u;
    if (!trusted() || !measured(name, length)) return false;
    const Entry *const entry = entries_.find(key_of(program, name, length));
    if (entry == nullptr || !names(*entry, program, name, length)) return false;
    location = entry->location_;
    return true;
}

// Only a location the host gave is kept: -1 also answers an unlinked program, whose error the host must raise.
Status UniformLocations::remember(uint32_t program, const char *name, int32_t location)
{
    AV_SCOPE("UniformLocations::remember");
    uint32_t length = 0u;
    if (location < 0 || !trusted() || !measured(name, length)) return Status::ok;
    Entry entry = {program, location, length, {}};
    __builtin_memcpy(entry.name_, name, length);
    const uint64_t key = key_of(program, name, length);
    Entry *const   known = entries_.find(key);
    if (known != nullptr) {
        *known = entry;
        return Status::ok;
    }
    if (entries_.count() >= most_held) return Status::ok;
    uint32_t slot = 0u;
    return entries_.insert(key, entry, slot);
}

void UniformLocations::forget(uint32_t program)
{
    AV_SCOPE("UniformLocations::forget");
    entries_.erase_if([program](uint64_t, Entry &entry) { return entry.program_ == program; });
}

// A context whose names another context shares cannot see that context relink a program, so it stops answering.
void UniformLocations::distrust()
{
    AV_SCOPE("UniformLocations::distrust");
    __atomic_store_n(&distrusted_, true, __ATOMIC_RELEASE);
}

bool UniformLocations::trusted() const
{
    AV_SCOPE("UniformLocations::trusted");
    return !__atomic_load_n(&distrusted_, __ATOMIC_ACQUIRE);
}

uint32_t UniformLocations::held() const
{
    AV_SCOPE("UniformLocations::held");
    return entries_.count();
}

bool UniformLocations::invariants_hold() const
{
    AV_SCOPE("UniformLocations::invariants_hold");
    bool sound = entries_.count() <= most_held;
    entries_.for_each([this, &sound](uint64_t key, const Entry &entry) {
        sound = sound && entry.location_ >= 0 && entry.length_ <= longest_name &&
                key == key_of(entry.program_, entry.name_, entry.length_);
    });
    return sound && entries_.invariants_hold();
}

}
