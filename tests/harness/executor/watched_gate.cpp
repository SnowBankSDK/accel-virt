#include "harness/executor/watched_gate.hpp"

#include "executor/memory_budget_rule.hpp"
#include "executor/shim/d3d_runtime.hpp"
#include "executor/vram_gate.hpp"

#include <cstddef>

namespace av {

WatchedGate::WatchedGate(const D3dRuntime &runtime, const VramGate &gate)
    : runtime_(runtime), inner_(gate.abi()), abi_{}, lock_(), chosen_(false), chosen_budget_(0u), takes_(), gives_(),
      taken_{}, given_{}
{
    abi_.size = sizeof(AvVramGate);
    abi_.self = this;
    abi_.open = opened;
    abi_.take = took;
    abi_.give = gave;
    abi_.close = closed;
    abi_.free_bytes = free_bytes;
    abi_.cap = cap;
    abi_.take_host = took_host;
    abi_.give_host = gave_host;
    abi_.relief_wanted = relief_wanted;
    abi_.take_as = took_as;
    abi_.give_to = gave_to;
    runtime_.give_vram_gate(abi_);
}

WatchedGate::~WatchedGate() { runtime_.give_vram_gate(inner_); }

void WatchedGate::answer(LeaseRecord::Kind system_memory)
{
    const std::lock_guard<std::mutex> held(lock_);
    chosen_ = true;
    chosen_budget_ = static_cast<std::uint32_t>(system_memory);
}

void WatchedGate::name_no_budget()
{
    const std::lock_guard<std::mutex> held(lock_);
    chosen_ = true;
    chosen_budget_ = LeaseRecord::kinds;
}

void WatchedGate::drop_take_as_and_give_to() { abi_.size = offsetof(AvVramGate, take_as); }

bool WatchedGate::system_pool(std::uint32_t pool)
{
    return pool == static_cast<std::uint32_t>(MemoryBudgetRule::Pool::system);
}

std::vector<WatchedGate::Take> WatchedGate::takes() const
{
    const std::lock_guard<std::mutex> held(lock_);
    return takes_;
}

std::vector<WatchedGate::Give> WatchedGate::gives() const
{
    const std::lock_guard<std::mutex> held(lock_);
    return gives_;
}

std::uint64_t WatchedGate::taken(LeaseRecord::Kind budget) const
{
    const std::lock_guard<std::mutex> held(lock_);
    return taken_[static_cast<std::uint32_t>(budget)];
}

std::uint64_t WatchedGate::given(LeaseRecord::Kind budget) const
{
    const std::lock_guard<std::mutex> held(lock_);
    return given_[static_cast<std::uint32_t>(budget)];
}

void *WatchedGate::opened(void *self, const std::uint8_t *gpu_uuid)
{
    WatchedGate &gate = *static_cast<WatchedGate *>(self);
    void *const  inner = gate.inner_.open(gate.inner_.self, gpu_uuid);
    return inner != nullptr ? new Account{&gate, inner} : nullptr;
}

void WatchedGate::closed(void *, void *account)
{
    Account *const held = static_cast<Account *>(account);
    if (held == nullptr) return;
    held->gate->inner_.close(held->gate->inner_.self, held->inner);
    delete held;
}

int WatchedGate::took(void *account, std::uint64_t bytes)
{
    Account &held = *static_cast<Account *>(account);
    return held.gate->inner_.take(held.inner, bytes);
}

void WatchedGate::gave(void *account, std::uint64_t bytes)
{
    Account &held = *static_cast<Account *>(account);
    held.gate->inner_.give(held.inner, bytes);
}

int WatchedGate::took_host(void *account, std::uint64_t bytes)
{
    Account &held = *static_cast<Account *>(account);
    return held.gate->inner_.take_host(held.inner, bytes);
}

void WatchedGate::gave_host(void *account, std::uint64_t bytes)
{
    Account &held = *static_cast<Account *>(account);
    held.gate->inner_.give_host(held.inner, bytes);
}

std::uint64_t WatchedGate::free_bytes(void *account)
{
    Account &held = *static_cast<Account *>(account);
    return held.gate->inner_.free_bytes(held.inner);
}

std::uint64_t WatchedGate::cap(void *account)
{
    Account &held = *static_cast<Account *>(account);
    return held.gate->inner_.cap(held.inner);
}

int WatchedGate::relief_wanted(void *account)
{
    Account &held = *static_cast<Account *>(account);
    return held.gate->inner_.relief_wanted(held.inner);
}

int WatchedGate::took_as(void *account, std::uint32_t type, std::uint32_t pool, std::uint64_t bytes,
                         std::uint32_t *budget)
{
    Account     &held = *static_cast<Account *>(account);
    WatchedGate &gate = *held.gate;
    bool          chosen = false;
    std::uint32_t answer = 0u;
    {
        const std::lock_guard<std::mutex> locked(gate.lock_);
        chosen = gate.chosen_ && system_pool(pool);
        answer = gate.chosen_budget_;
    }
    int taken = 0;
    if (!chosen) taken = gate.inner_.take_as(held.inner, type, pool, bytes, &answer);
    else if (answer == static_cast<std::uint32_t>(LeaseRecord::Kind::host)) taken = gate.inner_.take_host(held.inner, bytes);
    else if (answer == static_cast<std::uint32_t>(LeaseRecord::Kind::device)) taken = gate.inner_.take(held.inner, bytes);
    *budget = answer;
    const std::lock_guard<std::mutex> locked(gate.lock_);
    gate.takes_.push_back({type, pool, bytes, answer, taken != 0});
    if (taken != 0 && answer < LeaseRecord::kinds) gate.taken_[answer] += bytes;
    return taken;
}

void WatchedGate::gave_to(void *account, std::uint32_t budget, std::uint64_t bytes)
{
    Account     &held = *static_cast<Account *>(account);
    WatchedGate &gate = *held.gate;
    gate.inner_.give_to(held.inner, budget, bytes);
    const std::lock_guard<std::mutex> locked(gate.lock_);
    gate.gives_.push_back({budget, bytes});
    if (budget < LeaseRecord::kinds) gate.given_[budget] += bytes;
}

}
