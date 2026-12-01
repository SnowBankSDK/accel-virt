#ifndef AV_DEVICE_EXECUTOR_CL_SAMPLER_ARGUMENTS_HPP
#define AV_DEVICE_EXECUTOR_CL_SAMPLER_ARGUMENTS_HPP

#include <CL/cl.h>

namespace av {

class ClSamplerArguments {
public:
    explicit ClSamplerArguments(const cl_sampler_properties *properties);
    ClSamplerArguments(cl_bool normalized, cl_addressing_mode addressing, cl_filter_mode filter);
    ClSamplerArguments(const ClSamplerArguments &) = delete;
    ClSamplerArguments &operator=(const ClSamplerArguments &) = delete;

    [[nodiscard]] bool valid() const;

private:
    static constexpr unsigned mode_entries = 7u;

    cl_sampler_properties        modes_[mode_entries];
    const cl_sampler_properties *properties_;
};

}

#endif
