#ifndef AV_BYTE_LEDGER_HPP
#define AV_BYTE_LEDGER_HPP

#include <stdint.h>

namespace av {

class LedgerRelief;

class ByteLedger {
public:
    ByteLedger();
    ByteLedger(const ByteLedger &) = delete;
    ByteLedger &operator=(const ByteLedger &) = delete;

    [[nodiscard]] virtual bool take(uint64_t bytes);
    [[nodiscard]] virtual bool take_session(uint64_t bytes);
    virtual void       give(uint64_t bytes);
    virtual void       hold(uint64_t bytes);
    virtual void       paged_out(uint64_t bytes);
    virtual void       paged_back(uint64_t bytes);
    [[nodiscard]] bool reserve(uint64_t bytes);
    void               release(uint64_t bytes);
    void               spend_reserved(uint64_t bytes);
    void               refill_reserved(uint64_t bytes);
    void               pass(uint64_t bytes);
    void               recall(uint64_t bytes);
    void               relieve_by(LedgerRelief *relief);
    LedgerRelief      *relief() const;

    uint64_t         cap() const;
    virtual uint64_t advertised() const;
    virtual uint64_t admissible() const;
    uint64_t used() const;
    uint64_t reserved() const;
    uint64_t passing() const;
    uint64_t charged() const;
    uint64_t free_bytes() const;
    uint64_t refusals() const;

protected:
    ~ByteLedger() = default;

    void set_cap(uint64_t cap);
    void refuse();
    uint64_t claim_passing(uint64_t bytes);
    void     return_passing(uint64_t bytes);
    bool     layout_excess(uint64_t covered, uint64_t rest) const;

private:
    static constexpr uint64_t least_layout_excess = uint64_t{1} << 20u;
    static constexpr uint64_t layout_excess_share = 8u;

    void lessen_reserved(uint64_t bytes);

    uint64_t      cap_;
    uint64_t      used_;
    uint64_t      reserved_;
    uint64_t      passing_;
    uint64_t      refusals_;
    LedgerRelief *relief_;
};

}

#endif
