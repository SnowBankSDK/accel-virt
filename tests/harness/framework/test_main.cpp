#include "harness/framework/test_registry.hpp"

// A test that needs its own sanitizer options defines this; the runtime's weak __asan_default_options would win
// over a weak one here, so the definition below is strong and asks for the test's.
extern "C" __attribute__((weak)) const char *av_test_asan_options(void);

// NVIDIA's Vulkan driver brings up VK_NV_optical_flow through libcuda, which maps fixed addresses inside the
// address sanitizer's shadow gap; with the gap protected the driver refuses every device that enables the
// extension, and vkd3d-proton enables it on every NVIDIA GPU.
extern "C" const char *__asan_default_options(void);
extern "C" const char *__asan_default_options(void)
{
    return av_test_asan_options != nullptr ? av_test_asan_options() : "protect_shadow_gap=0";
}

int main(int argc, char **argv) { return av::TestRegistry::instance().run(argc, argv); }
