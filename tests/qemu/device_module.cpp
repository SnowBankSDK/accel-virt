#include "av_device.h"

extern "C" __attribute__((visibility("default"))) void *av_device_module_entry(void)
{
    return reinterpret_cast<void *>(&av_device_create);
}
