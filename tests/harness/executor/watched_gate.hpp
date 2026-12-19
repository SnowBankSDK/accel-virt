#ifndef AV_WATCHED_GATE_HPP
#define AV_WATCHED_GATE_HPP

#include "executor/av_vram_gate.h"
#include "proto/submission/lease_record.hpp"

#include <cstdint>
#include <mutex>
#include <vector>

namespace av {

class D3dRuntime;
class VramGate;

class WatchedGate {
public:
    struct Take {
        std::uint32_t type;
        std::uint32_t pool;
        std::uint64_t bytes;
        std::uint32_t budget;
        bool          taken;
    };

    struct Give {
        std::uint32_t budget;
        std::uint64_t bytes;
    };

    WatchedGate(const D3dRuntime &runtime, const VramGate &gate);
    ~WatchedGate();
    WatchedGate(const WatchedGate &) = delete;
    WatchedGate &operator=(const WatchedGate &) = delete;

    void answer(LeaseRecord::Kind system_memory);
    void name_no_budget();
    void drop_take_as_and_give_to();

    static bool system_pool(std::uint32_t pool);

    std::vector<Take> takes() const;
    std::vector<Give> gives() const;
    std::uint64_t     taken(LeaseRecord::Kind budget) const;
    std::uint64_t     given(LeaseRecord::Kind budget) const;

private:
    struct Account {
        WatchedGate *gate;
        void        *inner;
    };

    static void         *opened(void *self, const std::uint8_t *gpu_uuid);
    static void          closed(void *self, void *account);
    static int           took(void *account, std::uint64_t bytes);
    static void          gave(void *account, std::uint64_t bytes);
    static int           took_host(void *account, std::uint64_t bytes);
    static void          gave_host(void *account, std::uint64_t bytes);
    static std::uint64_t free_bytes(void *account);
    static std::uint64_t cap(void *account);
    static int           relief_wanted(void *account);
    static int           took_as(void *account, std::uint32_t type, std::uint32_t pool, std::uint64_t bytes,
                                 std::uint32_t *budget);
    static void          gave_to(void *account, std::uint32_t budget, std::uint64_t bytes);

    const D3dRuntime  &runtime_;
    const AvVramGate  &inner_;
    AvVramGate         abi_;
    mutable std::mutex lock_;
    bool               chosen_;
    std::uint32_t      chosen_budget_;
    std::vector<Take>  takes_;
    std::vector<Give>  gives_;
    std::uint64_t      taken_[LeaseRecord::kinds];
    std::uint64_t      given_[LeaseRecord::kinds];
};

}

#endif
