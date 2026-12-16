#include "harness/framework/test_registry.hpp"

#include <dlfcn.h>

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

// Host drivers keep allocations for the life of the process, and their loaders unload them before the leak check:
// the Vulkan loader a driver when its last instance goes, NVIDIA's EGL its platform libraries at eglTerminate. The
// leak report then names no module for those allocations and no suppression can match them, so a test process
// unloads nothing it loaded.
extern "C" int dlclose(void *) noexcept { return 0; }

// The host's drivers, their loaders and runtimes, and the Direct3D runtime: what they keep is not the tests' to judge.
// One list for every test process, so a test cannot drop an entry another host needs; a second definition fails the
// link.
extern "C" const char *__lsan_default_suppressions(void);
extern "C" const char *__lsan_default_suppressions(void)
{
    return "leak:libvulkan\n"
           "leak:libnvidia\n"
           "leak:libGLX\n"
           "leak:libEGL\n"
           "leak:libglapi\n"
           "leak:libgallium\n"
           "leak:iris_dri\n"
           "leak:libLLVM\n"
           "leak:libOpenCL\n"
           "leak:libRusticlOpenCL\n"
           "leak:rusticl\n"
           "leak:intelocl\n"
           "leak:libigdrcl\n"
           "leak:libigc\n"
           "leak:libdxvk\n"
           "leak:libvkd3d\n"
           "leak:libSDL3\n"
           "leak:libdbus-1\n"
           "leak:libz\n";
}

// A test process that holds the host's devices defines this and gives them up before exit takes their drivers down.
extern "C" __attribute__((weak)) void av_test_processes_end(void);

int main(int argc, char **argv)
{
    const int status = av::TestRegistry::instance().run(argc, argv);
    if (av_test_processes_end != nullptr) av_test_processes_end();
    return status;
}
