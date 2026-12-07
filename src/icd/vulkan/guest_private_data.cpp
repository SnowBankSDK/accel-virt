#include "icd/vulkan/guest_private_data.hpp"

#include "core/trace/function_scope.hpp"

namespace av::icd {

GuestPrivateData::GuestPrivateData(BlockSource &memory) : data_(memory)
{
    AV_SCOPE("GuestPrivateData::GuestPrivateData");
}

Status GuestPrivateData::set(uint64_t device, uint64_t slot, uint64_t object, uint64_t value)
{
    AV_SCOPE("GuestPrivateData::set");
    if (device == 0u || slot == 0u || object == 0u) return Status::invalid_parameter;
    PrivateDatum *const kept = find(device, slot, object);
    if (kept != nullptr) {
        kept->value_ = value;
        return Status::ok;
    }
    PrivateDatum *made = nullptr;
    return data_.create(made, PrivateDatum{device, slot, object, value});
}

// A slot never set for an object reads as zero.
uint64_t GuestPrivateData::get(uint64_t device, uint64_t slot, uint64_t object)
{
    AV_SCOPE("GuestPrivateData::get");
    const PrivateDatum *const kept = find(device, slot, object);
    return kept != nullptr ? kept->value_ : 0u;
}

void GuestPrivateData::forget_slot(uint64_t device, uint64_t slot)
{
    AV_SCOPE("GuestPrivateData::forget_slot");
    data_.destroy_if([&](const PrivateDatum &datum) { return datum.device_ == device && datum.slot_ == slot; });
}

void GuestPrivateData::forget_object(uint64_t device, uint64_t object)
{
    AV_SCOPE("GuestPrivateData::forget_object");
    data_.destroy_if([&](const PrivateDatum &datum) { return datum.device_ == device && datum.object_ == object; });
}

void GuestPrivateData::forget_device(uint64_t device)
{
    AV_SCOPE("GuestPrivateData::forget_device");
    data_.destroy_if([&](const PrivateDatum &datum) { return datum.device_ == device; });
}

uint32_t GuestPrivateData::live() const
{
    AV_SCOPE("GuestPrivateData::live");
    return data_.live();
}

PrivateDatum *GuestPrivateData::find(uint64_t device, uint64_t slot, uint64_t object)
{
    AV_SCOPE("GuestPrivateData::find");
    return data_.find_if([&](const PrivateDatum &datum) {
        return datum.device_ == device && datum.slot_ == slot && datum.object_ == object;
    });
}

bool GuestPrivateData::invariants_hold() const
{
    AV_SCOPE("GuestPrivateData::invariants_hold");
    if (!data_.invariants_hold()) return false;
    return data_.all_of([&](const PrivateDatum &datum) {
        if (datum.device_ == 0u || datum.slot_ == 0u || datum.object_ == 0u) return false;
        uint32_t same = 0u;
        static_cast<void>(data_.all_of([&](const PrivateDatum &other) {
            if (other.device_ == datum.device_ && other.slot_ == datum.slot_ && other.object_ == datum.object_) same++;
            return true;
        }));
        return same == 1u;
    });
}

}
