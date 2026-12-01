#include "executor/opencl/cl_sampler_arguments.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

ClSamplerArguments::ClSamplerArguments(const cl_sampler_properties *properties)
    : modes_{}, properties_(properties)
{
    AV_SCOPE("ClSamplerArguments::ClSamplerArguments");
}

ClSamplerArguments::ClSamplerArguments(cl_bool normalized, cl_addressing_mode addressing, cl_filter_mode filter)
    : modes_{CL_SAMPLER_NORMALIZED_COORDS, normalized, CL_SAMPLER_ADDRESSING_MODE, addressing, CL_SAMPLER_FILTER_MODE,
             filter, 0u},
      properties_(modes_)
{
    AV_SCOPE("ClSamplerArguments::ClSamplerArguments");
}

bool ClSamplerArguments::valid() const
{
    AV_SCOPE("ClSamplerArguments::valid");
    if (properties_ == nullptr) return true;
    bool normalized_seen = false;
    bool addressing_seen = false;
    bool filter_seen = false;
    for (const cl_sampler_properties *pair = properties_; pair[0] != 0; pair += 2) {
        const cl_sampler_properties value = pair[1];
        if (pair[0] == CL_SAMPLER_NORMALIZED_COORDS) {
            if (normalized_seen || (value != CL_FALSE && value != CL_TRUE)) return false;
            normalized_seen = true;
        } else if (pair[0] == CL_SAMPLER_ADDRESSING_MODE) {
            if (addressing_seen || value < CL_ADDRESS_NONE || value > CL_ADDRESS_MIRRORED_REPEAT) return false;
            addressing_seen = true;
        } else if (pair[0] == CL_SAMPLER_FILTER_MODE) {
            if (filter_seen || (value != CL_FILTER_NEAREST && value != CL_FILTER_LINEAR)) return false;
            filter_seen = true;
        } else {
            return false;
        }
    }
    return true;
}

}
