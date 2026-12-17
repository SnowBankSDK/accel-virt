#include "harness/icd/recording_log.hpp"

#include <cstring>

namespace av {

RecordingLog::RecordingLog() : lines_(0u), text_{} {}

void RecordingLog::write(const char *line)
{
    const std::uint32_t taken = lines_.fetch_add(1u);
    if (taken >= max_lines) return;
    std::strncpy(text_[taken], line, line_bytes - 1u);
    text_[taken][line_bytes - 1u] = '\0';
}

std::uint32_t RecordingLog::lines() const { return lines_.load(); }

const char *RecordingLog::line(std::uint32_t index) const
{
    return index < max_lines ? text_[index] : "";
}

std::uint32_t RecordingLog::holding(const char *text) const
{
    std::uint32_t       found = 0u;
    const std::uint32_t written = lines_.load();
    const std::uint32_t kept = written < max_lines ? written : max_lines;
    for (std::uint32_t index = 0u; index < kept; index++)
        if (std::strstr(text_[index], text) != nullptr) found++;
    return found;
}

}
