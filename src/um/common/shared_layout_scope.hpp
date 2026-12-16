#ifndef AV_UM_SHARED_LAYOUT_SCOPE_HPP
#define AV_UM_SHARED_LAYOUT_SCOPE_HPP

#include "icd/common/window_chains.hpp"

#include <stdint.h>

namespace av {

class SharedLayoutScope {
public:
    explicit SharedLayoutScope(icd::SlotStorage storage);
    ~SharedLayoutScope();
    SharedLayoutScope(const SharedLayoutScope &) = delete;
    SharedLayoutScope &operator=(const SharedLayoutScope &) = delete;

private:
    using Withdraw = void (*)();

    void ask(void *module, icd::SlotStorage storage);

    static constexpr uint32_t max_asked = 8u;

    Withdraw withdraw_[max_asked];
    uint32_t asked_;
};

}

#endif
