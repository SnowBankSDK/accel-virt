#include "icd/d3d/map_intent.hpp"

#include "core/trace/function_scope.hpp"

namespace av::d3d {

namespace {
// D3D10_DDI_MAP
constexpr uint32_t map_read = 1u;
constexpr uint32_t map_read_write = 3u;
constexpr uint32_t map_write_discard = 4u;
constexpr uint32_t map_write_no_overwrite = 5u;
}

MapIntent::MapIntent(uint32_t ddi_type) : type_(ddi_type)
{
    AV_SCOPE("MapIntent::MapIntent");
}

// Read, write and read-write are the maps of resources the GPU may write: a write keeps every byte the application
// does not write, so it needs the resource's contents as much as a read does, and an unmap hands back whole pages or
// whole subresources. A discard drops the contents, and no-overwrite maps only dynamic resources, which the GPU only
// reads, so the driver's copy of them is their contents.
bool MapIntent::reads_back() const
{
    AV_SCOPE("MapIntent::reads_back");
    return type_ >= map_read && type_ <= map_read_write;
}

bool MapIntent::writes() const
{
    AV_SCOPE("MapIntent::writes");
    return type_ != map_read;
}

bool MapIntent::discards() const
{
    AV_SCOPE("MapIntent::discards");
    return type_ == map_write_discard;
}

uint32_t MapIntent::copy_flags() const
{
    AV_SCOPE("MapIntent::copy_flags");
    if (type_ == map_write_discard) return copy_discard;
    return type_ == map_write_no_overwrite ? copy_no_overwrite : 0u;
}

}
