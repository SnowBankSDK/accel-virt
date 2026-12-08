#include "executor/d3d/d3d9_line_ends.hpp"
#include "executor/shim/d3d9_host_device.hpp"
#include "executor/shim/d3d_headers.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr std::uint32_t point_list = 1u;
constexpr std::uint32_t line_list = 2u;
constexpr std::uint32_t line_strip = 3u;
constexpr std::uint32_t triangle_list = 4u;

av::D3d9HostDevice *host_device(av::LoaderHostApis &apis)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d9_device(index) != nullptr) return apis.d3d9_device(index);
    std::fprintf(stderr, "no GPU here runs DXVK's d3d9: nothing judged\n");
    return nullptr;
}

class TwoDevices {
public:
    explicit TwoDevices(av::D3d9HostDevice &host)
    {
        CHECK_EQ(host.make_device(first_), 0);
        CHECK_EQ(host.make_device(second_), 0);
    }
    ~TwoDevices()
    {
        if (first_ != nullptr) first_->Release();
        if (second_ != nullptr) second_->Release();
    }
    TwoDevices(const TwoDevices &) = delete;
    TwoDevices &operator=(const TwoDevices &) = delete;

    bool               made() const { return first_ != nullptr && second_ != nullptr; }
    IDirect3DDevice9 &first() const { return *first_; }
    IDirect3DDevice9 &second() const { return *second_; }

private:
    IDirect3DDevice9 *first_ = nullptr;
    IDirect3DDevice9 *second_ = nullptr;
};

}

TEST(d3d9_line_ends, only_lines_get_an_end_point_and_a_new_device_starts_with_them_on)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d9HostDevice *const host = host_device(apis);
    if (host == nullptr) return;
    TwoDevices devices(*host);
    if (!devices.made()) return;
    const av::D3d9LineEnds ends(devices.first());
    CHECK(ends.wanted(line_list));
    CHECK(ends.wanted(line_strip));
    CHECK(!ends.wanted(point_list));
    CHECK(!ends.wanted(triangle_list));
}

TEST(d3d9_line_ends, each_device_answers_by_its_own_last_pixel_state)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d9HostDevice *const host = host_device(apis);
    if (host == nullptr) return;
    TwoDevices devices(*host);
    if (!devices.made()) return;
    CHECK(SUCCEEDED(devices.first().SetRenderState(D3DRS_LASTPIXEL, FALSE)));
    CHECK(!av::D3d9LineEnds(devices.first()).wanted(line_list));
    CHECK(av::D3d9LineEnds(devices.second()).wanted(line_list));
    CHECK(SUCCEEDED(devices.first().SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE)));
    CHECK(!av::D3d9LineEnds(devices.first()).wanted(line_strip));
    CHECK(SUCCEEDED(devices.first().SetRenderState(D3DRS_LASTPIXEL, TRUE)));
    CHECK(av::D3d9LineEnds(devices.first()).wanted(line_strip));
}

TEST(d3d9_line_ends, a_state_block_turns_them_off_when_applied_and_not_while_it_records)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d9HostDevice *const host = host_device(apis);
    if (host == nullptr) return;
    TwoDevices devices(*host);
    if (!devices.made()) return;
    IDirect3DDevice9 &device = devices.second();
    CHECK(SUCCEEDED(device.BeginStateBlock()));
    CHECK(SUCCEEDED(device.SetRenderState(D3DRS_LASTPIXEL, FALSE)));
    CHECK(av::D3d9LineEnds(device).wanted(line_list));
    IDirect3DStateBlock9 *block = nullptr;
    CHECK(SUCCEEDED(device.EndStateBlock(&block)));
    CHECK(av::D3d9LineEnds(device).wanted(line_list));
    if (block == nullptr) return;
    CHECK(SUCCEEDED(block->Apply()));
    CHECK(!av::D3d9LineEnds(device).wanted(line_list));
    block->Release();
}
