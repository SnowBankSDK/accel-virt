#ifndef AV_ROW_COPIES_HPP
#define AV_ROW_COPIES_HPP

#include "executor/d3d/copied_rows.hpp"
#include "executor/d3d/streamed_rows.hpp"

namespace av {

class CpuFeatures;
class HostMemoryTypes;

class RowCopies {
public:
    RowCopies();

    MappedRows &for_staging(const HostMemoryTypes &types, const CpuFeatures &cpu);
    MappedRows &plain();

private:
    CopiedRows copied_;
#if defined(__x86_64__)
    StreamedRows streamed_;
#endif
};

}

#endif
