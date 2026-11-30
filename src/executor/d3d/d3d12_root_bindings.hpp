#ifndef AV_D3D12_ROOT_BINDINGS_HPP
#define AV_D3D12_ROOT_BINDINGS_HPP

#include "core/support/keyed_slots.hpp"
#include "core/support/status.hpp"
#include "executor/d3d/d3d12_root_layout.hpp"

#include <stdint.h>

namespace av {

class BlockSource;

class D3d12RootBindings {
public:
    explicit D3d12RootBindings(BlockSource &blocks);
    D3d12RootBindings(const D3d12RootBindings &) = delete;
    D3d12RootBindings &operator=(const D3d12RootBindings &) = delete;

    [[nodiscard]] Status   bind(uint32_t list, uint32_t compute, const D3d12RootLayout &layout);
    [[nodiscard]] Status   inherit(uint32_t list, uint32_t bundle);
    const D3d12RootLayout *bound(uint32_t list, uint32_t compute) const;
    void                   forget(uint32_t list);
    void                   clear();
    uint32_t               lists() const;

    bool invariants_hold() const;

private:
    static constexpr uint32_t pipelines = 2u;

    struct Bound {
        D3d12RootLayout layouts_[pipelines];
        bool            held_[pipelines];
    };

    KeyedSlots<uint32_t, Bound> lists_;
};

}

#endif
