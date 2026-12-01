#include "device/control/status_answers.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>

using av::Status;
using av::StatusAnswers;

namespace {

constexpr std::uint32_t ok_nodata = 0x1100u, err_out_of_memory = 0x1201u, err_invalid_parameter = 0x1205u;

}

TEST(status_answers, a_status_named_gets_its_answer_and_every_other_the_fallback)
{ StatusAnswers answers(err_invalid_parameter);
  answers.when(Status::ok, ok_nodata).when(Status::no_memory, err_out_of_memory);
  CHECK_EQ(answers.answer(Status::ok), ok_nodata);
  CHECK_EQ(answers.answer(Status::no_memory), err_out_of_memory);
  CHECK_EQ(answers.answer(Status::not_found), err_invalid_parameter);
  CHECK_EQ(answers.answer(Status::malformed), err_invalid_parameter); }

TEST(status_answers, the_last_answer_named_for_a_status_wins)
{ StatusAnswers answers(err_invalid_parameter);
  answers.when(Status::ok, err_out_of_memory).when(Status::ok, ok_nodata);
  CHECK_EQ(answers.answer(Status::ok), ok_nodata); }

TEST(status_answers, a_value_outside_the_statuses_is_ignored_when_named_and_gets_the_fallback)
{ const Status unknown = static_cast<Status>(0x40u);
  StatusAnswers answers(err_invalid_parameter);
  answers.when(unknown, ok_nodata);
  CHECK_EQ(answers.answer(unknown), err_invalid_parameter);
  CHECK_EQ(answers.answer(Status::ok), err_invalid_parameter); }

TEST(status_answers, an_empty_table_answers_zero_for_everything)
{ const StatusAnswers answers;
  CHECK_EQ(answers.answer(Status::ok), 0u);
  CHECK_EQ(answers.answer(static_cast<Status>(0x40u)), 0u); }

TEST(status_answers, a_copy_keeps_the_answers)
{ StatusAnswers answers(err_invalid_parameter);
  answers.when(Status::ok, ok_nodata);
  const StatusAnswers copy = answers;
  answers.when(Status::ok, err_out_of_memory);
  CHECK_EQ(copy.answer(Status::ok), ok_nodata);
  CHECK_EQ(copy.answer(Status::conflict), err_invalid_parameter); }
