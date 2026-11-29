#include "core/trace/state_writer.hpp"
#include "executor/executor_domains.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstring>

using av::ExecutorDomains;
using av::StateWriter;

TEST(executor_domains, a_domain_names_the_gpu_it_was_opened_on)
{ ExecutorDomains domains;
  const std::uint32_t first = domains.open(0u, 0u);
  const std::uint32_t second = domains.open(3u, 0u);
  CHECK(first != 0u);
  CHECK(second != 0u);
  CHECK(first != second);
  std::uint32_t gpu = 9u;
  CHECK(domains.gpu_of(first, gpu));
  CHECK_EQ(gpu, 0u);
  CHECK(domains.gpu_of(second, gpu));
  CHECK_EQ(gpu, 3u);
  CHECK_EQ(domains.live(), 2u); }

TEST(executor_domains, a_closed_domain_names_nothing_and_is_never_reused)
{ ExecutorDomains domains;
  const std::uint32_t first = domains.open(2u, 0u);
  std::uint32_t gpu = 9u;
  CHECK(domains.close(first, gpu));
  CHECK_EQ(gpu, 2u);
  CHECK(!domains.gpu_of(first, gpu));
  CHECK_EQ(gpu, 0u);
  CHECK(!domains.close(first, gpu));
  CHECK(!domains.close(0u, gpu));
  CHECK(!domains.gpu_of(0u, gpu));
  CHECK(!domains.gpu_of(first + 100u, gpu));
  const std::uint32_t again = domains.open(2u, 0u);
  CHECK(again != first);
  CHECK_EQ(domains.live(), 1u); }

TEST(executor_domains, every_entry_taken_is_a_refusal)
{ ExecutorDomains domains;
  std::uint32_t last = 0u;
  for (std::uint32_t entry = 0u; entry < ExecutorDomains::max_domains; entry++) last = domains.open(entry, 0u);
  CHECK_EQ(domains.open(0u, 0u), 0u);
  std::uint32_t gpu = 0u;
  CHECK(domains.close(last, gpu));
  CHECK(domains.open(0u, 0u) != 0u); }

TEST(executor_domains, flags_agree_on_a_gpu_whose_open_domains_were_opened_with_the_same_flags)
{ ExecutorDomains domains;
  CHECK(domains.agrees(1u, 0u));
  CHECK(domains.agrees(1u, 1u));
  const std::uint32_t first = domains.open(1u, 1u);
  const std::uint32_t other = domains.open(2u, 0u);
  CHECK(domains.agrees(1u, 1u));
  CHECK(!domains.agrees(1u, 0u));
  CHECK(domains.agrees(2u, 0u));
  CHECK(!domains.agrees(2u, 1u));
  CHECK(domains.agrees(3u, 0u));
  std::uint32_t gpu = 0u;
  CHECK(domains.close(first, gpu));
  CHECK(domains.agrees(1u, 0u));
  CHECK(domains.close(other, gpu));
  CHECK(domains.agrees(2u, 1u)); }

TEST(executor_domains, flags_other_than_the_guest_pat_setting_do_not_keep_a_domain_from_a_gpu)
{ ExecutorDomains domains;
  const std::uint32_t first = domains.open(1u, 0x3u);
  CHECK(first != 0u);
  CHECK(domains.agrees(1u, 0x1u));
  CHECK(domains.agrees(1u, 0x5u));
  CHECK(!domains.agrees(1u, 0x2u));
  CHECK(!domains.agrees(1u, 0x0u));
  std::uint32_t gpu = 0u;
  CHECK(domains.close(first, gpu));
  const std::uint32_t second = domains.open(1u, 0x4u);
  CHECK(second != 0u);
  CHECK(domains.agrees(1u, 0x0u));
  CHECK(domains.agrees(1u, 0x2u));
  CHECK(!domains.agrees(1u, 0x1u));
  CHECK(!domains.agrees(1u, 0x5u)); }

TEST(executor_domains, reports_each_open_domain_and_its_gpu)
{ ExecutorDomains domains;
  const std::uint32_t first = domains.open(1u, 0u);
  const std::uint32_t closed = domains.open(2u, 0u);
  std::uint32_t gpu = 0u;
  CHECK(domains.close(closed, gpu));
  static char bytes[512];
  StateWriter writer(bytes, sizeof bytes);
  domains.report(writer);
  CHECK(std::strstr(writer.dump(), "gpu=1") != nullptr);
  CHECK(std::strstr(writer.dump(), "gpu=2") == nullptr);
  CHECK_EQ(first, 1u); }
