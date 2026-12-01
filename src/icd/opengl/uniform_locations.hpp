#ifndef AV_GLICD_UNIFORM_LOCATIONS_HPP
#define AV_GLICD_UNIFORM_LOCATIONS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"

#include <stdint.h>

namespace av {
class BlockSource;
}

namespace av::glicd {

struct UniformLocationsProbe;

class UniformLocations {
public:
    static constexpr uint32_t longest_name = 51u;
    static constexpr uint32_t most_held = 4096u;

    explicit UniformLocations(BlockSource &memory);
    UniformLocations(const UniformLocations &) = delete;
    UniformLocations &operator=(const UniformLocations &) = delete;

    bool                 find(uint32_t program, const char *name, int32_t &location) const;
    [[nodiscard]] Status remember(uint32_t program, const char *name, int32_t location);
    void                 forget(uint32_t program);
    void                 distrust();
    bool                 trusted() const;
    uint32_t             held() const;

    bool invariants_hold() const;

private:
    struct Entry {
        uint32_t program_;
        int32_t  location_;
        uint32_t length_;
        char     name_[longest_name + 1u];
    };

    bool     measured(const char *name, uint32_t &length) const;
    uint64_t key_of(uint32_t program, const char *name, uint32_t length) const;
    bool     names(const Entry &entry, uint32_t program, const char *name, uint32_t length) const;

    KeyedSlots<uint64_t, Entry> entries_;
    bool                        distrusted_;

    friend struct UniformLocationsProbe;
};

}

#endif
