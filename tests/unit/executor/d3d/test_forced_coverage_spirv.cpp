#include "av_forced_coverage.h"
#include "executor/vulkan/spirv_validator.hpp"
#include "harness/framework/test_registry.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace {

constexpr std::uint32_t mask_words[] = {
    0x07230203u, 0x00010000u, 0x0008000bu, 0x0000002du, 0x00000000u, 0x00020011u, 0x00000001u, 0x0006000bu,
    0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
    0x0007000fu, 0x00000004u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000du, 0x00000015u, 0x00030010u,
    0x00000004u, 0x00000007u, 0x00030003u, 0x00000002u, 0x000001c2u, 0x00040005u, 0x00000004u, 0x6e69616du,
    0x00000000u, 0x00030005u, 0x00000008u, 0x00000063u, 0x00060005u, 0x0000000du, 0x535f6c67u, 0x6c706d61u,
    0x73614d65u, 0x006e496bu, 0x00060005u, 0x00000015u, 0x465f6c67u, 0x43676172u, 0x64726f6fu, 0x00000000u,
    0x00030005u, 0x00000021u, 0x00766f63u, 0x00040047u, 0x0000000du, 0x0000000bu, 0x00000014u, 0x00030047u,
    0x0000000du, 0x0000000eu, 0x00040047u, 0x00000015u, 0x0000000bu, 0x0000000fu, 0x00040047u, 0x00000021u,
    0x00000021u, 0x00000000u, 0x00040047u, 0x00000021u, 0x00000022u, 0x00000000u, 0x00020013u, 0x00000002u,
    0x00030021u, 0x00000003u, 0x00000002u, 0x00040015u, 0x00000006u, 0x00000020u, 0x00000001u, 0x00040020u,
    0x00000007u, 0x00000007u, 0x00000006u, 0x00040015u, 0x00000009u, 0x00000020u, 0x00000000u, 0x0004002bu,
    0x00000009u, 0x0000000au, 0x00000001u, 0x0004001cu, 0x0000000bu, 0x00000006u, 0x0000000au, 0x00040020u,
    0x0000000cu, 0x00000001u, 0x0000000bu, 0x0004003bu, 0x0000000cu, 0x0000000du, 0x00000001u, 0x0004002bu,
    0x00000006u, 0x0000000eu, 0x00000000u, 0x00040020u, 0x0000000fu, 0x00000001u, 0x00000006u, 0x00030016u,
    0x00000012u, 0x00000020u, 0x00040017u, 0x00000013u, 0x00000012u, 0x00000004u, 0x00040020u, 0x00000014u,
    0x00000001u, 0x00000013u, 0x0004003bu, 0x00000014u, 0x00000015u, 0x00000001u, 0x0004002bu, 0x00000009u,
    0x00000016u, 0x00000000u, 0x00040020u, 0x00000017u, 0x00000001u, 0x00000012u, 0x0004002bu, 0x00000012u,
    0x0000001au, 0x40400000u, 0x00020014u, 0x0000001bu, 0x00090019u, 0x0000001fu, 0x00000009u, 0x00000001u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000002u, 0x00000021u, 0x00040020u, 0x00000020u, 0x00000000u,
    0x0000001fu, 0x0004003bu, 0x00000020u, 0x00000021u, 0x00000000u, 0x00040017u, 0x00000022u, 0x00000012u,
    0x00000002u, 0x00040017u, 0x00000025u, 0x00000006u, 0x00000002u, 0x00040020u, 0x0000002au, 0x0000000bu,
    0x00000009u, 0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u, 0x000200f8u, 0x00000005u,
    0x0004003bu, 0x00000007u, 0x00000008u, 0x00000007u, 0x00050041u, 0x0000000fu, 0x00000010u, 0x0000000du,
    0x0000000eu, 0x0004003du, 0x00000006u, 0x00000011u, 0x00000010u, 0x0003003eu, 0x00000008u, 0x00000011u,
    0x00050041u, 0x00000017u, 0x00000018u, 0x00000015u, 0x00000016u, 0x0004003du, 0x00000012u, 0x00000019u,
    0x00000018u, 0x000500bau, 0x0000001bu, 0x0000001cu, 0x00000019u, 0x0000001au, 0x000300f7u, 0x0000001eu,
    0x00000000u, 0x000400fau, 0x0000001cu, 0x0000001du, 0x0000001eu, 0x000200f8u, 0x0000001du, 0x0004003du,
    0x00000013u, 0x00000023u, 0x00000015u, 0x0007004fu, 0x00000022u, 0x00000024u, 0x00000023u, 0x00000023u,
    0x00000000u, 0x00000001u, 0x0004006eu, 0x00000025u, 0x00000026u, 0x00000024u, 0x0004003du, 0x00000006u,
    0x00000027u, 0x00000008u, 0x000400cdu, 0x00000006u, 0x00000028u, 0x00000027u, 0x0004007cu, 0x00000009u,
    0x00000029u, 0x00000028u, 0x0006003cu, 0x0000002au, 0x0000002bu, 0x00000021u, 0x00000026u, 0x00000016u,
    0x000700eau, 0x00000009u, 0x0000002cu, 0x0000002bu, 0x0000000au, 0x00000016u, 0x00000029u, 0x000200f9u,
    0x0000001eu, 0x000200f8u, 0x0000001eu, 0x000100fdu, 0x00010038u,
};

constexpr std::uint32_t plain_words[] = {
    0x07230203u, 0x00010500u, 0x0008000bu, 0x00000032u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0006000bu,
    0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu, 0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
    0x0008000fu, 0x00000004u, 0x00000004u, 0x6e69616du, 0x00000000u, 0x0000000bu, 0x00000025u, 0x00000027u,
    0x00030010u, 0x00000004u, 0x00000007u, 0x00030003u, 0x00000002u, 0x000001c2u, 0x00040005u, 0x00000004u,
    0x6e69616du, 0x00000000u, 0x00030005u, 0x00000009u, 0x00000076u, 0x00040005u, 0x0000000bu, 0x6f6c6f63u,
    0x00000072u, 0x00030005u, 0x0000000fu, 0x00000069u, 0x00030005u, 0x00000025u, 0x00766f63u, 0x00060005u,
    0x00000027u, 0x465f6c67u, 0x43676172u, 0x64726f6fu, 0x00000000u, 0x00040047u, 0x0000000bu, 0x0000001eu,
    0x00000000u, 0x00040047u, 0x00000025u, 0x00000021u, 0x00000000u, 0x00040047u, 0x00000025u, 0x00000022u,
    0x00000000u, 0x00040047u, 0x00000027u, 0x0000000bu, 0x0000000fu, 0x00020013u, 0x00000002u, 0x00030021u,
    0x00000003u, 0x00000002u, 0x00030016u, 0x00000006u, 0x00000020u, 0x00040017u, 0x00000007u, 0x00000006u,
    0x00000004u, 0x00040020u, 0x00000008u, 0x00000007u, 0x00000007u, 0x00040020u, 0x0000000au, 0x00000001u,
    0x00000007u, 0x0004003bu, 0x0000000au, 0x0000000bu, 0x00000001u, 0x00040015u, 0x0000000du, 0x00000020u,
    0x00000001u, 0x00040020u, 0x0000000eu, 0x00000007u, 0x0000000du, 0x0004002bu, 0x0000000du, 0x00000010u,
    0x00000000u, 0x0004002bu, 0x0000000du, 0x00000017u, 0x00000003u, 0x00020014u, 0x00000018u, 0x0004002bu,
    0x00000006u, 0x0000001bu, 0x3f000000u, 0x0004002bu, 0x0000000du, 0x00000020u, 0x00000001u, 0x00040015u,
    0x00000022u, 0x00000020u, 0x00000000u, 0x00090019u, 0x00000023u, 0x00000022u, 0x00000001u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000002u, 0x00000021u, 0x00040020u, 0x00000024u, 0x00000000u, 0x00000023u,
    0x0004003bu, 0x00000024u, 0x00000025u, 0x00000000u, 0x0004003bu, 0x0000000au, 0x00000027u, 0x00000001u,
    0x00040017u, 0x00000028u, 0x00000006u, 0x00000002u, 0x00040017u, 0x0000002bu, 0x0000000du, 0x00000002u,
    0x0004002bu, 0x00000006u, 0x0000002eu, 0x437f0000u, 0x00040017u, 0x00000030u, 0x00000022u, 0x00000004u,
    0x00050036u, 0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u, 0x000200f8u, 0x00000005u, 0x0004003bu,
    0x00000008u, 0x00000009u, 0x00000007u, 0x0004003bu, 0x0000000eu, 0x0000000fu, 0x00000007u, 0x0004003du,
    0x00000007u, 0x0000000cu, 0x0000000bu, 0x0003003eu, 0x00000009u, 0x0000000cu, 0x0003003eu, 0x0000000fu,
    0x00000010u, 0x000200f9u, 0x00000011u, 0x000200f8u, 0x00000011u, 0x000400f6u, 0x00000013u, 0x00000014u,
    0x00000000u, 0x000200f9u, 0x00000015u, 0x000200f8u, 0x00000015u, 0x0004003du, 0x0000000du, 0x00000016u,
    0x0000000fu, 0x000500b1u, 0x00000018u, 0x00000019u, 0x00000016u, 0x00000017u, 0x000400fau, 0x00000019u,
    0x00000012u, 0x00000013u, 0x000200f8u, 0x00000012u, 0x0004003du, 0x00000007u, 0x0000001au, 0x00000009u,
    0x0005008eu, 0x00000007u, 0x0000001cu, 0x0000001au, 0x0000001bu, 0x0004003du, 0x00000007u, 0x0000001du,
    0x00000009u, 0x00050081u, 0x00000007u, 0x0000001eu, 0x0000001du, 0x0000001cu, 0x0003003eu, 0x00000009u,
    0x0000001eu, 0x000200f9u, 0x00000014u, 0x000200f8u, 0x00000014u, 0x0004003du, 0x0000000du, 0x0000001fu,
    0x0000000fu, 0x00050080u, 0x0000000du, 0x00000021u, 0x0000001fu, 0x00000020u, 0x0003003eu, 0x0000000fu,
    0x00000021u, 0x000200f9u, 0x00000011u, 0x000200f8u, 0x00000013u, 0x0004003du, 0x00000023u, 0x00000026u,
    0x00000025u, 0x0004003du, 0x00000007u, 0x00000029u, 0x00000027u, 0x0007004fu, 0x00000028u, 0x0000002au,
    0x00000029u, 0x00000029u, 0x00000000u, 0x00000001u, 0x0004006eu, 0x0000002bu, 0x0000002cu, 0x0000002au,
    0x0004003du, 0x00000007u, 0x0000002du, 0x00000009u, 0x0005008eu, 0x00000007u, 0x0000002fu, 0x0000002du,
    0x0000002eu, 0x0004006du, 0x00000030u, 0x00000031u, 0x0000002fu, 0x00050063u, 0x00000026u, 0x0000002cu,
    0x00000031u, 0x00002000u, 0x000100fdu, 0x00010038u,
};

struct Words {
    std::uint32_t *data = nullptr;
    std::size_t    count = 0u;

    Words() = default;
    Words(const Words &) = delete;
    Words &operator=(const Words &) = delete;
    ~Words() { std::free(data); }
};

bool valid(const Words &words)
{
    av::SpirvValidator validator;
    return validator.check(words.data, words.count * sizeof(std::uint32_t)) == av::SpirvValidator::Verdict::valid;
}

struct Shape {
    bool          barycentric_capability = false;
    std::uint32_t barycentric_inputs = 0u;
    std::uint32_t sample_masks = 0u;
    std::uint32_t terminators = 0u;
    std::uint32_t coverage_bits = 0u;
    std::uint32_t mask_reads_of_input = 0u;
    std::uint32_t interface = 0u;
};

Shape shape_of(const std::uint32_t *words, std::size_t count)
{
    Shape found;
    std::uint32_t mask_input = 0u, uint_type = 0u;
    for (std::size_t at = 5u; at < count; at += words[at] >> 16u) {
        const std::uint32_t opcode = words[at] & 0xffffu;
        if (opcode == 17u && words[at + 1u] == 5284u) found.barycentric_capability = true;
        if (opcode == 71u && words[at + 2u] == 11u && words[at + 3u] == 5287u) found.barycentric_inputs++;
        if (opcode == 71u && words[at + 2u] == 11u && words[at + 3u] == 20u) {
            found.sample_masks++;
            mask_input = words[at + 1u];
        }
        if (opcode == 15u) found.interface = (words[at] >> 16u) - 3u;
        if (opcode == 21u && words[at + 2u] == 32u && words[at + 3u] == 0u) uint_type = words[at + 1u];
        if (opcode == 43u && words[at + 1u] == uint_type && words[at + 3u] != 0u &&
            (words[at + 3u] & (words[at + 3u] - 1u)) == 0u)
            found.coverage_bits |= words[at + 3u];
        if (opcode == 252u || opcode == 4416u) found.terminators++;
        if ((opcode == 61u || opcode == 65u) && words[at + 3u] == mask_input) found.mask_reads_of_input++;
    }
    return found;
}


// A vertex shader writing a position, two clip distances, one cull distance and
// five inputs at locations 0 to 4 (location 3 at component 1, location 4 a uint).
constexpr std::uint32_t producer_words[] = {
    0x07230203u, 0x00010300u, 0x00070000u, 0x00000026u, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u,
    0x00000020u, 0x00020011u, 0x00000021u, 0x0003000eu, 0x00000000u, 0x00000001u, 0x000f000fu, 0x00000000u,
    0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u, 0x00000003u, 0x00000004u, 0x00000005u, 0x00000006u,
    0x00000007u, 0x00000008u, 0x00000009u, 0x0000000au, 0x0000000bu, 0x00040047u, 0x00000002u, 0x0000001eu,
    0x00000000u, 0x00040047u, 0x00000003u, 0x0000001eu, 0x00000001u, 0x00040047u, 0x00000004u, 0x0000000bu,
    0x00000000u, 0x00040047u, 0x00000005u, 0x0000000bu, 0x00000003u, 0x00040047u, 0x00000006u, 0x0000000bu,
    0x00000004u, 0x00040047u, 0x00000007u, 0x0000001eu, 0x00000000u, 0x00040047u, 0x00000008u, 0x0000001eu,
    0x00000001u, 0x00040047u, 0x00000009u, 0x0000001eu, 0x00000002u, 0x00040047u, 0x0000000au, 0x0000001eu,
    0x00000003u, 0x00040047u, 0x0000000au, 0x0000001fu, 0x00000001u, 0x00040047u, 0x0000000bu, 0x0000001eu,
    0x00000004u, 0x00020013u, 0x0000000cu, 0x00030021u, 0x0000000du, 0x0000000cu, 0x00030016u, 0x0000000eu,
    0x00000020u, 0x00040015u, 0x0000000fu, 0x00000020u, 0x00000000u, 0x00040017u, 0x00000010u, 0x0000000eu,
    0x00000004u, 0x00040017u, 0x00000011u, 0x0000000eu, 0x00000002u, 0x0004002bu, 0x0000000fu, 0x00000012u,
    0x00000002u, 0x0004002bu, 0x0000000fu, 0x00000013u, 0x00000001u, 0x0004002bu, 0x0000000fu, 0x00000014u,
    0x00000000u, 0x0004001cu, 0x00000015u, 0x0000000eu, 0x00000012u, 0x0004001cu, 0x00000016u, 0x0000000eu,
    0x00000013u, 0x00040020u, 0x00000017u, 0x00000001u, 0x00000010u, 0x00040020u, 0x00000018u, 0x00000001u,
    0x0000000eu, 0x00040020u, 0x00000019u, 0x00000003u, 0x00000010u, 0x00040020u, 0x0000001au, 0x00000003u,
    0x00000015u, 0x00040020u, 0x0000001bu, 0x00000003u, 0x00000016u, 0x00040020u, 0x0000001cu, 0x00000003u,
    0x0000000eu, 0x00040020u, 0x0000001du, 0x00000003u, 0x00000011u, 0x00040020u, 0x0000001eu, 0x00000003u,
    0x0000000fu, 0x0004003bu, 0x00000017u, 0x00000002u, 0x00000001u, 0x0004003bu, 0x00000018u, 0x00000003u,
    0x00000001u, 0x0004003bu, 0x00000019u, 0x00000004u, 0x00000003u, 0x0004003bu, 0x0000001au, 0x00000005u,
    0x00000003u, 0x0004003bu, 0x0000001bu, 0x00000006u, 0x00000003u, 0x0004003bu, 0x0000001cu, 0x00000007u,
    0x00000003u, 0x0004003bu, 0x0000001cu, 0x00000008u, 0x00000003u, 0x0004003bu, 0x0000001cu, 0x00000009u,
    0x00000003u, 0x0004003bu, 0x0000001du, 0x0000000au, 0x00000003u, 0x0004003bu, 0x0000001eu, 0x0000000bu,
    0x00000003u, 0x00050036u, 0x0000000cu, 0x00000001u, 0x00000000u, 0x0000000du, 0x000200f8u, 0x0000001fu,
    0x0004003du, 0x00000010u, 0x00000020u, 0x00000002u, 0x0004003du, 0x0000000eu, 0x00000021u, 0x00000003u,
    0x0003003eu, 0x00000004u, 0x00000020u, 0x0003003eu, 0x00000007u, 0x00000021u, 0x0003003eu, 0x00000008u,
    0x00000021u, 0x0003003eu, 0x00000009u, 0x00000021u, 0x00050050u, 0x00000011u, 0x00000022u, 0x00000021u,
    0x00000021u, 0x0003003eu, 0x0000000au, 0x00000022u, 0x0003003eu, 0x0000000bu, 0x00000012u, 0x00050041u,
    0x0000001cu, 0x00000023u, 0x00000005u, 0x00000014u, 0x0003003eu, 0x00000023u, 0x00000021u, 0x00050041u,
    0x0000001cu, 0x00000024u, 0x00000005u, 0x00000013u, 0x0003003eu, 0x00000024u, 0x00000021u, 0x00050041u,
    0x0000001cu, 0x00000025u, 0x00000006u, 0x00000014u, 0x0003003eu, 0x00000025u, 0x00000021u, 0x000100fdu,
    0x00010038u,
};

// A pixel shader reading location 1 noperspective, locations 2 and 4 flat, the
// rest with perspective, and its clip and cull distances.
constexpr std::uint32_t pixel_words[] = {
    0x07230203u, 0x00010300u, 0x00070000u, 0x0000002fu, 0x00000000u, 0x00020011u, 0x00000001u, 0x00020011u,
    0x00000020u, 0x00020011u, 0x00000021u, 0x0003000eu, 0x00000000u, 0x00000001u, 0x000e000fu, 0x00000004u,
    0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u, 0x00000003u, 0x00000004u, 0x00000005u, 0x00000006u,
    0x00000007u, 0x00000008u, 0x00000009u, 0x0000000au, 0x00030010u, 0x00000001u, 0x00000007u, 0x00040047u,
    0x00000002u, 0x0000000bu, 0x0000000fu, 0x00040047u, 0x00000003u, 0x0000001eu, 0x00000000u, 0x00040047u,
    0x00000004u, 0x0000001eu, 0x00000001u, 0x00030047u, 0x00000004u, 0x0000000du, 0x00040047u, 0x00000005u,
    0x0000001eu, 0x00000002u, 0x00030047u, 0x00000005u, 0x0000000eu, 0x00040047u, 0x00000006u, 0x0000001eu,
    0x00000003u, 0x00040047u, 0x00000006u, 0x0000001fu, 0x00000001u, 0x00040047u, 0x00000007u, 0x0000001eu,
    0x00000004u, 0x00030047u, 0x00000007u, 0x0000000eu, 0x00040047u, 0x00000008u, 0x0000000bu, 0x00000003u,
    0x00040047u, 0x00000009u, 0x0000000bu, 0x00000004u, 0x00040047u, 0x0000000au, 0x0000001eu, 0x00000000u,
    0x00020013u, 0x0000000bu, 0x00030021u, 0x0000000cu, 0x0000000bu, 0x00030016u, 0x0000000du, 0x00000020u,
    0x00040015u, 0x0000000eu, 0x00000020u, 0x00000000u, 0x00040017u, 0x0000000fu, 0x0000000du, 0x00000004u,
    0x00040017u, 0x00000010u, 0x0000000du, 0x00000002u, 0x0004002bu, 0x0000000eu, 0x00000011u, 0x00000002u,
    0x0004002bu, 0x0000000eu, 0x00000012u, 0x00000001u, 0x0004002bu, 0x0000000eu, 0x00000013u, 0x00000000u,
    0x0004001cu, 0x00000014u, 0x0000000du, 0x00000011u, 0x0004001cu, 0x00000015u, 0x0000000du, 0x00000012u,
    0x00040020u, 0x00000016u, 0x00000001u, 0x0000000fu, 0x00040020u, 0x00000017u, 0x00000001u, 0x0000000du,
    0x00040020u, 0x00000018u, 0x00000001u, 0x00000010u, 0x00040020u, 0x00000019u, 0x00000001u, 0x0000000eu,
    0x00040020u, 0x0000001au, 0x00000001u, 0x00000014u, 0x00040020u, 0x0000001bu, 0x00000001u, 0x00000015u,
    0x00040020u, 0x0000001cu, 0x00000003u, 0x0000000fu, 0x0004003bu, 0x00000016u, 0x00000002u, 0x00000001u,
    0x0004003bu, 0x00000017u, 0x00000003u, 0x00000001u, 0x0004003bu, 0x00000017u, 0x00000004u, 0x00000001u,
    0x0004003bu, 0x00000017u, 0x00000005u, 0x00000001u, 0x0004003bu, 0x00000018u, 0x00000006u, 0x00000001u,
    0x0004003bu, 0x00000019u, 0x00000007u, 0x00000001u, 0x0004003bu, 0x0000001au, 0x00000008u, 0x00000001u,
    0x0004003bu, 0x0000001bu, 0x00000009u, 0x00000001u, 0x0004003bu, 0x0000001cu, 0x0000000au, 0x00000003u,
    0x00050036u, 0x0000000bu, 0x00000001u, 0x00000000u, 0x0000000cu, 0x000200f8u, 0x0000001du, 0x0004003du,
    0x0000000fu, 0x0000001eu, 0x00000002u, 0x0004003du, 0x0000000du, 0x0000001fu, 0x00000003u, 0x0004003du,
    0x0000000du, 0x00000020u, 0x00000004u, 0x0004003du, 0x0000000du, 0x00000021u, 0x00000005u, 0x0004003du,
    0x00000010u, 0x00000022u, 0x00000006u, 0x00050051u, 0x0000000du, 0x00000023u, 0x00000022u, 0x00000000u,
    0x0004003du, 0x0000000eu, 0x00000024u, 0x00000007u, 0x00040070u, 0x0000000du, 0x00000025u, 0x00000024u,
    0x00050041u, 0x00000017u, 0x00000026u, 0x00000008u, 0x00000012u, 0x0004003du, 0x0000000du, 0x00000027u,
    0x00000026u, 0x00050041u, 0x00000017u, 0x00000028u, 0x00000009u, 0x00000013u, 0x0004003du, 0x0000000du,
    0x00000029u, 0x00000028u, 0x00050081u, 0x0000000du, 0x0000002au, 0x0000001fu, 0x00000020u, 0x00050081u,
    0x0000000du, 0x0000002bu, 0x00000021u, 0x00000023u, 0x00050081u, 0x0000000du, 0x0000002cu, 0x00000025u,
    0x00000027u, 0x00050081u, 0x0000000du, 0x0000002du, 0x00000029u, 0x0000002cu, 0x00070050u, 0x0000000fu,
    0x0000002eu, 0x0000002au, 0x0000002bu, 0x0000002du, 0x0000001fu, 0x0003003eu, 0x0000000au, 0x0000002eu,
    0x000100fdu, 0x00010038u,
};

constexpr std::uint32_t op_execution_mode = 16u, op_capability = 17u, op_variable = 59u, op_decorate = 71u,
                        op_member_decorate = 72u;
constexpr std::uint32_t decoration_builtin = 11u, decoration_flat = 14u, decoration_location = 30u,
                        decoration_offset = 35u, decoration_no_contraction = 42u;
constexpr std::uint32_t capability_int64 = 11u;
constexpr std::uint32_t builtin_clip_distance = 3u, builtin_cull_distance = 4u;
constexpr std::uint32_t storage_input = 1u, storage_output = 3u, storage_push_constant = 9u;
constexpr std::uint32_t mode_output_vertices = 26u;
constexpr std::uint32_t capability_fragment_barycentric = 5284u;
constexpr std::uint32_t most_ids = 4096u;

// The interface of a module: each variable's storage class, location, built-in
// and whether it is flat, its push constant offsets, its output vertex count,
// whether it computes in 64-bit integers and how many results it keeps from
// contraction.
class Interface {
public:
    Interface(const std::uint32_t *words, std::size_t count)
    {
        bound_ = words[3];
        CHECK(bound_ <= most_ids);
        for (std::size_t at = 5u; at < count && (words[at] >> 16u) != 0u; at += words[at] >> 16u) {
            const std::uint32_t opcode = words[at] & 0xffffu, id = words[at + 1u];
            if (opcode == op_capability && words[at + 1u] == capability_fragment_barycentric) barycentric_ = true;
            if (opcode == op_capability && words[at + 1u] == capability_int64) int64_ = true;
            if (opcode == op_execution_mode && words[at + 2u] == mode_output_vertices) output_vertices_ = words[at + 3u];
            if (opcode == op_variable && words[at + 2u] < most_ids) storage_[words[at + 2u]] = words[at + 3u] + 1u;
            if (opcode == op_member_decorate && words[at + 3u] == decoration_offset && offsets_ < 8u)
                offset_[offsets_++] = words[at + 4u];
            if (opcode != op_decorate || id >= most_ids) continue;
            if (words[at + 2u] == decoration_location) location_[id] = words[at + 3u] + 1u;
            if (words[at + 2u] == decoration_builtin) builtin_[id] = words[at + 3u] + 1u;
            if (words[at + 2u] == decoration_flat) flat_[id] = true;
            if (words[at + 2u] == decoration_no_contraction) exact_++;
        }
    }

    bool          barycentric() const { return barycentric_; }
    bool          int64() const { return int64_; }
    std::uint32_t exact() const { return exact_; }
    bool          flat(std::uint32_t id) const { return id < most_ids && flat_[id]; }
    std::uint32_t output_vertices() const { return output_vertices_; }

    std::uint32_t variables(std::uint32_t storage) const
    {
        std::uint32_t found = 0u;
        for (std::uint32_t id = 0u; id < bound_ && id < most_ids; id++) found += storage_[id] == storage + 1u ? 1u : 0u;
        return found;
    }

    std::uint32_t at_location(std::uint32_t storage, std::uint32_t location) const
    {
        for (std::uint32_t id = 0u; id < bound_ && id < most_ids; id++)
            if (storage_[id] == storage + 1u && location_[id] == location + 1u) return id;
        return 0u;
    }

    std::uint32_t builtins(std::uint32_t storage, std::uint32_t builtin) const
    {
        std::uint32_t found = 0u;
        for (std::uint32_t id = 0u; id < bound_ && id < most_ids; id++)
            found += storage_[id] == storage + 1u && builtin_[id] == builtin + 1u ? 1u : 0u;
        return found;
    }

    bool pushes_at(std::uint32_t offset) const
    {
        for (std::uint32_t i = 0u; i < offsets_; i++)
            if (offset_[i] == offset) return true;
        return false;
    }

private:
    std::uint32_t bound_ = 0u;
    bool          barycentric_ = false;
    bool          int64_ = false;
    std::uint32_t exact_ = 0u;
    bool          flat_[most_ids] = {};
    std::uint32_t output_vertices_ = 0u;
    std::uint32_t storage_[most_ids] = {};
    std::uint32_t location_[most_ids] = {};
    std::uint32_t builtin_[most_ids] = {};
    std::uint32_t offset_[8] = {};
    std::uint32_t offsets_ = 0u;
};

// A geometry shader emitting a triangle of three vertices, its position a
// variable of its own.
constexpr std::uint32_t geometry_words[] = {
    0x07230203u, 0x00010000u, 0x00070000u, 0x0000001au, 0x00000000u, 0x00020011u, 0x00000002u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0008000fu, 0x00000003u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u,
    0x00000003u, 0x00000004u, 0x00030010u, 0x00000001u, 0x00000016u, 0x00040010u, 0x00000001u, 0x00000000u,
    0x00000001u, 0x00030010u, 0x00000001u, 0x0000001du, 0x00040010u, 0x00000001u, 0x0000001au, 0x00000003u,
    0x00040047u, 0x00000002u, 0x0000000bu, 0x00000000u, 0x00040047u, 0x00000003u, 0x0000000bu, 0x00000000u,
    0x00040047u, 0x00000004u, 0x0000001eu, 0x00000000u, 0x00020013u, 0x00000005u, 0x00030021u, 0x00000006u,
    0x00000005u, 0x00030016u, 0x00000007u, 0x00000020u, 0x00040017u, 0x00000008u, 0x00000007u, 0x00000004u,
    0x00040015u, 0x00000009u, 0x00000020u, 0x00000000u, 0x0004002bu, 0x00000009u, 0x0000000au, 0x00000003u,
    0x00040015u, 0x0000000bu, 0x00000020u, 0x00000001u, 0x0004002bu, 0x0000000bu, 0x0000000cu, 0x00000000u,
    0x0004002bu, 0x0000000bu, 0x0000000du, 0x00000001u, 0x0004002bu, 0x0000000bu, 0x0000000eu, 0x00000002u,
    0x0004001cu, 0x0000000fu, 0x00000008u, 0x0000000au, 0x00040020u, 0x00000010u, 0x00000001u, 0x0000000fu,
    0x0004003bu, 0x00000010u, 0x00000002u, 0x00000001u, 0x00040020u, 0x00000011u, 0x00000001u, 0x00000008u,
    0x00040020u, 0x00000012u, 0x00000003u, 0x00000008u, 0x0004003bu, 0x00000012u, 0x00000003u, 0x00000003u,
    0x0004003bu, 0x00000012u, 0x00000004u, 0x00000003u, 0x00050036u, 0x00000005u, 0x00000001u, 0x00000000u,
    0x00000006u, 0x000200f8u, 0x00000013u, 0x00050041u, 0x00000011u, 0x00000014u, 0x00000002u, 0x0000000cu,
    0x0004003du, 0x00000008u, 0x00000015u, 0x00000014u, 0x0003003eu, 0x00000003u, 0x00000015u, 0x0003003eu,
    0x00000004u, 0x00000015u, 0x000100dau, 0x00050041u, 0x00000011u, 0x00000016u, 0x00000002u, 0x0000000du,
    0x0004003du, 0x00000008u, 0x00000017u, 0x00000016u, 0x0003003eu, 0x00000003u, 0x00000017u, 0x0003003eu,
    0x00000004u, 0x00000017u, 0x000100dau, 0x00050041u, 0x00000011u, 0x00000018u, 0x00000002u, 0x0000000eu,
    0x0004003du, 0x00000008u, 0x00000019u, 0x00000018u, 0x0003003eu, 0x00000003u, 0x00000019u, 0x0003003eu,
    0x00000004u, 0x00000019u, 0x000100dau, 0x000100dbu, 0x000100fdu, 0x00010038u,
};

// A vertex shader writing its position in its entry point and in a function
// it calls.
constexpr std::uint32_t vertex_words[] = {
    0x07230203u, 0x00010000u, 0x00070000u, 0x00000010u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0007000fu, 0x00000000u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u,
    0x00000003u, 0x00040047u, 0x00000002u, 0x0000001eu, 0x00000000u, 0x00040047u, 0x00000003u, 0x0000000bu,
    0x00000000u, 0x00020013u, 0x00000004u, 0x00030021u, 0x00000005u, 0x00000004u, 0x00030016u, 0x00000006u,
    0x00000020u, 0x00040017u, 0x00000007u, 0x00000006u, 0x00000004u, 0x00040020u, 0x00000008u, 0x00000001u,
    0x00000007u, 0x0004003bu, 0x00000008u, 0x00000002u, 0x00000001u, 0x00040020u, 0x00000009u, 0x00000003u,
    0x00000007u, 0x0004003bu, 0x00000009u, 0x00000003u, 0x00000003u, 0x00050036u, 0x00000004u, 0x00000001u,
    0x00000000u, 0x00000005u, 0x000200f8u, 0x0000000au, 0x0004003du, 0x00000007u, 0x0000000bu, 0x00000002u,
    0x0003003eu, 0x00000003u, 0x0000000bu, 0x00040039u, 0x00000004u, 0x0000000cu, 0x0000000du, 0x000100fdu,
    0x00010038u, 0x00050036u, 0x00000004u, 0x0000000du, 0x00000000u, 0x00000005u, 0x000200f8u, 0x0000000eu,
    0x0004003du, 0x00000007u, 0x0000000fu, 0x00000002u, 0x0003003eu, 0x00000003u, 0x0000000fu, 0x000100fdu,
    0x00010038u,
};

// A pixel shader reading push data from a block declared before any vector
// type, without the GLSL instruction set.
constexpr std::uint32_t pushing_words[] = {
    0x07230203u, 0x00010000u, 0x00070000u, 0x00000012u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0006000fu, 0x00000004u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u,
    0x00030010u, 0x00000001u, 0x00000007u, 0x00040047u, 0x00000002u, 0x0000001eu, 0x00000000u, 0x00030047u,
    0x00000003u, 0x00000002u, 0x00050048u, 0x00000003u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00050048u,
    0x00000003u, 0x00000001u, 0x00000023u, 0x00000004u, 0x00020013u, 0x00000004u, 0x00030021u, 0x00000005u,
    0x00000004u, 0x00030016u, 0x00000006u, 0x00000020u, 0x0004001eu, 0x00000003u, 0x00000006u, 0x00000006u,
    0x00040020u, 0x00000007u, 0x00000009u, 0x00000003u, 0x0004003bu, 0x00000007u, 0x00000008u, 0x00000009u,
    0x00040017u, 0x00000009u, 0x00000006u, 0x00000004u, 0x00040015u, 0x0000000au, 0x00000020u, 0x00000001u,
    0x0004002bu, 0x0000000au, 0x0000000bu, 0x00000001u, 0x00040020u, 0x0000000cu, 0x00000009u, 0x00000006u,
    0x00040020u, 0x0000000du, 0x00000003u, 0x00000009u, 0x0004003bu, 0x0000000du, 0x00000002u, 0x00000003u,
    0x00050036u, 0x00000004u, 0x00000001u, 0x00000000u, 0x00000005u, 0x000200f8u, 0x0000000eu, 0x00050041u,
    0x0000000cu, 0x0000000fu, 0x00000008u, 0x0000000bu, 0x0004003du, 0x00000006u, 0x00000010u, 0x0000000fu,
    0x00070050u, 0x00000009u, 0x00000011u, 0x00000010u, 0x00000010u, 0x00000010u, 0x00000010u, 0x0003003eu,
    0x00000002u, 0x00000011u, 0x000100fdu, 0x00010038u,
};

// The same pixel shader with a structure holding its push data block.
constexpr std::uint32_t tangled_words[] = {
    0x07230203u, 0x00010000u, 0x00070000u, 0x00000013u, 0x00000000u, 0x00020011u, 0x00000001u, 0x0003000eu,
    0x00000000u, 0x00000001u, 0x0006000fu, 0x00000004u, 0x00000001u, 0x6e69616du, 0x00000000u, 0x00000002u,
    0x00030010u, 0x00000001u, 0x00000007u, 0x00040047u, 0x00000002u, 0x0000001eu, 0x00000000u, 0x00030047u,
    0x00000003u, 0x00000002u, 0x00050048u, 0x00000003u, 0x00000000u, 0x00000023u, 0x00000000u, 0x00050048u,
    0x00000003u, 0x00000001u, 0x00000023u, 0x00000004u, 0x00020013u, 0x00000004u, 0x00030021u, 0x00000005u,
    0x00000004u, 0x00030016u, 0x00000006u, 0x00000020u, 0x0004001eu, 0x00000003u, 0x00000006u, 0x00000006u,
    0x00040020u, 0x00000007u, 0x00000009u, 0x00000003u, 0x0004003bu, 0x00000007u, 0x00000008u, 0x00000009u,
    0x0003001eu, 0x00000009u, 0x00000003u, 0x00040017u, 0x0000000au, 0x00000006u, 0x00000004u, 0x00040015u,
    0x0000000bu, 0x00000020u, 0x00000001u, 0x0004002bu, 0x0000000bu, 0x0000000cu, 0x00000001u, 0x00040020u,
    0x0000000du, 0x00000009u, 0x00000006u, 0x00040020u, 0x0000000eu, 0x00000003u, 0x0000000au, 0x0004003bu,
    0x0000000eu, 0x00000002u, 0x00000003u, 0x00050036u, 0x00000004u, 0x00000001u, 0x00000000u, 0x00000005u,
    0x000200f8u, 0x0000000fu, 0x00050041u, 0x0000000du, 0x00000010u, 0x00000008u, 0x0000000cu, 0x0004003du,
    0x00000006u, 0x00000011u, 0x00000010u, 0x00070050u, 0x0000000au, 0x00000012u, 0x00000011u, 0x00000011u,
    0x00000011u, 0x00000011u, 0x0003003eu, 0x00000002u, 0x00000012u, 0x000100fdu, 0x00010038u,
};

constexpr std::uint32_t op_ext_inst_import = 11u, op_type_struct = 30u, op_type_pointer = 32u, op_store = 62u;
constexpr std::uint32_t decoration_per_vertex = 5285u;

std::uint32_t stores_into(const Words &words, std::uint32_t target)
{
    std::uint32_t found = 0u;
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_store && words.data[at + 1u] == target) found++;
    return found;
}

bool per_vertex(const Words &words, std::uint32_t id)
{
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_decorate && words.data[at + 1u] == id &&
            words.data[at + 2u] == decoration_per_vertex)
            return true;
    return false;
}

bool imports_glsl(const Words &words)
{
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_ext_inst_import &&
            std::memcmp(&words.data[at + 2u], "GLSL.std.450", 12u) == 0)
            return true;
    return false;
}

// The push data variables and the members of the structure behind the last.
struct PushData {
    std::uint32_t variables = 0u;
    std::uint32_t members = 0u;
};

PushData push_data(const Words &words)
{
    PushData      found;
    std::uint32_t pointer = 0u, block = 0u;
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_variable && words.data[at + 3u] == storage_push_constant) {
            found.variables++;
            pointer = words.data[at + 1u];
        }
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_type_pointer && words.data[at + 1u] == pointer) block = words.data[at + 3u];
    for (std::size_t at = 5u; at < words.count && (words.data[at] >> 16u) != 0u; at += words.data[at] >> 16u)
        if ((words.data[at] & 0xffffu) == op_type_struct && words.data[at + 1u] == block)
            found.members = (words.data[at] >> 16u) - 2u;
    return found;
}

struct Planned {
    av_lc_varying       varyings[32] = {};
    std::uint32_t       count = 0u;
    av_fc_pixel_inputs  inputs = {};
    av_fc_layout        layout = {};
};

void plan(Planned &planned)
{
    CHECK_EQ(av_lc_reflect(producer_words, std::size(producer_words), AV_LC_SC_OUTPUT, planned.varyings, 32u,
                           &planned.count),
             int(AV_LC_OK));
    CHECK_EQ(av_fc_reflect_pixel_inputs(pixel_words, std::size(pixel_words), &planned.inputs), int(AV_FC_OK));
    av_fc_plan_layout(planned.varyings, planned.count, &planned.inputs, &planned.layout);
}

}

TEST(forced_coverage_spirv, a_pixel_shader_reading_its_coverage_reads_the_mask_it_computes_for_every_forced_sample)
{
    const Shape before = shape_of(mask_words, std::size(mask_words));
    CHECK_EQ(before.sample_masks, 1u);
    CHECK(before.mask_reads_of_input >= 1u);
    for (const std::uint32_t samples : {2u, 4u, 8u, 16u}) {
        Words patched;
        CHECK_EQ(av_fc_compute_coverage(mask_words, std::size(mask_words), samples, nullptr, nullptr, 0u, &patched.data, &patched.count),
                 int(AV_FC_OK));
        CHECK(valid(patched));
        const Shape after = shape_of(patched.data, patched.count);
        CHECK(after.barycentric_capability);
        CHECK_EQ(after.barycentric_inputs, 1u);
        CHECK_EQ(after.terminators, 1u);
        CHECK_EQ(after.mask_reads_of_input, 0u);
        CHECK_EQ(after.interface, before.interface + 1u);
        CHECK_EQ(after.coverage_bits & ((samples == 16u ? 0xffffu : (1u << samples) - 1u)),
                 samples == 16u ? 0xffffu : (1u << samples) - 1u);
    }
}

TEST(forced_coverage_spirv, a_pixel_shader_that_ignores_its_coverage_still_runs_only_where_a_forced_sample_is_covered)
{
    Words patched;
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 16u, nullptr, nullptr, 0u, &patched.data, &patched.count), int(AV_FC_OK));
    CHECK(valid(patched));
    const Shape after = shape_of(patched.data, patched.count);
    CHECK(after.barycentric_capability);
    CHECK_EQ(after.barycentric_inputs, 1u);
    CHECK_EQ(after.terminators, 1u);
    CHECK_EQ(after.sample_masks, 0u);
}

TEST(forced_coverage_spirv, a_count_without_a_standard_pattern_or_a_module_that_is_not_spirv_is_refused)
{
    Words patched;
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 3u, nullptr, nullptr, 0u, &patched.data, &patched.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(patched.data == nullptr);
    const std::uint32_t garbage[] = {0x12345678u, 0u, 0u, 1u, 0u};
    CHECK_EQ(av_fc_compute_coverage(garbage, std::size(garbage), 16u, nullptr, nullptr, 0u, &patched.data, &patched.count),
             int(AV_FC_MALFORMED));
    CHECK(patched.data == nullptr);
}

TEST(forced_coverage_spirv, reflecting_a_pixel_shader_finds_how_it_interpolates_each_input_and_the_distances_it_reads)
{
    av_fc_pixel_inputs inputs;
    CHECK_EQ(av_fc_reflect_pixel_inputs(pixel_words, std::size(pixel_words), &inputs), int(AV_FC_OK));
    CHECK_EQ(inputs.next_location, 5u);
    CHECK_EQ(inputs.no_perspective[1], 1u);
    CHECK_EQ(inputs.flat[2], 1u);
    CHECK_EQ(inputs.flat[4], 1u);
    CHECK_EQ(inputs.flat[0] | inputs.no_perspective[0] | inputs.flat[3] | inputs.no_perspective[3], 0u);
    CHECK_EQ(inputs.clip_distances, 2u);
    CHECK_EQ(inputs.cull_distances, 1u);
    CHECK_EQ(inputs.clip_interpolation, 0u);
    CHECK_EQ(av_fc_reflect_pixel_inputs(producer_words, std::size(producer_words), &inputs), int(AV_FC_UNSUPPORTED));
    const std::uint32_t garbage[] = {0x12345678u, 0u, 0u, 1u, 0u};
    CHECK_EQ(av_fc_reflect_pixel_inputs(garbage, std::size(garbage), &inputs), int(AV_FC_MALFORMED));
}

TEST(forced_coverage_spirv, the_distances_triangle_and_barycentrics_follow_every_location_either_stage_uses)
{
    Planned planned;
    plan(planned);
    CHECK_EQ(planned.layout.clip_location, 5u);
    CHECK_EQ(planned.layout.cull_location, 7u);
    CHECK_EQ(planned.layout.location, 8u);
    CHECK_EQ(planned.layout.clip_planes, 2u);
    CHECK_EQ(planned.layout.cull_planes, 1u);
    CHECK_EQ(planned.layout.end, 12u);
    CHECK_EQ(av_fc_output_components(planned.varyings, planned.count, &planned.layout), 53u);
    planned.inputs.next_location = 12u;
    av_fc_plan_layout(planned.varyings, planned.count, &planned.inputs, &planned.layout);
    CHECK_EQ(planned.layout.clip_location, 12u);
    CHECK_EQ(planned.layout.location, 15u);
}

TEST(forced_coverage_spirv, the_dilation_is_half_a_pixel_and_two_steps_of_the_subpixel_grid_but_at_least_four_256ths)
{
    av_fc_viewport viewport;
    av_fc_plan_viewport(8u, 16u, 1, &viewport);
    CHECK(viewport.dilation == 132.0f / 256.0f);
    CHECK(viewport.subpixels == 256.0f);
    CHECK_EQ(viewport.push_offset, 16u);
    av_fc_plan_viewport(12u, 0u, 1, &viewport);
    CHECK(viewport.dilation == 132.0f / 256.0f);
    CHECK(viewport.subpixels == 4096.0f);
    av_fc_plan_viewport(6u, 0u, 1, &viewport);
    CHECK(viewport.dilation == 136.0f / 256.0f);
    CHECK(viewport.subpixels == 64.0f);
    av_fc_plan_viewport(4u, 0u, 1, &viewport);
    CHECK(viewport.dilation == 160.0f / 256.0f);
    CHECK(viewport.subpixels == 16.0f);
    av_fc_plan_viewport(20u, 32u, 0, &viewport);
    CHECK(viewport.dilation == 0.0f);
    CHECK(viewport.subpixels == 65536.0f);
    CHECK_EQ(viewport.push_offset, 32u);
}

// The triangle in fixed point goes out at the layout's location and the next,
// computed without contraction in 64-bit integers, its barycentrics after
// them, then its clip distances.
void check_triangle_outputs(const Interface &found, const av_fc_layout &layout)
{
    CHECK(found.at_location(storage_output, layout.location) != 0u);
    CHECK(found.at_location(storage_output, layout.location + 1u) != 0u);
    CHECK(found.at_location(storage_output, layout.location + 2u) != 0u);
    CHECK(found.at_location(storage_output, layout.location + 3u) != 0u);
    CHECK(found.int64());
    CHECK(found.exact() > 0u);
}

TEST(forced_coverage_spirv, the_geometry_stage_dilates_each_triangle_into_nine_points_from_the_viewport_it_is_pushed)
{
    Planned planned;
    plan(planned);
    av_fc_viewport viewport;
    av_fc_plan_viewport(8u, 16u, 1, &viewport);
    Words stage;
    CHECK_EQ(av_fc_build_geometry_shader(planned.varyings, planned.count, &planned.inputs, &planned.layout, &viewport,
                                         &stage.data, &stage.count),
             int(AV_FC_OK));
    CHECK(valid(stage));
    const Interface found(stage.data, stage.count);
    CHECK_EQ(found.output_vertices(), 9u);
    CHECK_EQ(found.variables(storage_push_constant), 1u);
    CHECK(found.pushes_at(16u));
    for (std::uint32_t location = 0u; location < 5u; location++) CHECK(found.at_location(storage_output, location) != 0u);
    CHECK(found.at_location(storage_output, planned.layout.clip_location) != 0u);
    CHECK(found.at_location(storage_output, planned.layout.cull_location) != 0u);
    check_triangle_outputs(found, planned.layout);
    CHECK_EQ(found.builtins(storage_output, builtin_clip_distance), 0u);
    CHECK_EQ(found.builtins(storage_output, builtin_cull_distance), 0u);
    CHECK_EQ(found.builtins(storage_input, builtin_clip_distance), 1u);
}

TEST(forced_coverage_spirv, without_dilation_the_geometry_stage_emits_each_triangle_as_it_is_placed_from_the_viewport)
{
    Planned planned;
    plan(planned);
    av_fc_viewport viewport;
    av_fc_plan_viewport(8u, 32u, 0, &viewport);
    Words stage;
    CHECK_EQ(av_fc_build_geometry_shader(planned.varyings, planned.count, &planned.inputs, &planned.layout, &viewport,
                                         &stage.data, &stage.count),
             int(AV_FC_OK));
    CHECK(valid(stage));
    const Interface found(stage.data, stage.count);
    CHECK_EQ(found.output_vertices(), 3u);
    CHECK_EQ(found.variables(storage_push_constant), 1u);
    CHECK(found.pushes_at(32u));
    check_triangle_outputs(found, planned.layout);
}

TEST(forced_coverage_spirv, a_pixel_shader_fed_by_the_geometry_stage_reads_its_triangle_barycentrics_and_distances_at_the_layout)
{
    Planned planned;
    plan(planned);
    Words patched;
    CHECK_EQ(av_fc_compute_coverage(pixel_words, std::size(pixel_words), 16u, &planned.layout, nullptr, 0u, &patched.data,
                                    &patched.count),
             int(AV_FC_OK));
    CHECK(valid(patched));
    const Interface found(patched.data, patched.count);
    CHECK(!found.barycentric());
    CHECK(found.int64());
    for (std::uint32_t at = 0u; at < 2u; at++) {
        const std::uint32_t triangle = found.at_location(storage_input, planned.layout.location + at);
        CHECK(triangle != 0u);
        CHECK(found.flat(triangle));
    }
    CHECK(found.at_location(storage_input, planned.layout.location + 2u) != 0u);
    CHECK(found.at_location(storage_input, planned.layout.location + 3u) != 0u);
    CHECK(found.at_location(storage_input, planned.layout.clip_location) != 0u);
    CHECK(found.at_location(storage_input, planned.layout.cull_location) != 0u);
    CHECK_EQ(found.builtins(storage_input, builtin_clip_distance), 0u);
    CHECK_EQ(found.builtins(storage_input, builtin_cull_distance), 0u);
    CHECK_EQ(shape_of(patched.data, patched.count).terminators, 1u);

    Words masked;
    planned.layout.clip_planes = 0u;
    CHECK_EQ(av_fc_compute_coverage(mask_words, std::size(mask_words), 4u, &planned.layout, nullptr, 0u, &masked.data, &masked.count),
             int(AV_FC_OK));
    CHECK(valid(masked));
    CHECK_EQ(shape_of(masked.data, masked.count).mask_reads_of_input, 0u);
    CHECK(!Interface(masked.data, masked.count).barycentric());
    CHECK(Interface(masked.data, masked.count).int64());
}

TEST(forced_coverage_spirv, more_clip_planes_than_two_vectors_hold_or_a_producer_without_a_position_is_refused)
{
    Planned planned;
    plan(planned);
    planned.layout.clip_planes = 9u;
    av_fc_viewport viewport;
    av_fc_plan_viewport(8u, 16u, 0, &viewport);
    Words refused;
    CHECK_EQ(av_fc_compute_coverage(pixel_words, std::size(pixel_words), 16u, &planned.layout, nullptr, 0u, &refused.data,
                                    &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);
    CHECK_EQ(av_fc_build_geometry_shader(planned.varyings, planned.count, &planned.inputs, &planned.layout, &viewport,
                                         &refused.data, &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);

    Planned headless;
    plan(headless);
    std::uint32_t kept = 0u;
    for (std::uint32_t i = 0u; i < headless.count; i++)
        if (headless.varyings[i].kind != AV_LC_KIND_POSITION) headless.varyings[kept++] = headless.varyings[i];
    CHECK_EQ(kept + 1u, headless.count);
    CHECK_EQ(av_fc_build_geometry_shader(headless.varyings, kept, &headless.inputs, &headless.layout, &viewport,
                                         &refused.data, &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);
}

TEST(forced_coverage_spirv, a_geometry_shader_hands_each_vertex_clip_position_where_it_emits_the_vertex)
{
    Words         handed;
    std::uint32_t emitted = 0u;
    CHECK_EQ(av_fc_hand_positions(geometry_words, std::size(geometry_words), AV_FC_MODEL_GEOMETRY, 1u, &handed.data,
                                  &handed.count, &emitted),
             int(AV_FC_OK));
    CHECK(valid(handed));
    CHECK_EQ(emitted, 3u);
    const std::uint32_t position = Interface(handed.data, handed.count).at_location(storage_output, 1u);
    CHECK(position != 0u);
    CHECK_EQ(stores_into(handed, position), 3u);
}

TEST(forced_coverage_spirv, a_vertex_stage_hands_its_clip_position_where_its_entry_point_returns)
{
    Words         handed;
    std::uint32_t emitted = 1u;
    CHECK_EQ(av_fc_hand_positions(vertex_words, std::size(vertex_words), AV_FC_MODEL_VERTEX, 0u, &handed.data,
                                  &handed.count, &emitted),
             int(AV_FC_OK));
    CHECK(valid(handed));
    CHECK_EQ(emitted, 0u);
    const std::uint32_t position = Interface(handed.data, handed.count).at_location(storage_output, 0u);
    CHECK(position != 0u);
    CHECK_EQ(stores_into(handed, position), 1u);
}

TEST(forced_coverage_spirv, a_stage_without_a_position_or_an_entry_point_of_the_model_hands_nothing)
{
    Words         handed;
    std::uint32_t emitted = 0u;
    CHECK_EQ(av_fc_hand_positions(pushing_words, std::size(pushing_words), AV_FC_MODEL_FRAGMENT, 0u, &handed.data,
                                  &handed.count, &emitted),
             int(AV_FC_UNSUPPORTED));
    CHECK(handed.data == nullptr);
    CHECK_EQ(av_fc_hand_positions(vertex_words, std::size(vertex_words), AV_FC_MODEL_GEOMETRY, 0u, &handed.data,
                                  &handed.count, &emitted),
             int(AV_FC_UNSUPPORTED));
    CHECK(handed.data == nullptr);
    const std::uint32_t garbage[] = {0x12345678u, 0u, 0u, 1u, 0u};
    CHECK_EQ(av_fc_hand_positions(garbage, std::size(garbage), AV_FC_MODEL_VERTEX, 0u, &handed.data, &handed.count,
                                  &emitted),
             int(AV_FC_MALFORMED));
    CHECK(handed.data == nullptr);
}

TEST(forced_coverage_spirv, a_pixel_shader_placing_its_triangle_or_point_reads_each_vertex_and_the_viewport_after_its_push_data)
{
    for (const std::uint32_t primitive : {std::uint32_t(AV_FC_PRIMITIVE_TRIANGLE), std::uint32_t(AV_FC_PRIMITIVE_POINT)}) {
        const av_fc_vertices vertices = {2u, 16u, primitive};
        Words                placed;
        CHECK_EQ(av_fc_compute_coverage(pushing_words, std::size(pushing_words), 16u, nullptr, &vertices, 0u,
                                        &placed.data, &placed.count),
                 int(AV_FC_OK));
        CHECK(valid(placed));
        const Interface found(placed.data, placed.count);
        CHECK(found.barycentric());
        CHECK(found.int64());
        CHECK(found.exact() >= 8u);
        CHECK(per_vertex(placed, found.at_location(storage_input, 2u)));
        CHECK(found.pushes_at(16u));
        CHECK_EQ(push_data(placed).variables, 1u);
        CHECK_EQ(push_data(placed).members, 3u);
        CHECK(imports_glsl(placed));
        CHECK_EQ(shape_of(placed.data, placed.count).terminators, 1u);
    }
}

TEST(forced_coverage_spirv, a_pixel_shader_without_push_data_reads_the_viewport_from_a_block_of_its_own)
{
    const av_fc_vertices vertices = {1u, 32u, AV_FC_PRIMITIVE_TRIANGLE};
    Words                placed;
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 8u, nullptr, &vertices, 0u, &placed.data,
                                    &placed.count),
             int(AV_FC_OK));
    CHECK(valid(placed));
    CHECK(Interface(placed.data, placed.count).pushes_at(32u));
    CHECK_EQ(push_data(placed).variables, 1u);
    CHECK_EQ(push_data(placed).members, 1u);
    CHECK_EQ(shape_of(placed.data, placed.count).interface, shape_of(plain_words, std::size(plain_words)).interface + 3u);
}

TEST(forced_coverage_spirv, push_data_another_type_holds_vertices_beside_a_layout_or_an_unknown_primitive_are_refused)
{
    av_fc_vertices vertices = {2u, 16u, AV_FC_PRIMITIVE_TRIANGLE};
    Words          refused;
    CHECK_EQ(av_fc_compute_coverage(tangled_words, std::size(tangled_words), 16u, nullptr, &vertices, 0u, &refused.data,
                                    &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);
    Planned planned;
    plan(planned);
    CHECK_EQ(av_fc_compute_coverage(pixel_words, std::size(pixel_words), 16u, &planned.layout, &vertices, 0u,
                                    &refused.data, &refused.count),
             int(AV_FC_UNSUPPORTED));
    vertices.primitive = AV_FC_PRIMITIVE_POINT + 1u;
    CHECK_EQ(av_fc_compute_coverage(pushing_words, std::size(pushing_words), 16u, nullptr, &vertices, 0u, &refused.data,
                                    &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);
}

TEST(forced_coverage_spirv, without_per_vertex_inputs_each_sample_takes_the_coverage_of_the_nearest_device_sample)
{
    Words mapped;
    CHECK_EQ(av_fc_compute_coverage(mask_words, std::size(mask_words), 16u, nullptr, nullptr, 4u, &mapped.data,
                                    &mapped.count),
             int(AV_FC_OK));
    CHECK(valid(mapped));
    const Shape read = shape_of(mapped.data, mapped.count);
    CHECK(!read.barycentric_capability);
    CHECK_EQ(read.sample_masks, 1u);
    CHECK_EQ(read.mask_reads_of_input, 1u);

    Words declared;
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 8u, nullptr, nullptr, 1u, &declared.data,
                                    &declared.count),
             int(AV_FC_OK));
    CHECK(valid(declared));
    CHECK_EQ(shape_of(declared.data, declared.count).sample_masks, 1u);
    CHECK(!Interface(declared.data, declared.count).barycentric());

    Words               refused;
    const av_fc_vertices vertices = {0u, 32u, AV_FC_PRIMITIVE_TRIANGLE};
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 8u, nullptr, nullptr, 3u, &refused.data,
                                    &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK_EQ(av_fc_compute_coverage(plain_words, std::size(plain_words), 8u, nullptr, &vertices, 4u, &refused.data,
                                    &refused.count),
             int(AV_FC_UNSUPPORTED));
    CHECK(refused.data == nullptr);

    for (std::uint32_t sample = 0u; sample < 4u; sample++) CHECK_EQ(av_fc_nearest_sample(4u, sample, 4u), sample);
    CHECK_EQ(av_fc_nearest_sample(16u, 0u, 4u), 3u);
    CHECK_EQ(av_fc_nearest_sample(16u, 1u, 4u), 0u);
    CHECK_EQ(av_fc_nearest_sample(16u, 5u, 1u), 0u);
}
