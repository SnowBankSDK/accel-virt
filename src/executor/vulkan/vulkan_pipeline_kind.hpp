#ifndef AV_VULKAN_PIPELINE_KIND_HPP
#define AV_VULKAN_PIPELINE_KIND_HPP

#include <stdint.h>

namespace av {

// What a pipeline was made as, held as its registry detail. The driver takes a pipeline as the kind a bind point or a
// library link names without looking, so binds and links are judged by this; none is the kind no bind point has.
enum class VulkanPipelineKind : uint8_t { none, graphics, graphics_library, compute, ray_tracing, ray_tracing_library };

// The detail of a pipeline holds its kind in its low byte and, from this bit up, the shader stages it runs; a pipeline
// binary's detail holds the stages of what it was made from in the same place.
constexpr uint32_t pipeline_stages_shift = 32u;
constexpr uint64_t pipeline_kind_mask = 0xFFu;

}

#endif
