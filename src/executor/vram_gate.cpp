#include "executor/vram_gate.hpp"

#include "core/log/log_line.hpp"
#include "core/platform/thread_lock_hold.hpp"
#include "core/trace/function_scope.hpp"
#include "executor/host_apis.hpp"
#include "executor/byte_ledger.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/memory_budget_rule.hpp"
#include "executor/vram_ledger.hpp"

#include <string.h>

namespace av {

GateAccount::GateAccount(ByteLedger &vram_ledger, ByteLedger *host_ledger, uint32_t gpu, const MemoryBudgetRule &rule,
                         DriverLog &lines)
    : vram_(vram_ledger), host_(), gpu_(gpu), rule_(rule), lines_(lines), wanted_(false), refused_(false)
{
    AV_SCOPE("GateAccount::GateAccount");
    host_.bind(host_ledger);
}

VramAccount &GateAccount::vram()
{
    AV_SCOPE("GateAccount::vram");
    return vram_;
}

VramAccount &GateAccount::host()
{
    AV_SCOPE("GateAccount::host");
    return host_;
}

VramAccount &GateAccount::of(LeaseRecord::Kind kind)
{
    AV_SCOPE("GateAccount::of");
    return kind == LeaseRecord::Kind::host ? host_ : vram_;
}

bool GateAccount::take_as(uint32_t type, uint32_t pool, uint64_t bytes, uint32_t &budget)
{
    AV_SCOPE("GateAccount::take_as");
    if (pool != static_cast<uint32_t>(MemoryBudgetRule::Pool::system) &&
        pool != static_cast<uint32_t>(MemoryBudgetRule::Pool::video)) {
        budget = LeaseRecord::kinds;
        refuse("a take for memory pool ", pool);
        return false;
    }
    LeaseRecord::Kind kind = LeaseRecord::Kind::host;
    if (!rule_.budget(type, static_cast<MemoryBudgetRule::Pool>(pool), kind)) {
        budget = LeaseRecord::kinds;
        refuse("a take for memory type ", type);
        return false;
    }
    budget = static_cast<uint32_t>(kind);
    return of(kind).take(bytes);
}

void GateAccount::give_to(uint32_t budget, uint64_t bytes)
{
    AV_SCOPE("GateAccount::give_to");
    if (budget < LeaseRecord::kinds) of(static_cast<LeaseRecord::Kind>(budget)).give(bytes);
    else refuse("a give to budget ", budget);
}

void GateAccount::refuse(const char *what, uint32_t value)
{
    AV_SCOPE("GateAccount::refuse");
    if (__atomic_exchange_n(&refused_, true, __ATOMIC_ACQ_REL)) return;
    LogLine(lines_)
        .text("a device's memory account on GPU ")
        .number(gpu_)
        .text(" refused ")
        .text(what)
        .number(value)
        .text(": it names no budget; later refusals of this account are not logged")
        .write();
}

uint32_t GateAccount::gpu() const
{
    AV_SCOPE("GateAccount::gpu");
    return gpu_;
}

bool GateAccount::holds(const VramAccount *account) const
{
    AV_SCOPE("GateAccount::holds");
    return account == &vram_ || account == &host_;
}

bool GateAccount::charges(const ByteLedger &ledger) const
{
    AV_SCOPE("GateAccount::charges");
    return vram_.bound_to(&ledger) || host_.bound_to(&ledger);
}

void GateAccount::want_relief() const
{
    AV_SCOPE("GateAccount::want_relief");
    __atomic_store_n(&wanted_, true, __ATOMIC_RELEASE);
}

bool GateAccount::relief_wanted()
{
    AV_SCOPE("GateAccount::relief_wanted");
    return __atomic_load_n(&wanted_, __ATOMIC_ACQUIRE) && __atomic_exchange_n(&wanted_, false, __ATOMIC_ACQ_REL);
}

namespace {

constexpr uint32_t uuid_bytes = 16u;

void *gate_open(void *self, const uint8_t *gpu_uuid)
{
    AV_SCOPE("gate_open");
    return static_cast<VramGate *>(self)->open(gpu_uuid);
}

void gate_close(void *self, void *account)
{
    AV_SCOPE("gate_close");
    static_cast<VramGate *>(self)->close(static_cast<GateAccount *>(account));
}

int gate_take(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_take");
    return account == nullptr || static_cast<GateAccount *>(account)->vram().take(bytes) ? 1 : 0;
}

void gate_give(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_give");
    if (account != nullptr) static_cast<GateAccount *>(account)->vram().give(bytes);
}

uint64_t gate_free_bytes(void *account)
{
    AV_SCOPE("gate_free_bytes");
    return account != nullptr ? static_cast<GateAccount *>(account)->vram().free_bytes() : UINT64_MAX;
}

uint64_t gate_cap(void *account)
{
    AV_SCOPE("gate_cap");
    return account != nullptr ? static_cast<GateAccount *>(account)->vram().cap() : UINT64_MAX;
}

int gate_take_host(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_take_host");
    return account == nullptr || static_cast<GateAccount *>(account)->host().take(bytes) ? 1 : 0;
}

void gate_give_host(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_give_host");
    if (account != nullptr) static_cast<GateAccount *>(account)->host().give(bytes);
}

void gate_page_out(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_page_out");
    if (account != nullptr) static_cast<GateAccount *>(account)->vram().page_out(bytes);
}

int gate_page_in(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_page_in");
    return account == nullptr || static_cast<GateAccount *>(account)->vram().page_in(bytes) ? 1 : 0;
}

void gate_drop_paged(void *account, uint64_t bytes)
{
    AV_SCOPE("gate_drop_paged");
    if (account != nullptr) static_cast<GateAccount *>(account)->vram().drop_paged(bytes);
}

int gate_relief_wanted(void *account)
{
    AV_SCOPE("gate_relief_wanted");
    return account != nullptr && static_cast<GateAccount *>(account)->relief_wanted() ? 1 : 0;
}

int gate_take_as(void *account, uint32_t memory_type, uint32_t pool, uint64_t bytes, uint32_t *budget)
{
    AV_SCOPE("gate_take_as");
    uint32_t named = static_cast<uint32_t>(LeaseRecord::Kind::device);
    const bool taken = account == nullptr || static_cast<GateAccount *>(account)->take_as(memory_type, pool, bytes, named);
    if (budget != nullptr) *budget = named;
    return taken ? 1 : 0;
}

void gate_give_to(void *account, uint32_t budget, uint64_t bytes)
{
    AV_SCOPE("gate_give_to");
    if (account != nullptr) static_cast<GateAccount *>(account)->give_to(budget, bytes);
}

}

VramGate::VramGate(HostApis &apis, BlockSource &blocks, DriverLog &lines)
    : apis_(apis), lines_(lines), abi_{}, lock_(), accounts_(blocks), leaked_(0u), leaked_host_(0u)
{
    AV_SCOPE("VramGate::VramGate");
    abi_.size = sizeof(AvVramGate);
    abi_.self = this;
    abi_.open = gate_open;
    abi_.take = gate_take;
    abi_.give = gate_give;
    abi_.free_bytes = gate_free_bytes;
    abi_.cap = gate_cap;
    abi_.close = gate_close;
    abi_.take_host = gate_take_host;
    abi_.give_host = gate_give_host;
    abi_.relief_wanted = gate_relief_wanted;
    abi_.take_as = gate_take_as;
    abi_.give_to = gate_give_to;
    abi_.page_out = gate_page_out;
    abi_.page_in = gate_page_in;
    abi_.drop_paged = gate_drop_paged;
}

const AvVramGate &VramGate::abi() const
{
    AV_SCOPE("VramGate::abi");
    return abi_;
}

GateAccount *VramGate::open(const uint8_t *gpu_uuid)
{
    AV_SCOPE("VramGate::open");
    if (gpu_uuid == nullptr) return nullptr;
    VramLedger             *ledger = nullptr;
    const MemoryBudgetRule *rule = nullptr;
    uint32_t                gpu = 0u;
    for (uint32_t index = 0u; index < apis_.gpu_count() && ledger == nullptr; index++) {
        uint8_t uuid[uuid_bytes] = {};
        apis_.gpu_uuid(index, uuid);
        if (memcmp(uuid, gpu_uuid, uuid_bytes) != 0) continue;
        ledger = apis_.vram_ledger(index);
        rule = apis_.memory_rule(index);
        gpu = index;
    }
    if (ledger == nullptr) return nullptr;
    HostRamLedger *const host = apis_.host_ram_ledger();
    ledger->relieve_by(this);
    if (host != nullptr) host->relieve_by(this);
    const ThreadLockHold held(lock_);
    GateAccount *account = nullptr;
    return accounts_.create(account, *ledger, host, gpu, *rule, lines_) == Status::ok ? account : nullptr;
}

void VramGate::relieve(const ByteLedger &ledger, const VramAccount *taker)
{
    AV_SCOPE("VramGate::relieve");
    const ThreadLockHold held(lock_);
    accounts_.for_each([&ledger, taker](const GateAccount &account) {
        if (!account.holds(taker) && account.charges(ledger)) account.want_relief();
    });
}

void VramGate::close(GateAccount *account)
{
    AV_SCOPE("VramGate::close");
    if (account == nullptr) return;
    uint32_t gpu = 0u;
    uint64_t vram = 0u;
    uint64_t host = 0u;
    {
        const ThreadLockHold held(lock_);
        if (accounts_.find(account) == nullptr) return;
        gpu = account->gpu();
        vram = account->vram().close();
        host = account->host().close();
        leaked_ += vram;
        leaked_host_ += host;
        static_cast<void>(accounts_.destroy(account));
    }
    if (vram == 0u && host == 0u) return;
    LogLine(lines_)
        .text("a device's memory account on GPU ")
        .number(gpu)
        .text(" closed with bytes still charged: video memory ")
        .number(vram)
        .text(", host memory ")
        .number(host)
        .write();
}

uint32_t VramGate::live() const
{
    AV_SCOPE("VramGate::live");
    const ThreadLockHold held(lock_);
    return accounts_.live();
}

uint64_t VramGate::leaked() const
{
    AV_SCOPE("VramGate::leaked");
    const ThreadLockHold held(lock_);
    return leaked_;
}

uint64_t VramGate::leaked_host() const
{
    AV_SCOPE("VramGate::leaked_host");
    const ThreadLockHold held(lock_);
    return leaked_host_;
}

bool VramGate::invariants_hold() const
{
    AV_SCOPE("VramGate::invariants_hold");
    const ThreadLockHold held(lock_);
    return accounts_.invariants_hold();
}

}
