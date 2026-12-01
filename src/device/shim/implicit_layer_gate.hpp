#ifndef AV_IMPLICIT_LAYER_GATE_HPP
#define AV_IMPLICIT_LAYER_GATE_HPP

#include "core/support/vulkan_layer_filter.hpp"

namespace av {

class ProcessEnvironment final : public LayerEnvironment {
public:
    const char *value(const char *name) const override;
};

class ImplicitLayerGate {
public:
    ImplicitLayerGate();
    ImplicitLayerGate(const ImplicitLayerGate &) = delete;
    ImplicitLayerGate &operator=(const ImplicitLayerGate &) = delete;

    void close_implicit_layers();

private:
    void read_manifests();
    void read_directory(const char *directory, uint32_t length);
    void read_file(const char *path);
    void read_list(const char *list, const char *suffix);

    ProcessEnvironment environment_;
    VulkanLayerFilter  filter_;
};

}

#endif
