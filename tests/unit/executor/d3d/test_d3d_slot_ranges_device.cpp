#include "executor/d3d/d3d_backend.hpp"
#include "executor/shim/d3d11_host_device.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/sharing/session_shares.hpp"
#include "harness/executor/d3d_loopback.hpp"
#include "harness/executor/executor_log_rig.hpp"
#include "harness/framework/test_registry.hpp"
#include "proto/generated/d3d/d3d_dispatch_client.h"
#include "proto/generated/d3d/d3d_protocol_ids.h"
#include "proto/wire/wire_arena.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

namespace {

using namespace av::d3dproto;

constexpr std::uint32_t wrapping = 0xFFFFFFFFu;
constexpr std::uint32_t driver_internal_error = 0x887A0020u;

av::D3d11HostDevice *host_device(av::LoaderHostApis &apis)
{
    if (std::getenv("AV_D3D_PATH") == nullptr) setenv("AV_D3D_PATH", AV_FIXTURE_DIR "/../../build-d3d/lib", 1);
    apis.open();
    for (std::uint32_t index = 0u; index < apis.gpu_count(); index++)
        if (apis.d3d11_device(index) != nullptr) return apis.d3d11_device(index);
    std::fprintf(stderr, "no GPU here runs DXVK: nothing judged\n");
    return nullptr;
}

// Sends a command as raw words, as a guest that skips the encoder's own checks would.
class RawCommands {
public:
    explicit RawCommands(av::D3dBackend &backend) : backend_(backend) {}

    bool run(std::uint32_t command, std::initializer_list<std::uint32_t> words, std::uint32_t zeros = 0u)
    {
        av::WireWriter writer(frame_, sizeof frame_);
        for (const std::uint32_t word : words) writer.write_pod(word);
        for (std::uint32_t at = 0u; at < zeros; at++) writer.write_pod(std::uint32_t{0u});
        av::WireArena  arena(scratch_, sizeof scratch_);
        av::WireReader reader(frame_, writer.offset());
        av::WireWriter reply(answer_, sizeof answer_);
        const bool ran = backend_.run(command, reader, reply, arena);
        backend_.end_batch();
        return ran;
    }

private:
    av::D3dBackend &backend_;
    std::uint8_t    frame_[1024] = {};
    std::uint8_t    answer_[64] = {};
    std::uint8_t    scratch_[4096] = {};
};

}

TEST(d3d_slot_ranges_device, a_slot_range_reaches_the_host_only_inside_the_slots_and_never_by_wrapping_past_them)
{
    av::ExecutorLogRig rig;
    av::LoaderHostApis apis(rig.log);
    av::D3d11HostDevice *const device = host_device(apis);
    if (device == nullptr) return;
    av::D3dBackend    backend(rig.log);
    av::SessionShares unshared;
    CHECK(backend.initialize(unshared, rig.imports, device));
    av::D3dLoopback wire(backend, rig.imports);
    std::uint32_t hresult = 1u, level = 0u, removed = 1u;
    CHECK(av_d3d_CreateDevice11(wire, 1u, 0u, 0u, &hresult, &level));
    CHECK_EQ(hresult, 0u);
    RawCommands raw(backend);

    CHECK(raw.run(kCmd_SetConstantBuffers, {0u, 13u, 1u}, 3u));
    CHECK(raw.run(kCmd_SetShaderResources, {0u, 127u, 1u}, 1u));
    CHECK(raw.run(kCmd_SetSamplers, {0u, 0u, 16u}, 16u));
    CHECK(raw.run(kCmd_SetComputeUnorderedAccessViews, {63u, 1u}, 2u));
    CHECK(raw.run(kCmd_SetRenderTargets, {0u, 0u, 8u, 1u}, 2u));
    CHECK(raw.run(kCmd_SetVertexBuffers, {31u, 1u}, 3u));
    CHECK(raw.run(kCmd_SetVertexBuffers, {32u, 0u}));
    CHECK(av_d3d_Finish11(wire, &removed));
    CHECK_EQ(removed, 0u);

    // A refused command removes the device that ran it, so each misuse gets a device of its own.
    const auto removes = [&](std::uint32_t device, std::uint32_t command, std::initializer_list<std::uint32_t> words,
                             std::uint32_t zeros) {
        CHECK(av_d3d_CreateDevice11(wire, device, 0u, 0u, &hresult, &level));
        CHECK_EQ(hresult, 0u);
        CHECK(raw.run(command, words, zeros));
        CHECK(av_d3d_Finish11(wire, &removed));
        CHECK_EQ(removed, driver_internal_error);
    };
    removes(10u, kCmd_SetConstantBuffers, {0u, wrapping, 1u}, 3u);
    removes(11u, kCmd_SetConstantBuffers, {0u, 14u, 1u}, 3u);
    removes(12u, kCmd_SetShaderResources, {0u, wrapping, 1u}, 1u);
    removes(13u, kCmd_SetSamplers, {0u, wrapping - 15u, 16u}, 16u);
    removes(14u, kCmd_SetComputeUnorderedAccessViews, {wrapping, 1u}, 2u);
    removes(15u, kCmd_SetRenderTargets, {0u, 0u, wrapping, 1u}, 2u);
    removes(16u, kCmd_SetVertexBuffers, {wrapping - 15u, 16u}, 48u);
    removes(17u, kCmd_SetVertexBuffers, {33u, 0u}, 0u);
    CHECK(backend.invariants_hold());
    backend.shut_down();
}
