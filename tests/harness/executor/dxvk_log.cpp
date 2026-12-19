#include "harness/executor/dxvk_log.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <unistd.h>

namespace av {

DxvkLog::DxvkLog(const char *library) : path_(), marked_(0u)
{
    const char *const directory = std::getenv("DXVK_LOG_PATH");
    if (directory != nullptr && std::strcmp(directory, "none") == 0) return;
    char          program[512] = {};
    const ssize_t length = readlink("/proc/self/exe", program, sizeof program - 1u);
    if (length <= 0) return;
    const char *const slash = std::strrchr(program, '/');
    if (directory != nullptr && directory[0] != '\0') {
        path_ = directory;
        if (path_.back() != '/') path_ += '/';
    }
    path_ += slash != nullptr ? slash + 1 : program;
    path_ += '_';
    path_ += library;
    path_ += ".log";
}

bool DxvkLog::kept() const { return !path_.empty(); }

void DxvkLog::mark()
{
    std::ifstream file(path_, std::ios::binary | std::ios::ate);
    marked_ = file ? static_cast<std::uint64_t>(file.tellg()) : 0u;
}

std::uint32_t DxvkLog::lines_with(const char *text) const
{
    std::ifstream file(path_, std::ios::binary);
    if (!file) return 0u;
    file.seekg(static_cast<std::streamoff>(marked_));
    std::uint32_t found = 0u;
    for (std::string line; std::getline(file, line);)
        if (line.find(text) != std::string::npos) found++;
    return found;
}

}
