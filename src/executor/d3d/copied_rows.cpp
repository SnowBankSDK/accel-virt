#include "executor/d3d/copied_rows.hpp"

#include "core/trace/function_scope.hpp"

namespace av {

CopiedRows::CopiedRows() : mapping_(nullptr)
{
    AV_SCOPE("CopiedRows::CopiedRows");
}

void CopiedRows::open(const uint8_t *mapping)
{
    AV_SCOPE("CopiedRows::open");
    mapping_ = mapping;
}

void CopiedRows::copy(uint8_t *to, uint64_t offset, uint64_t size) const
{
    AV_SCOPE("CopiedRows::copy");
    __builtin_memcpy(to, mapping_ + offset, size);
}

}
