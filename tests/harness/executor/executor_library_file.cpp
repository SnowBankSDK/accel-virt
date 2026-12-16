#include "harness/executor/executor_library_file.hpp"

#include <dlfcn.h>

namespace {

// The library stays loaded for the life of the process and so do the devices it opened.
const AvExecutorOps *loaded = nullptr;

}

extern "C" void av_test_processes_end(void);
extern "C" void av_test_processes_end(void)
{
    if (loaded != nullptr && loaded->close_devices != nullptr) loaded->close_devices(loaded->opaque);
}

namespace av {

ExecutorLibraryFile::ExecutorLibraryFile(const char *path)
    : library_(dlopen(path, RTLD_NOW | RTLD_LOCAL | RTLD_NODELETE)), ops_(nullptr)
{
    if (library_ == nullptr) return;
    auto *const answer = reinterpret_cast<AvExecutorOpsFunction>(dlsym(library_, AV_EXECUTOR_OPS_SYMBOL));
    ops_ = answer != nullptr ? answer() : nullptr;
    loaded = ops_;
}

ExecutorLibraryFile::~ExecutorLibraryFile()
{
    if (library_ != nullptr) dlclose(library_);
}

const AvExecutorOps *ExecutorLibraryFile::ops() const { return ops_; }

}
