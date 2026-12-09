#include "harness/framework/test_registry.hpp"
#include "icd/d3d/map_read_answer.hpp"

#include <stdint.h>

using av::d3d::Hresult;
using av::d3d::MapReadAnswer;

namespace {
constexpr uint32_t no_flags = 0u;
constexpr uint32_t do_not_wait = 0x00100000u;
constexpr uint32_t outside_the_flag = 0x000FFFFFu;
}

TEST(map_read_answer, a_map_with_do_not_wait_does_not_wait_and_any_other_bit_leaves_it_waiting)
{ CHECK(MapReadAnswer(no_flags).waits());
  CHECK(MapReadAnswer(outside_the_flag).waits());
  CHECK(!MapReadAnswer(do_not_wait).waits());
  CHECK(!MapReadAnswer(do_not_wait | outside_the_flag).waits());
  CHECK_EQ(MapReadAnswer::do_not_wait, do_not_wait); }

TEST(map_read_answer, a_read_the_host_answered_maps)
{ CHECK_EQ(MapReadAnswer(no_flags).of(av::d3d::hr_ok), av::d3d::hr_ok);
  CHECK_EQ(MapReadAnswer(do_not_wait).of(av::d3d::hr_ok), av::d3d::hr_ok); }

TEST(map_read_answer, a_host_out_of_memory_for_the_read_fails_the_map_with_out_of_memory_and_leaves_the_device)
{ CHECK_EQ(MapReadAnswer(no_flags).of(av::d3d::hr_out_of_memory), av::d3d::hr_out_of_memory);
  CHECK_EQ(MapReadAnswer(do_not_wait).of(av::d3d::hr_out_of_memory), av::d3d::hr_out_of_memory);
  CHECK_EQ(MapReadAnswer(no_flags).of(static_cast<Hresult>(0x8007000Eu)), static_cast<Hresult>(0x8007000Eu)); }

TEST(map_read_answer, a_copy_still_drawing_answers_a_map_that_may_not_wait_and_removes_the_device_of_one_that_waits)
{ CHECK_EQ(MapReadAnswer(do_not_wait).of(av::d3d::hr_dxgi_was_still_drawing), av::d3d::hr_dxgi_was_still_drawing);
  CHECK_EQ(av::d3d::hr_dxgi_was_still_drawing, static_cast<Hresult>(0x887A000Au));
  CHECK_EQ(MapReadAnswer(no_flags).of(av::d3d::hr_dxgi_was_still_drawing), av::d3d::hr_dxgi_device_removed);
  CHECK_EQ(MapReadAnswer(outside_the_flag).of(av::d3d::hr_dxgi_was_still_drawing), av::d3d::hr_dxgi_device_removed); }

TEST(map_read_answer, a_host_device_lost_removes_the_guest_s_whether_or_not_the_map_waits)
{ const Hresult lost[] = {av::d3d::hr_dxgi_device_removed, av::d3d::hr_dxgi_device_hung, av::d3d::hr_dxgi_device_reset};
  for (const Hresult host : lost) {
      CHECK_EQ(MapReadAnswer(no_flags).of(host), av::d3d::hr_dxgi_device_removed);
      CHECK_EQ(MapReadAnswer(do_not_wait).of(host), av::d3d::hr_dxgi_device_removed);
  } }

TEST(map_read_answer, any_other_host_answer_is_a_guest_host_disagreement_that_removes_the_device_as_an_internal_error)
{ CHECK_EQ(av::d3d::hr_dxgi_driver_internal_error, static_cast<Hresult>(0x887A0020u));
  const Hresult other[] = {av::d3d::hr_dxgi_driver_internal_error, av::d3d::hr_fail, av::d3d::hr_invalid_arg,
                           av::d3d::hr_d3d9_out_of_video_memory, av::d3d::hr_dxgi_invalid_call, static_cast<Hresult>(1),
                           static_cast<Hresult>(0x887B0001u)};
  for (const Hresult host : other) {
      CHECK_EQ(MapReadAnswer(no_flags).of(host), av::d3d::hr_dxgi_driver_internal_error);
      CHECK_EQ(MapReadAnswer(do_not_wait).of(host), av::d3d::hr_dxgi_driver_internal_error);
  } }
