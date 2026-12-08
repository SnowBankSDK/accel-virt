#include "proto/submission/blob_role.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/wire/guest_bytes.hpp"

namespace av {

BlobRole::BlobRole() : kind_(Kind::plain), named_(0u)
{
    AV_SCOPE("BlobRole::BlobRole");
}

BlobRole::BlobRole(Kind kind, uint64_t named) : kind_(kind), named_(named)
{
    AV_SCOPE("BlobRole::BlobRole");
}

BlobRole::Kind BlobRole::kind() const
{
    AV_SCOPE("BlobRole::kind");
    return kind_;
}

uint64_t BlobRole::named() const
{
    AV_SCOPE("BlobRole::named");
    return named_;
}

uint64_t BlobRole::base() const
{
    AV_SCOPE("BlobRole::base");
    return kind_ == Kind::arena_segment ? named_ : 0u;
}

uint64_t BlobRole::device() const
{
    AV_SCOPE("BlobRole::device");
    return kind_ == Kind::device_memory ? named_ : 0u;
}

bool BlobRole::is_arena() const
{
    AV_SCOPE("BlobRole::is_arena");
    return kind_ == Kind::arena_segment;
}

bool BlobRole::invariants_hold() const
{
    AV_SCOPE("BlobRole::invariants_hold");
    if (kind_ == Kind::plain) return named_ == 0u;
    if (kind_ == Kind::device_memory) return named_ != 0u;
    return kind_ == Kind::arena_segment && named_ % GuestBytes::slot_bytes == 0u &&
           named_ >> GuestBytes::slot_shift < GuestBytes::slot_count;
}

Status BlobRole::decode(uint32_t kind, uint64_t named)
{
    AV_SCOPE("BlobRole::decode");
    const BlobRole read(static_cast<Kind>(kind), named);
    if (!read.invariants_hold()) return Status::invalid_parameter;
    *this = read;
    return Status::ok;
}

bool BlobRole::operator==(const BlobRole &other) const
{
    AV_SCOPE("BlobRole::operator==");
    return kind_ == other.kind_ && named_ == other.named_;
}

}
