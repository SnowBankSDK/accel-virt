#include "harness/framework/test_registry.hpp"
#include "icd/d3d/shared_layout_request.hpp"

#include <cstdint>

using av::d3d::SharedLayoutRequest;
using Layout = av::d3d::SharedLayoutRequest::Layout;

TEST(shared_layout_request, a_thread_asks_for_rows_until_it_withdraws)
{ SharedLayoutRequest request;
  CHECK(!request.asked_by(41u));
  CHECK(!request.rows_asked_by(41u));
  CHECK(request.ask(41u, Layout::rows));
  CHECK(request.asked_by(41u));
  CHECK(request.rows_asked_by(41u));
  CHECK(!request.asked_by(42u));
  CHECK(!request.rows_asked_by(42u));
  request.withdraw(41u);
  CHECK(!request.asked_by(41u));
  CHECK(!request.rows_asked_by(41u));
  request.withdraw(77u);
  CHECK(!request.asked_by(77u)); }

TEST(shared_layout_request, a_thread_that_asks_for_the_hosts_layout_asks_and_not_for_rows)
{ SharedLayoutRequest request;
  CHECK(request.ask(41u, Layout::host));
  CHECK(request.asked_by(41u));
  CHECK(!request.rows_asked_by(41u));
  CHECK(request.ask(42u, Layout::rows));
  CHECK(request.rows_asked_by(42u));
  CHECK(!request.rows_asked_by(41u));
  request.withdraw(41u);
  CHECK(!request.asked_by(41u));
  CHECK(request.rows_asked_by(42u)); }

TEST(shared_layout_request, asking_again_keeps_the_slot_and_takes_the_later_layout)
{ SharedLayoutRequest request;
  CHECK(request.ask(5u, Layout::rows));
  CHECK(request.ask(5u, Layout::host));
  CHECK(request.asked_by(5u));
  CHECK(!request.rows_asked_by(5u));
  CHECK(request.ask(5u, Layout::rows));
  CHECK(request.rows_asked_by(5u));
  for (std::uint32_t thread = 100u; thread < 100u + SharedLayoutRequest::most_threads - 1u; thread++)
      CHECK(request.ask(thread, Layout::rows));
  request.withdraw(5u);
  CHECK(!request.asked_by(5u)); }

TEST(shared_layout_request, a_slot_taken_again_does_not_keep_the_layout_of_the_thread_before)
{ SharedLayoutRequest request;
  CHECK(request.ask(5u, Layout::rows));
  request.withdraw(5u);
  CHECK(request.ask(6u, Layout::host));
  CHECK(request.asked_by(6u));
  CHECK(!request.rows_asked_by(6u)); }

TEST(shared_layout_request, a_thread_past_every_slot_is_refused)
{ SharedLayoutRequest request;
  for (std::uint32_t thread = 1u; thread <= SharedLayoutRequest::most_threads; thread++)
      CHECK(request.ask(thread, Layout::rows));
  CHECK(!request.ask(1000u, Layout::rows));
  CHECK(!request.asked_by(1000u));
  CHECK(!request.rows_asked_by(1000u));
  request.withdraw(3u);
  CHECK(request.ask(1000u, Layout::rows));
  CHECK(request.asked_by(1000u));
  CHECK(request.asked_by(SharedLayoutRequest::most_threads)); }

TEST(shared_layout_request, thread_zero_never_asks)
{ SharedLayoutRequest request;
  CHECK(!request.ask(0u, Layout::rows));
  CHECK(!request.asked_by(0u));
  CHECK(!request.rows_asked_by(0u));
  CHECK(request.ask(9u, Layout::rows));
  CHECK(!request.asked_by(0u));
  request.withdraw(0u);
  CHECK(request.asked_by(9u)); }
