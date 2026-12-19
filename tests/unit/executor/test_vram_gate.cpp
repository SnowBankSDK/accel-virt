#include "core/log/driver_log.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/memory_budget_rule.hpp"
#include "executor/vram_account.hpp"
#include "executor/vram_gate.hpp"
#include "executor/vram_ledger.hpp"
#include "harness/executor/gpu_memory_tables.hpp"
#include "harness/executor/mock_host_apis.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/icd/recording_log.hpp"
#include "harness/platform/failing_blocks.hpp"

#include <cstdint>

using av::VramGate;

namespace {

constexpr std::uint64_t gib = 1ull << 30;

const std::uint8_t card[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
const std::uint8_t other[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};

struct Rig {
    Rig() : apis(), blocks(), sink(), lines(sink, "gate: "), gate(apis, blocks, lines)
    { apis.add_gpu(card, 1u);
      apis.ledger().learn(16 * gib);
      apis.host_ram().budget(10 * gib); }

    av::MockHostApis  apis;
    av::FailingBlocks blocks;
    av::RecordingLog  sink;
    av::DriverLog     lines;
    VramGate          gate;
};

struct AccountRig {
    AccountRig() : rule(), sink(), lines(sink, "gate: ") {}

    av::MemoryBudgetRule rule;
    av::RecordingLog     sink;
    av::DriverLog        lines;
};

struct GateReadingLog final : av::LogSink {
    GateReadingLog() : gate(nullptr), live(UINT32_MAX) {}

    void write(const char *) override { live = gate->live(); }

    const VramGate *gate;
    std::uint32_t   live;
};

}

TEST(vram_gate, the_table_tells_the_embedder_its_size_and_every_callback)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  CHECK_EQ(abi.size, sizeof(AvVramGate));
  CHECK(abi.self == &rig.gate);
  CHECK(abi.open != nullptr && abi.take != nullptr && abi.give != nullptr && abi.close != nullptr);
  CHECK(abi.free_bytes != nullptr && abi.cap != nullptr);
  CHECK(abi.take_host != nullptr && abi.give_host != nullptr && abi.relief_wanted != nullptr);
  CHECK(abi.take_as != nullptr && abi.give_to != nullptr);
  CHECK(abi.page_out != nullptr && abi.page_in != nullptr && abi.drop_paged != nullptr); }

TEST(vram_gate, evicted_bytes_leave_a_holders_video_memory_and_come_back_or_are_dropped)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const holder = abi.open(abi.self, card);
  CHECK_EQ(abi.take(holder, 2 * gib), 1);
  const std::uint64_t free_before = abi.free_bytes(holder);
  abi.page_out(holder, 2 * gib);
  CHECK_EQ(abi.free_bytes(holder), free_before + 2 * gib);
  CHECK_EQ(abi.page_in(holder, 2 * gib), 1);
  CHECK_EQ(abi.free_bytes(holder), free_before);
  abi.page_out(holder, 2 * gib);
  abi.drop_paged(holder, 2 * gib);
  abi.page_out(nullptr, 1u);
  abi.drop_paged(nullptr, 1u);
  CHECK_EQ(abi.page_in(nullptr, 1u), 1);
  abi.close(abi.self, holder); }

TEST(vram_gate, an_account_opens_for_a_known_card_and_not_for_an_unknown_one)
{ Rig rig;
  CHECK(rig.gate.abi().open(rig.gate.abi().self, card) != nullptr);
  CHECK(rig.gate.abi().open(rig.gate.abi().self, other) == nullptr);
  CHECK(rig.gate.abi().open(rig.gate.abi().self, nullptr) == nullptr);
  CHECK_EQ(rig.gate.live(), 1u); }

TEST(vram_gate, takes_through_the_table_are_refused_past_the_cap_with_a_zero_answer)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  CHECK_EQ(abi.take(account, 10 * gib), 1);
  CHECK_EQ(abi.take(account, 5 * gib), 0);
  CHECK_EQ(abi.cap(account), 14 * gib);
  CHECK_EQ(abi.free_bytes(account), 4 * gib);
  abi.give(account, 10 * gib);
  CHECK_EQ(abi.take(account, 14 * gib), 1);
  CHECK_EQ(rig.apis.ledger().used(), 14 * gib); }

TEST(vram_gate, a_missing_account_means_no_cap_for_that_device)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  CHECK_EQ(abi.take(nullptr, 1000 * gib), 1);
  abi.give(nullptr, gib);
  CHECK_EQ(abi.cap(nullptr), UINT64_MAX);
  CHECK_EQ(abi.free_bytes(nullptr), UINT64_MAX); }

TEST(vram_gate, closing_an_account_returns_what_its_device_leaked_to_the_card)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  void *const peer = abi.open(abi.self, card);
  CHECK_EQ(abi.take(account, 6 * gib), 1);
  CHECK_EQ(abi.take(peer, 6 * gib), 1);
  abi.close(abi.self, account);
  CHECK_EQ(rig.gate.live(), 1u);
  CHECK_EQ(rig.gate.leaked(), 6 * gib);
  CHECK_EQ(rig.apis.ledger().used(), 6 * gib);
  CHECK_EQ(abi.take(peer, 8 * gib), 1);
  CHECK(rig.gate.invariants_hold()); }

TEST(vram_gate, an_account_closed_with_bytes_still_charged_is_logged_with_its_gpu_and_both_amounts_and_a_clean_one_is_not)
{ Rig rig;
  rig.apis.add_gpu(other, 1u);
  const AvVramGate &abi = rig.gate.abi();
  void *const clean = abi.open(abi.self, card);
  CHECK_EQ(abi.take(clean, gib), 1);
  CHECK_EQ(abi.take_host(clean, gib), 1);
  abi.give(clean, gib);
  abi.give_host(clean, gib);
  abi.close(abi.self, clean);
  CHECK_EQ(rig.sink.lines(), 0u);
  void *const card_only = abi.open(abi.self, card);
  CHECK_EQ(abi.take(card_only, 3 * gib), 1);
  abi.close(abi.self, card_only);
  void *const host_only = abi.open(abi.self, other);
  CHECK_EQ(abi.take_host(host_only, 2 * gib), 1);
  abi.close(abi.self, host_only);
  CHECK_EQ(rig.sink.lines(), 2u);
  CHECK_EQ(rig.sink.holding("gate: a device's memory account on GPU 0 closed with bytes still charged: video memory 3221225472, host memory 0"), 1u);
  CHECK_EQ(rig.sink.holding("gate: a device's memory account on GPU 1 closed with bytes still charged: video memory 0, host memory 2147483648"), 1u); }

TEST(vram_gate, the_line_for_an_account_closed_with_bytes_still_charged_is_written_after_the_gate_lets_go_of_its_lock)
{ av::MockHostApis apis;
  av::FailingBlocks blocks;
  GateReadingLog    sink;
  av::DriverLog     lines(sink, "gate: ");
  VramGate          gate(apis, blocks, lines);
  sink.gate = &gate;
  apis.add_gpu(card, 1u);
  apis.ledger().learn(16 * gib);
  const AvVramGate &abi = gate.abi();
  void *const account = abi.open(abi.self, card);
  CHECK_EQ(abi.take(account, gib), 1);
  abi.close(abi.self, account);
  CHECK_EQ(sink.live, 0u); }

TEST(vram_gate, closing_an_account_twice_or_a_stranger_changes_nothing)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  CHECK_EQ(abi.take(account, gib), 1);
  abi.close(abi.self, account);
  abi.close(abi.self, account);
  int stranger = 0;
  abi.close(abi.self, &stranger);
  abi.close(abi.self, nullptr);
  CHECK_EQ(rig.gate.leaked(), gib);
  CHECK_EQ(rig.gate.live(), 0u);
  CHECK_EQ(rig.sink.lines(), 1u); }

TEST(vram_gate, an_account_that_cannot_be_recorded_is_no_account_and_leaves_the_books_clean)
{ Rig rig;
  rig.blocks.fail_from(rig.blocks.requests() + 1u);
  CHECK(rig.gate.abi().open(rig.gate.abi().self, card) == nullptr);
  CHECK_EQ(rig.gate.live(), 0u);
  CHECK(rig.gate.invariants_hold()); }

TEST(vram_gate, host_takes_through_the_table_come_from_the_vms_ledger_and_are_refused_past_the_budget)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  CHECK_EQ(abi.take_host(account, 6 * gib), 1);
  CHECK_EQ(abi.take_host(account, 5 * gib), 0);
  CHECK_EQ(rig.apis.host_ram().used(), 6 * gib);
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  abi.give_host(account, 6 * gib);
  CHECK_EQ(abi.take_host(account, 10 * gib), 1);
  CHECK_EQ(abi.take(account, 10 * gib), 1);
  CHECK_EQ(rig.apis.ledger().used(), 10 * gib); }

TEST(vram_gate, one_vm_budget_is_shared_by_the_accounts_of_every_device)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const dxvk = abi.open(abi.self, card);
  void *const vkd3d = abi.open(abi.self, card);
  CHECK_EQ(abi.take_host(dxvk, 6 * gib), 1);
  CHECK_EQ(abi.take_host(vkd3d, 5 * gib), 0);
  CHECK_EQ(abi.take_host(vkd3d, 4 * gib), 1);
  CHECK_EQ(abi.take_host(dxvk, 1u), 0u); }

TEST(vram_gate, a_missing_account_means_no_host_budget_for_that_device)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  CHECK_EQ(abi.take_host(nullptr, 1000 * gib), 1);
  abi.give_host(nullptr, gib);
  CHECK_EQ(rig.apis.host_ram().used(), 0u); }

TEST(vram_gate, closing_an_account_returns_the_host_ram_its_device_leaked)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  void *const peer = abi.open(abi.self, card);
  CHECK_EQ(abi.take_host(account, 6 * gib), 1);
  CHECK_EQ(abi.take_host(peer, 2 * gib), 1);
  abi.close(abi.self, account);
  CHECK_EQ(rig.gate.leaked_host(), 6 * gib);
  CHECK_EQ(rig.gate.leaked(), 0u);
  CHECK_EQ(rig.apis.host_ram().used(), 2 * gib);
  CHECK(rig.gate.invariants_hold()); }

TEST(gate_account, holds_one_account_for_the_card_and_one_for_the_vms_host_ram)
{ AccountRig made;
  av::VramLedger vram;
  av::HostRamLedger host;
  vram.learn(16 * gib);
  host.budget(4 * gib);
  av::GateAccount account(vram, &host, 0u, made.rule, made.lines);
  CHECK(account.vram().take(5 * gib));
  CHECK(account.host().take(3 * gib));
  CHECK_EQ(vram.used(), 5 * gib);
  CHECK_EQ(host.used(), 3 * gib);
  CHECK_EQ(account.vram().close(), 5 * gib);
  CHECK_EQ(account.host().close(), 3 * gib);
  CHECK_EQ(host.used(), 0u); }

TEST(gate_account, with_no_host_ledger_the_host_side_takes_everything)
{ AccountRig made;
  av::VramLedger vram;
  av::GateAccount account(vram, nullptr, 0u, made.rule, made.lines);
  CHECK(!account.host().bound());
  CHECK(account.host().take(1000 * gib)); }

TEST(vram_gate_relief, a_refused_take_asks_every_other_holder_of_that_card_once_and_calls_none_of_them)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const holder = abi.open(abi.self, card);
  void *const second = abi.open(abi.self, card);
  CHECK_EQ(abi.take(holder, 8 * gib), 1);
  CHECK_EQ(abi.relief_wanted(holder), 0);
  av::VramAccount backend(rig.apis.ledger());
  CHECK(backend.take(gib));
  CHECK_EQ(abi.relief_wanted(holder), 0);
  const std::uint64_t used = rig.apis.ledger().used();
  CHECK(!backend.take(64 * gib));
  CHECK_EQ(rig.apis.ledger().used(), used);
  CHECK_EQ(abi.relief_wanted(holder), 1);
  CHECK_EQ(abi.relief_wanted(holder), 0);
  CHECK_EQ(abi.relief_wanted(second), 1);
  CHECK_EQ(abi.relief_wanted(nullptr), 0);
  abi.give(holder, 8 * gib);
  CHECK(backend.take(8 * gib));
  abi.close(abi.self, second);
  abi.close(abi.self, holder); }

TEST(vram_gate_relief, the_holder_that_is_taking_is_not_asked)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const holder = abi.open(abi.self, card);
  CHECK_EQ(abi.take(holder, 14 * gib), 1);
  CHECK_EQ(abi.take(holder, 4 * gib), 0);
  CHECK_EQ(abi.relief_wanted(holder), 0);
  abi.close(abi.self, holder); }

TEST(vram_gate_relief, a_host_ram_refusal_asks_the_holders_that_charge_host_ram)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  void *const holder = abi.open(abi.self, card);
  CHECK_EQ(abi.take_host(holder, 6 * gib), 1);
  av::VramAccount session(rig.apis.host_ram());
  CHECK(!session.take(5 * gib));
  CHECK_EQ(abi.relief_wanted(holder), 1);
  abi.give_host(holder, 6 * gib);
  CHECK(session.take(8 * gib));
  CHECK_EQ(rig.apis.host_ram().used(), 8 * gib);
  abi.close(abi.self, holder); }

TEST(gate_account, it_charges_only_the_card_and_host_ledgers_it_was_opened_on)
{ AccountRig made;
  av::VramLedger vram;
  av::VramLedger stranger;
  av::HostRamLedger host;
  av::GateAccount account(vram, &host, 0u, made.rule, made.lines);
  CHECK(account.charges(vram));
  CHECK(account.charges(host));
  CHECK(!account.charges(stranger));
  av::GateAccount card_only(vram, nullptr, 0u, made.rule, made.lines);
  CHECK(card_only.charges(vram));
  CHECK(!card_only.charges(host)); }

TEST(gate_account, a_wanted_relief_is_reported_once_however_often_it_was_asked_for)
{ AccountRig made;
  av::VramLedger vram;
  av::GateAccount account(vram, nullptr, 0u, made.rule, made.lines);
  CHECK(!account.relief_wanted());
  account.want_relief();
  account.want_relief();
  CHECK(account.relief_wanted());
  CHECK(!account.relief_wanted()); }

TEST(vram_gate_relief, opening_an_account_makes_the_gate_the_relief_of_the_card_and_host_ledgers)
{ Rig rig;
  CHECK(rig.apis.ledger().relief() == nullptr);
  void *const account = rig.gate.abi().open(rig.gate.abi().self, card);
  CHECK(rig.apis.ledger().relief() == &rig.gate);
  CHECK(rig.apis.host_ram().relief() == &rig.gate);
  rig.gate.abi().close(rig.gate.abi().self, account); }

TEST(vram_gate_relief, relieving_a_ledger_asks_the_accounts_charging_it_except_the_taker)
{ Rig rig;
  av::GateAccount *const taker = rig.gate.open(card);
  av::GateAccount *const holder = rig.gate.open(card);
  av::VramLedger stranger;
  rig.gate.relieve(stranger, nullptr);
  CHECK(!taker->relief_wanted());
  CHECK(!holder->relief_wanted());
  rig.gate.relieve(rig.apis.ledger(), &taker->vram());
  CHECK(!taker->relief_wanted());
  CHECK(holder->relief_wanted());
  rig.gate.relieve(rig.apis.host_ram(), &holder->host());
  CHECK(taker->relief_wanted());
  CHECK(!holder->relief_wanted());
  rig.gate.close(holder);
  rig.gate.close(taker); }

namespace {

constexpr std::uint32_t system_pool = static_cast<std::uint32_t>(av::MemoryBudgetRule::Pool::system);
constexpr std::uint32_t video_pool = static_cast<std::uint32_t>(av::MemoryBudgetRule::Pool::video);
constexpr std::uint32_t video_budget = static_cast<std::uint32_t>(av::LeaseRecord::Kind::device);
constexpr std::uint32_t host_budget = static_cast<std::uint32_t>(av::LeaseRecord::Kind::host);

}

TEST(vram_gate, take_as_charges_the_ledger_of_the_budget_it_names_and_give_to_that_budget_gives_it_back)
{ Rig rig;
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  std::uint32_t budget = 7u;
  CHECK_EQ(abi.take_as(account, 0u, system_pool, 3 * gib, &budget), 1);
  CHECK_EQ(budget, host_budget);
  CHECK_EQ(rig.apis.host_ram().used(), 3 * gib);
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  budget = 7u;
  CHECK_EQ(abi.take_as(account, 0u, video_pool, 5 * gib, &budget), 1);
  CHECK_EQ(budget, video_budget);
  CHECK_EQ(rig.apis.ledger().used(), 5 * gib);
  CHECK_EQ(rig.apis.host_ram().used(), 3 * gib);
  abi.give_to(account, host_budget, 3 * gib);
  CHECK_EQ(rig.apis.host_ram().used(), 0u);
  abi.give_to(account, video_budget, 5 * gib);
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  abi.close(abi.self, account);
  CHECK_EQ(rig.gate.leaked() + rig.gate.leaked_host(), 0u); }

TEST(vram_gate, a_take_as_past_its_budget_names_that_budget_and_charges_nothing)
{ Rig rig;
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  std::uint32_t budget = video_budget;
  CHECK_EQ(abi.take_as(account, 0u, system_pool, 11 * gib, &budget), 0);
  CHECK_EQ(budget, host_budget);
  budget = host_budget;
  CHECK_EQ(abi.take_as(account, 0u, video_pool, 17 * gib, &budget), 0);
  CHECK_EQ(budget, video_budget);
  CHECK_EQ(rig.apis.host_ram().used(), 0u);
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  abi.close(abi.self, account); }

TEST(vram_gate, each_account_answers_by_the_rule_of_its_own_gpu)
{ Rig rig;
  rig.apis.add_gpu(other, 1u);
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  rig.apis.learn_memory(1u, av::GpuMemoryTables::integrated_with_system_heap());
  const AvVramGate &abi = rig.gate.abi();
  void *const single_heap = abi.open(abi.self, card);
  void *const system_heap = abi.open(abi.self, other);
  std::uint32_t budget = video_budget;
  CHECK_EQ(abi.take_as(single_heap, 0u, system_pool, gib, &budget), 1);
  CHECK_EQ(budget, host_budget);
  budget = host_budget;
  CHECK_EQ(abi.take_as(system_heap, 0u, system_pool, gib, &budget), 1);
  CHECK_EQ(budget, video_budget);
  abi.give_to(single_heap, host_budget, gib);
  abi.give_to(system_heap, video_budget, gib);
  abi.close(abi.self, system_heap);
  abi.close(abi.self, single_heap);
  CHECK_EQ(rig.gate.leaked() + rig.gate.leaked_host(), 0u); }

TEST(vram_gate, take_as_answers_what_the_rule_of_the_gpu_answers_for_every_type_and_pool)
{ const VkPhysicalDeviceMemoryProperties tables[5] = {
      av::GpuMemoryTables::lavapipe(), av::GpuMemoryTables::one_heap_four_types(),
      av::GpuMemoryTables::integrated_with_system_heap(), av::GpuMemoryTables::discrete(),
      av::GpuMemoryTables::discrete_resizable_bar()};
  for (const VkPhysicalDeviceMemoryProperties &table : tables) {
      Rig rig;
      rig.apis.learn_memory(0u, table);
      av::MemoryBudgetRule rule;
      rule.learn(table);
      const AvVramGate &abi = rig.gate.abi();
      void *const account = abi.open(abi.self, card);
      const std::uint32_t pools[2] = {system_pool, video_pool};
      for (std::uint32_t type = 0u; type < table.memoryTypeCount; type++)
          for (const std::uint32_t pool : pools) {
              av::LeaseRecord::Kind kind = av::LeaseRecord::Kind::host;
              CHECK(rule.budget(type, static_cast<av::MemoryBudgetRule::Pool>(pool), kind));
              std::uint32_t budget = 7u;
              CHECK_EQ(abi.take_as(account, type, pool, gib, &budget), 1);
              CHECK_EQ(budget, static_cast<std::uint32_t>(kind));
              abi.give_to(account, budget, gib);
          }
      CHECK_EQ(rig.apis.ledger().used(), 0u);
      CHECK_EQ(rig.apis.host_ram().used(), 0u);
      abi.close(abi.self, account);
  } }

TEST(vram_gate, a_take_as_for_a_pool_that_names_no_budget_is_refused_charges_nothing_and_is_logged_once)
{ Rig rig;
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  const std::uint32_t refused[2] = {0u, 3u};
  for (const std::uint32_t pool : refused) {
      std::uint32_t budget = video_budget;
      CHECK_EQ(abi.take_as(account, 0u, pool, gib, &budget), 0);
      CHECK_EQ(budget, av::LeaseRecord::kinds);
  }
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  CHECK_EQ(rig.apis.host_ram().used(), 0u);
  CHECK_EQ(rig.apis.ledger().refusals() + rig.apis.host_ram().refusals(), 0u);
  CHECK_EQ(rig.sink.lines(), 1u);
  CHECK_EQ(rig.sink.holding("gate: a device's memory account on GPU 0 refused a take for memory pool 0: it names no budget; later refusals of this account are not logged"), 1u);
  abi.close(abi.self, account); }

TEST(vram_gate, a_take_as_for_a_memory_type_the_gpu_does_not_have_is_refused_charges_neither_ledger_and_is_logged_once)
{ Rig rig;
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  const std::uint32_t pools[2] = {system_pool, video_pool};
  const std::uint32_t unknown[3] = {1u, 31u, UINT32_MAX};
  for (const std::uint32_t type : unknown)
      for (const std::uint32_t pool : pools) {
          std::uint32_t budget = host_budget;
          CHECK_EQ(abi.take_as(account, type, pool, gib, &budget), 0);
          CHECK_EQ(budget, av::LeaseRecord::kinds);
      }
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  CHECK_EQ(rig.apis.host_ram().used(), 0u);
  CHECK_EQ(rig.apis.ledger().refusals() + rig.apis.host_ram().refusals(), 0u);
  CHECK_EQ(rig.sink.lines(), 1u);
  CHECK_EQ(rig.sink.holding("gate: a device's memory account on GPU 0 refused a take for memory type 1: it names no budget; later refusals of this account are not logged"), 1u);
  std::uint32_t budget = 7u;
  CHECK_EQ(abi.take_as(account, 0u, system_pool, gib, &budget), 1);
  CHECK_EQ(budget, host_budget);
  abi.give_to(account, budget, gib);
  abi.close(abi.self, account);
  CHECK_EQ(rig.gate.leaked() + rig.gate.leaked_host(), 0u); }

TEST(vram_gate, a_give_to_a_budget_take_as_never_names_gives_nothing_back_and_is_logged_once)
{ Rig rig;
  rig.apis.learn_memory(0u, av::GpuMemoryTables::lavapipe());
  const AvVramGate &abi = rig.gate.abi();
  void *const account = abi.open(abi.self, card);
  std::uint32_t video = 7u, host = 7u;
  CHECK_EQ(abi.take_as(account, 0u, video_pool, gib, &video), 1);
  CHECK_EQ(abi.take_as(account, 0u, system_pool, gib, &host), 1);
  abi.give_to(account, av::LeaseRecord::kinds, gib);
  abi.give_to(account, UINT32_MAX, gib);
  CHECK_EQ(rig.apis.ledger().used(), gib);
  CHECK_EQ(rig.apis.host_ram().used(), gib);
  CHECK_EQ(rig.sink.lines(), 1u);
  CHECK_EQ(rig.sink.holding("gate: a device's memory account on GPU 0 refused a give to budget 2: it names no budget; later refusals of this account are not logged"), 1u);
  abi.give_to(account, video, gib);
  abi.give_to(account, host, gib);
  abi.close(abi.self, account);
  CHECK_EQ(rig.sink.lines(), 1u); }

TEST(vram_gate, a_missing_account_takes_as_video_memory_with_no_cap)
{ Rig rig;
  const AvVramGate &abi = rig.gate.abi();
  std::uint32_t budget = host_budget;
  CHECK_EQ(abi.take_as(nullptr, 0u, system_pool, 1000 * gib, &budget), 1);
  CHECK_EQ(budget, video_budget);
  CHECK_EQ(abi.take_as(nullptr, 0u, video_pool, gib, nullptr), 1);
  abi.give_to(nullptr, video_budget, gib);
  CHECK_EQ(rig.apis.ledger().used(), 0u);
  CHECK_EQ(rig.apis.host_ram().used(), 0u); }
