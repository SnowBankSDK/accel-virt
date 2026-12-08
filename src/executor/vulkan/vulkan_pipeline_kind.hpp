#ifndef AV_VULKAN_PIPELINE_KIND_HPP
#define AV_VULKAN_PIPELINE_KIND_HPP

#include <stdint.h>

namespace av {

// What a pipeline was made as, held as its registry detail. The driver takes a pipeline as the kind a bind point or a
// library link names without looking, so binds and links are judged by this; none is the kind no bind point has.
enum class VulkanPipelineKind : uint8_t { none, graphics, graphics_library, compute, ray_tracing, ray_tracing_library };

}

#endif
