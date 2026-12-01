#include "executor/opencl/cl_sampler_arguments.hpp"
#include "harness/framework/test_registry.hpp"

#include <CL/cl.h>

using av::ClSamplerArguments;

namespace {
constexpr cl_sampler_properties not_a_property = 0x7fff;
}

TEST(cl_sampler_arguments, no_property_list_is_the_default_sampler_and_valid)
{ CHECK(ClSamplerArguments(nullptr).valid());
  const cl_sampler_properties empty[] = {0};
  CHECK(ClSamplerArguments(empty).valid()); }

TEST(cl_sampler_arguments, every_known_property_with_a_known_value_is_valid)
{ const cl_sampler_properties full[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE,
                                        CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_MIRRORED_REPEAT,
                                        CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR, 0};
  CHECK(ClSamplerArguments(full).valid());
  const cl_sampler_properties lowest[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_FALSE,
                                          CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_NONE,
                                          CL_SAMPLER_FILTER_MODE, CL_FILTER_NEAREST, 0};
  CHECK(ClSamplerArguments(lowest).valid()); }

TEST(cl_sampler_arguments, a_property_named_twice_is_refused)
{ const cl_sampler_properties twice_normalized[] = {CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE,
                                                    CL_SAMPLER_NORMALIZED_COORDS, CL_TRUE, 0};
  CHECK(!ClSamplerArguments(twice_normalized).valid());
  const cl_sampler_properties twice_addressing[] = {CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_CLAMP,
                                                    CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_CLAMP, 0};
  CHECK(!ClSamplerArguments(twice_addressing).valid());
  const cl_sampler_properties twice_filter[] = {CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR,
                                                CL_SAMPLER_FILTER_MODE, CL_FILTER_NEAREST, 0};
  CHECK(!ClSamplerArguments(twice_filter).valid()); }

TEST(cl_sampler_arguments, a_value_outside_each_property_s_range_is_refused)
{ const cl_sampler_properties normalized_two[] = {CL_SAMPLER_NORMALIZED_COORDS, 2, 0};
  CHECK(!ClSamplerArguments(normalized_two).valid());
  const cl_sampler_properties below_none[] = {CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_NONE - 1, 0};
  CHECK(!ClSamplerArguments(below_none).valid());
  const cl_sampler_properties past_mirrored[] = {CL_SAMPLER_ADDRESSING_MODE, CL_ADDRESS_MIRRORED_REPEAT + 1, 0};
  CHECK(!ClSamplerArguments(past_mirrored).valid());
  const cl_sampler_properties unknown_filter[] = {CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR + 1, 0};
  CHECK(!ClSamplerArguments(unknown_filter).valid()); }

TEST(cl_sampler_arguments, a_property_it_does_not_know_is_refused_even_after_good_ones)
{ const cl_sampler_properties unknown[] = {CL_SAMPLER_FILTER_MODE, CL_FILTER_LINEAR, not_a_property,
                                           CL_FILTER_LINEAR, 0};
  CHECK(!ClSamplerArguments(unknown).valid()); }

TEST(cl_sampler_arguments, the_modes_of_clCreateSampler_take_each_known_mode_at_both_ends_of_its_range)
{ CHECK(ClSamplerArguments(CL_FALSE, CL_ADDRESS_NONE, CL_FILTER_NEAREST).valid());
  CHECK(ClSamplerArguments(CL_TRUE, CL_ADDRESS_MIRRORED_REPEAT, CL_FILTER_LINEAR).valid()); }

TEST(cl_sampler_arguments, the_modes_of_clCreateSampler_refuse_any_one_mode_out_of_range)
{ CHECK(!ClSamplerArguments(2u, CL_ADDRESS_CLAMP, CL_FILTER_NEAREST).valid());
  CHECK(!ClSamplerArguments(CL_TRUE, CL_ADDRESS_NONE - 1u, CL_FILTER_NEAREST).valid());
  CHECK(!ClSamplerArguments(CL_TRUE, CL_ADDRESS_MIRRORED_REPEAT + 1u, CL_FILTER_NEAREST).valid());
  CHECK(!ClSamplerArguments(CL_TRUE, CL_ADDRESS_CLAMP, CL_FILTER_LINEAR + 1u).valid());
  CHECK(!ClSamplerArguments(CL_TRUE, CL_ADDRESS_CLAMP, CL_FILTER_NEAREST - 1u).valid()); }
