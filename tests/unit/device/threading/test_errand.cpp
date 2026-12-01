#include "device/threading/errand.hpp"
#include "device/threading/work_item.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"

#include <cstdint>

using av::Errand;

namespace {

class CountedErrand final : public Errand {
public:
    std::uint32_t runs = 0u;
    std::uint32_t finishes = 0u;
    bool          finished_ran = false;

private:
    void run() override { runs++; }
    void finish(bool ran) override
    {
        finishes++;
        finished_ran = ran;
    }
};

}

TEST(errand_perform, runs_the_errand_without_concluding_it)
{ CountedErrand errand;
  errand.perform();
  CHECK_EQ(errand.runs, 1u);
  CHECK_EQ(errand.finishes, 0u); }

TEST(errand_conclude, says_whether_the_errand_was_performed_first)
{ CountedErrand never;
  never.conclude();
  CHECK_EQ(never.runs, 0u);
  CHECK_EQ(never.finishes, 1u);
  CHECK(!never.finished_ran);
  CountedErrand performed;
  performed.perform();
  performed.conclude();
  CHECK_EQ(performed.finishes, 1u);
  CHECK(performed.finished_ran); }

TEST(errand_run_here, performs_and_concludes_in_one_go)
{ CountedErrand errand;
  errand.run_here();
  CHECK_EQ(errand.runs, 1u);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.finished_ran); }

TEST(errand_item, a_work_item_of_an_errand_performs_it_and_concludes_it_on_the_main_loop)
{ av::MockHost  host;
  CountedErrand errand;
  const av::WorkItem item = errand.item();
  item.run();
  CHECK_EQ(errand.runs, 1u);
  CHECK_EQ(errand.finishes, 0u);
  item.complete_on(host);
  CHECK_EQ(host.run_main_loop(), 1u);
  CHECK_EQ(errand.finishes, 1u);
  CHECK(errand.finished_ran); }

TEST(errand, starts_attached_and_unchained)
{ CountedErrand errand;
  CountedErrand after;
  CHECK(!errand.detached());
  CHECK(errand.next() == nullptr);
  errand.detach();
  CHECK(errand.detached());
  errand.follow(&after);
  CHECK(errand.next() == &after);
  errand.follow(nullptr);
  CHECK(errand.next() == nullptr); }
