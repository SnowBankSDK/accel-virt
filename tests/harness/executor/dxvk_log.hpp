#ifndef AV_DXVK_LOG_HPP
#define AV_DXVK_LOG_HPP

#include <cstdint>
#include <string>

namespace av {

class DxvkLog {
public:
    explicit DxvkLog(const char *library);

    bool          kept() const;
    void          mark();
    std::uint32_t lines_with(const char *text) const;

private:
    std::string   path_;
    std::uint64_t marked_;
};

}

#endif
