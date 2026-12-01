#ifndef AV_CPU_FEATURES_HPP
#define AV_CPU_FEATURES_HPP

namespace av {

class CpuFeatures {
public:
    CpuFeatures();
    explicit CpuFeatures(bool streaming_loads);

    bool streaming_loads() const;

private:
    bool streaming_loads_;
};

}

#endif
