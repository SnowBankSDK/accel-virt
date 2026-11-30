#include "executor/d3d/d3d12_root_bindings.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

D3d12RootBindings::D3d12RootBindings(BlockSource &blocks) : lists_(blocks, Pool::paged)
{
    AV_SCOPE("D3d12RootBindings::D3d12RootBindings");
}

Status D3d12RootBindings::bind(uint32_t list, uint32_t compute, const D3d12RootLayout &layout)
{
    AV_SCOPE("D3d12RootBindings::bind");
    const uint32_t pipeline = compute != 0u ? 1u : 0u;
    Bound *const   found = lists_.find(list);
    if (found != nullptr) {
        found->layouts_[pipeline] = layout;
        found->held_[pipeline] = true;
        return Status::ok;
    }
    Bound made = {};
    made.layouts_[pipeline] = layout;
    made.held_[pipeline] = true;
    uint32_t slot = 0u;
    return lists_.insert(list, made, slot);
}

Status D3d12RootBindings::inherit(uint32_t list, uint32_t bundle)
{
    AV_SCOPE("D3d12RootBindings::inherit");
    const Bound *const played = lists_.find(bundle);
    if (played == nullptr) return Status::ok;
    const Bound copied = *played;
    for (uint32_t pipeline = 0u; pipeline < pipelines; pipeline++) {
        if (!copied.held_[pipeline]) continue;
        const Status kept = bind(list, pipeline, copied.layouts_[pipeline]);
        if (kept != Status::ok) return kept;
    }
    return Status::ok;
}

const D3d12RootLayout *D3d12RootBindings::bound(uint32_t list, uint32_t compute) const
{
    AV_SCOPE("D3d12RootBindings::bound");
    const uint32_t     pipeline = compute != 0u ? 1u : 0u;
    const Bound *const found = lists_.find(list);
    return found != nullptr && found->held_[pipeline] ? &found->layouts_[pipeline] : nullptr;
}

void D3d12RootBindings::forget(uint32_t list)
{
    AV_SCOPE("D3d12RootBindings::forget");
    static_cast<void>(lists_.erase(list));
}

void D3d12RootBindings::clear()
{
    AV_SCOPE("D3d12RootBindings::clear");
    lists_.clear();
}

uint32_t D3d12RootBindings::lists() const
{
    AV_SCOPE("D3d12RootBindings::lists");
    return lists_.count();
}

bool D3d12RootBindings::invariants_hold() const
{
    AV_SCOPE("D3d12RootBindings::invariants_hold");
    bool empty = false;
    lists_.for_each([&empty](uint32_t, const Bound &entry) { empty = empty || (!entry.held_[0] && !entry.held_[1]); });
    return lists_.invariants_hold() && !empty;
}

}
