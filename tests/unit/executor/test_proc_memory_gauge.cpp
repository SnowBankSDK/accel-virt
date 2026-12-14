#include "executor/host_memory_gauge.hpp"
#include "executor/host_ram_ledger.hpp"
#include "executor/proc_memory_gauge.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::ProcMemoryGauge;

TEST(proc_memory_gauge, the_host_answers_its_available_memory_from_a_file_kept_open_across_reads)
{ ProcMemoryGauge gauge;
  std::uint64_t   first = 0u;
  std::uint64_t   second = 0u;
  CHECK(gauge.available(first));
  CHECK(gauge.available(second));
  CHECK(first > 1ull << 20);
  CHECK(second > 1ull << 20); }

TEST(proc_memory_gauge, the_clock_never_runs_backwards)
{ ProcMemoryGauge gauge;
  const std::uint64_t before = gauge.now_ms();
  CHECK(gauge.now_ms() >= before); }

TEST(proc_memory_gauge, a_floor_above_everything_the_host_has_refuses_and_a_floor_of_one_page_does_not)
{ ProcMemoryGauge gauge;
  av::HostRamLedger ledger;
  ledger.watch(&gauge);
  ledger.floor(1ull << 62);
  CHECK(!ledger.take(4096u));
  av::HostRamLedger roomy;
  roomy.watch(&gauge);
  roomy.floor(4096u);
  CHECK(roomy.take(4096u)); }

TEST(proc_memory_gauge, relieving_the_host_through_the_gauge_interface_keeps_its_reads_and_clock_working)
{ ProcMemoryGauge       gauge;
  av::HostMemoryGauge  &host = gauge;
  const std::uint64_t   before = host.now_ms();
  host.relieve();
  host.relieve();
  std::uint64_t free_bytes = 0u;
  CHECK(host.available(free_bytes));
  CHECK(free_bytes > 1ull << 20);
  CHECK(host.now_ms() >= before); }

TEST(proc_memory_gauge, a_ledger_refused_for_its_floor_relieves_the_real_host_and_still_admits_once_the_floor_is_lowered)
{ ProcMemoryGauge   gauge;
  av::HostRamLedger ledger;
  ledger.watch(&gauge);
  ledger.floor(1ull << 62);
  CHECK(!ledger.take(4096u));
  CHECK(!ledger.take(4096u));
  ledger.floor(4096u);
  CHECK(ledger.take(4096u));
  CHECK_EQ(ledger.used(), 4096u); }

TEST(proc_memory_gauge, the_host_answers_its_free_swap)
{ av::ProcMemoryGauge gauge;
  std::uint64_t swap = UINT64_MAX;
  CHECK(gauge.swap_free(swap));
  CHECK(swap != UINT64_MAX); }
