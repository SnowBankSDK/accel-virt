#ifndef AV_SCOPE_NAME_HPP
#define AV_SCOPE_NAME_HPP

#include <stdint.h>

namespace av {

class ScopeName {
public:
    constexpr explicit ScopeName(const char *text) : text_(text), id_(fnv_offset)
    {
        for (const char *cursor = text; cursor != nullptr && *cursor != '\0'; ++cursor)
            id_ = (id_ ^ static_cast<uint8_t>(*cursor)) * fnv_prime;
    }

    constexpr const char *text() const { return text_; }
    constexpr uint64_t    id() const { return id_; }

private:
    // 64-bit FNV-1a: tens of thousands of names share one id space, which 32 bits fill with collisions.
    static constexpr uint64_t fnv_offset = 14695981039346656037ull;
    static constexpr uint64_t fnv_prime = 1099511628211ull;

    const char *text_;
    uint64_t    id_;
};

}

#endif
