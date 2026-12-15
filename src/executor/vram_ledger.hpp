#ifndef AV_VRAM_LEDGER_HPP
#define AV_VRAM_LEDGER_HPP

#include "device/shim/posix_lock.hpp"
#include "executor/byte_ledger.hpp"
#include "proto/context/vram_policy.hpp"

#include <stdint.h>

namespace av {

class HostRamLedger;
class VramBudgetSource;

class VramLedger final : public ByteLedger {
public:
    VramLedger();

    [[nodiscard]] bool take(uint64_t bytes) override;
    [[nodiscard]] bool take_session(uint64_t bytes) override;
    void               give(uint64_t bytes) override;
    void               hold(uint64_t bytes) override;
    void               paged_out(uint64_t bytes) override;
    void               paged_back(uint64_t bytes) override;

    void learn(uint64_t total);
    void share_host_ram(HostRamLedger *host);
    void tell(uint64_t bytes);
    void spill_to(HostRamLedger *host);
    VramBudgetSource *follow(VramBudgetSource *source);
    void reserve_vram(uint32_t mib);

    uint64_t total() const;
    uint64_t advertised() const override;
    uint64_t admissible() const override;
    bool     shares_host_ram() const;
    uint64_t driver_budget() const;
    uint64_t driver_usage() const;
    uint64_t paged() const;
    uint64_t spilled() const;

    bool invariants_hold() const;

private:
    void     recompute();
    void     refresh();
    [[nodiscard]] bool take_past_passing(uint64_t bytes, bool session);
    bool     charge_host(uint64_t bytes, bool session);
    bool     settle_spill();
    uint64_t policy_cap() const;

    uint64_t   total_;
    uint64_t   told_;
    VramPolicy policy_;
    VramBudgetSource *source_;
    HostRamLedger    *host_;
    uint64_t   stamp_;
    uint64_t   driver_budget_;
    uint64_t   driver_usage_;
    HostRamLedger    *spill_;
    uint64_t   paged_;
    uint64_t   spilled_;
    mutable PosixLock paging_;
};

}

#endif
