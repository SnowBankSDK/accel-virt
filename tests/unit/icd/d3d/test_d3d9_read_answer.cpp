#include "harness/framework/test_registry.hpp"
#include "icd/d3d/d3d9_read_answer.hpp"

#include <stdint.h>

using av::d3d::D3d9ReadAnswer;
using av::d3d::Hresult;
using Meaning = av::d3d::D3d9ReadAnswer::Meaning;

TEST(d3d9_read_answer, a_read_the_host_answered_is_read)
{
    CHECK(D3d9ReadAnswer(av::d3d::hr_ok).meaning() == Meaning::read);
}

TEST(d3d9_read_answer, a_host_out_of_memory_for_the_reads_copy_is_out_of_memory)
{
    CHECK(D3d9ReadAnswer(av::d3d::hr_out_of_memory).meaning() == Meaning::out_of_memory);
    CHECK(D3d9ReadAnswer(av::d3d::hr_d3d9_out_of_video_memory).meaning() == Meaning::out_of_memory);
    CHECK_EQ(av::d3d::hr_d3d9_out_of_video_memory, static_cast<Hresult>(0x8876017Cu));
}

TEST(d3d9_read_answer, a_lost_removed_hung_or_unreset_host_device_loses_the_guests)
{
    const Hresult lost[] = {av::d3d::hr_d3d9_device_lost,    av::d3d::hr_d3d9_device_not_reset,
                            av::d3d::hr_d3d9_device_removed, av::d3d::hr_d3d9_device_hung,
                            av::d3d::hr_dxgi_device_removed, av::d3d::hr_dxgi_device_hung,
                            av::d3d::hr_dxgi_device_reset};
    for (const Hresult host : lost) CHECK(D3d9ReadAnswer(host).meaning() == Meaning::device_lost);
    CHECK_EQ(av::d3d::hr_d3d9_device_lost, static_cast<Hresult>(0x88760868u));
    CHECK_EQ(av::d3d::hr_d3d9_device_not_reset, static_cast<Hresult>(0x88760869u));
    CHECK_EQ(av::d3d::hr_d3d9_device_removed, static_cast<Hresult>(0x88760870u));
    CHECK_EQ(av::d3d::hr_d3d9_device_hung, static_cast<Hresult>(0x88760874u));
}

TEST(d3d9_read_answer, any_other_host_answer_is_a_guest_host_disagreement_never_contents)
{
    const Hresult other[] = {av::d3d::hr_d3d9_invalid_call,
                             static_cast<Hresult>(0x88760867u),
                             av::d3d::hr_d3d9_driver_internal_error,
                             av::d3d::hr_fail,
                             av::d3d::hr_invalid_arg,
                             av::d3d::hr_dxgi_was_still_drawing,
                             av::d3d::hr_dxgi_driver_internal_error,
                             static_cast<Hresult>(1),
                             static_cast<Hresult>(0x8876086Bu)};
    for (const Hresult host : other) CHECK(D3d9ReadAnswer(host).meaning() == Meaning::disagreement);
    CHECK_EQ(av::d3d::hr_d3d9_invalid_call, static_cast<Hresult>(0x8876086Cu));
    CHECK_EQ(av::d3d::hr_d3d9_driver_internal_error, static_cast<Hresult>(0x88760827u));
}
