#ifndef AV_HOST_RAM_LEDGER_HPP
#define AV_HOST_RAM_LEDGER_HPP

#include "executor/byte_ledger.hpp"

#include <stdint.h>

namespace av {

class HostMemoryGauge;

class HostRamLedger final : public ByteLedger {
public:
    static constexpr uint64_t refresh_ms = 100u;
    static constexpr uint64_t relieve_ms = 1000u;

    HostRamLedger();

    [[nodiscard]] bool take(uint64_t bytes) override;
    [[nodiscard]] bool take_session(uint64_t bytes) override;
    [[nodiscard]] bool take_video(uint64_t bytes);
    void               give(uint64_t bytes) override;
    void               hold(uint64_t bytes) override;
    uint64_t           admissible() const override;
    uint64_t           admissible_video() const;
    void               note_video(uint64_t bytes);
    void               drop_video(uint64_t bytes);
    uint64_t           video() const;

    void     budget(uint64_t bytes);
    uint64_t budget() const;
    void     watch(HostMemoryGauge *gauge);
    void     floor(uint64_t bytes);
    uint64_t floor() const;
    uint64_t available() const;
    uint64_t swap_room();
    uint64_t credit() const;
    uint64_t tight_refusals() const;
    uint64_t unseen() const;

private:
    static constexpr uint64_t never = UINT64_MAX;
    static constexpr uint64_t unread = UINT64_MAX - 1u;
    static constexpr uint64_t largest = UINT64_MAX - 2u;

    bool admit(uint64_t bytes, uint64_t above);
    bool take_above(uint64_t bytes, uint64_t above);
    void read_first(uint64_t now);
    void refresh();
    void relieve();
    void     restore(uint64_t bytes);
    uint64_t spend(uint64_t bytes);
    uint64_t staging_kept() const;

    uint64_t         budget_;
    HostMemoryGauge *gauge_;
    uint64_t         floor_;
    uint64_t         stamp_;
    uint64_t         available_;
    uint64_t         seen_;
    uint64_t         credit_;
    uint64_t         unseen_;
    uint64_t         relieved_;
    uint64_t         tight_refusals_;
    uint64_t         video_;
};

}

#endif
