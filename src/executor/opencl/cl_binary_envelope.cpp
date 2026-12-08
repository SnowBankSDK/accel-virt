#include "executor/opencl/cl_binary_envelope.hpp"

#include "core/support/untestable.hpp"
#include "core/trace/function_scope.hpp"
#include "core/support/fnv1a_digest.hpp"
#include "proto/wire/wire_reader.hpp"
#include "proto/wire/wire_writer.hpp"

#include <CL/cl_ext.h>

#include <initializer_list>

#include <sys/random.h>

namespace av {

// SipHash-2-4 under a 128-bit key.
class ClBinaryEnvelope::Mac {
public:
    Mac(uint64_t first_key, uint64_t second_key)
        : v0_(first_key ^ 0x736F6D6570736575ull), v1_(second_key ^ 0x646F72616E646F6Dull),
          v2_(first_key ^ 0x6C7967656E657261ull), v3_(second_key ^ 0x7465646279746573ull), tail_(0u), held_(0u),
          total_(0u)
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::Mac");
    }

    void add(const uint8_t *bytes, size_t count)
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::add");
        for (size_t index = 0u; index < count; index++) {
            tail_ |= static_cast<uint64_t>(bytes[index]) << (8u * held_);
            total_++;
            if (++held_ == 8u) {
                block(tail_);
                tail_ = 0u;
                held_ = 0u;
            }
        }
    }

    uint64_t value()
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::value");
        block(tail_ | (total_ << 56u));
        v2_ ^= 0xFFu;
        round();
        round();
        round();
        round();
        return v0_ ^ v1_ ^ v2_ ^ v3_;
    }

private:
    uint64_t rotated(uint64_t word, uint32_t by) const
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::rotated");
        return (word << by) | (word >> (64u - by));
    }

    void round()
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::round");
        v0_ += v1_;
        v1_ = rotated(v1_, 13u);
        v1_ ^= v0_;
        v0_ = rotated(v0_, 32u);
        v2_ += v3_;
        v3_ = rotated(v3_, 16u);
        v3_ ^= v2_;
        v0_ += v3_;
        v3_ = rotated(v3_, 21u);
        v3_ ^= v0_;
        v2_ += v1_;
        v1_ = rotated(v1_, 17u);
        v1_ ^= v2_;
        v2_ = rotated(v2_, 32u);
    }

    void block(uint64_t word)
    {
        AV_SCOPE("ClBinaryEnvelope::Mac::block");
        v3_ ^= word;
        round();
        round();
        v0_ ^= word;
    }

    uint64_t v0_;
    uint64_t v1_;
    uint64_t v2_;
    uint64_t v3_;
    uint64_t tail_;
    uint32_t held_;
    uint64_t total_;
};

ClBinaryEnvelope::ClBinaryEnvelope()
    : key_{}, device_uuid_{}, driver_uuid_{}, driver_digest_(0u), identified_(false)
{
    AV_SCOPE("ClBinaryEnvelope::ClBinaryEnvelope");
}

bool ClBinaryEnvelope::identify(cl_platform_id platform, cl_device_id device)
{
    AV_SCOPE("ClBinaryEnvelope::identify");
    identified_ = false;
    if (platform == nullptr || device == nullptr) return false;
    if (::getrandom(key_, sizeof key_, 0u) != static_cast<ssize_t>(sizeof key_)) {
        AV_UNTESTABLE("the kernel always has random bytes to give at this size");
        return false;
    }
    if (clGetDeviceInfo(device, CL_DEVICE_UUID_KHR, uuid_bytes, device_uuid_, nullptr) != CL_SUCCESS ||
        clGetDeviceInfo(device, CL_DRIVER_UUID_KHR, uuid_bytes, driver_uuid_, nullptr) != CL_SUCCESS)
        return false;
    static constexpr cl_platform_info platform_texts[] = {CL_PLATFORM_NAME, CL_PLATFORM_VERSION};
    static constexpr cl_device_info   device_texts[] = {CL_DEVICE_NAME, CL_DEVICE_VERSION, CL_DRIVER_VERSION};
    Fnv1aDigest digest;
    char           text[text_bytes] = {};
    for (const cl_platform_info name : platform_texts) {
        if (clGetPlatformInfo(platform, name, sizeof text - 1u, text, nullptr) != CL_SUCCESS) return false;
        text[sizeof text - 1u] = '\0';
        digest.add_text(text);
    }
    for (const cl_device_info name : device_texts) {
        if (clGetDeviceInfo(device, name, sizeof text - 1u, text, nullptr) != CL_SUCCESS) return false;
        text[sizeof text - 1u] = '\0';
        digest.add_text(text);
    }
    driver_digest_ = digest.value();
    identified_ = true;
    return true;
}

void ClBinaryEnvelope::mac_of(const uint8_t *header, const uint8_t *host, size_t host_bytes, uint64_t (&mac)[2]) const
{
    AV_SCOPE("ClBinaryEnvelope::mac_of");
    Mac first(key_[0], key_[1]);
    Mac second(key_[2], key_[3]);
    for (Mac *const one : {&first, &second}) {
        one->add(header, header_bytes - mac_bytes);
        one->add(host, host_bytes);
    }
    mac[0] = first.value();
    mac[1] = second.value();
}

bool ClBinaryEnvelope::identified() const
{
    AV_SCOPE("ClBinaryEnvelope::identified");
    return identified_;
}

size_t ClBinaryEnvelope::sealed_bytes(size_t host_bytes) const
{
    AV_SCOPE("ClBinaryEnvelope::sealed_bytes");
    return host_bytes != 0u ? header_bytes + host_bytes : 0u;
}

void ClBinaryEnvelope::seal(const uint8_t *host, size_t host_bytes, uint8_t *into) const
{
    AV_SCOPE("ClBinaryEnvelope::seal");
    if (host == nullptr || host_bytes == 0u || into == nullptr) return;
    WireWriter header(into, header_bytes);
    header.write(magic, sizeof magic - 1u);
    header.write_u32(version);
    header.write_u32(0u);
    header.write(device_uuid_, uuid_bytes);
    header.write(driver_uuid_, uuid_bytes);
    header.write_u64(driver_digest_);
    header.write_u64(host_bytes);
    uint64_t mac[2] = {};
    mac_of(into, host, host_bytes, mac);
    header.write_u64(mac[0]);
    header.write_u64(mac[1]);
    const uint8_t *const from = host;
    uint8_t *const       to = into + header_bytes;
    for (size_t index = 0u; index < host_bytes; ++index) to[index] = from[index];
}

bool ClBinaryEnvelope::open(const uint8_t *sealed, size_t sealed_size, const uint8_t *&host,
                            size_t &host_bytes) const
{
    AV_SCOPE("ClBinaryEnvelope::open");
    if (!identified_ || sealed == nullptr || sealed_size <= header_bytes) return false;
    WireReader header(sealed, header_bytes);
    uint8_t    read_magic[sizeof magic - 1u] = {};
    uint8_t    read_device[uuid_bytes] = {};
    uint8_t    read_driver[uuid_bytes] = {};
    if (!header.read(read_magic, sizeof read_magic)) return false;
    const uint32_t read_version = header.read_u32();
    const uint32_t reserved = header.read_u32();
    if (!header.read(read_device, uuid_bytes) || !header.read(read_driver, uuid_bytes)) return false;
    const uint64_t read_driver_digest = header.read_u64();
    const uint64_t payload_bytes = header.read_u64();
    const uint64_t read_mac[2] = {header.read_u64(), header.read_u64()};
    if (header.status() != Status::ok) return false;
    bool same = read_version == version && reserved == 0u && read_driver_digest == driver_digest_;
    for (size_t index = 0u; index < sizeof read_magic; ++index)
        same = same && read_magic[index] == static_cast<uint8_t>(magic[index]);
    for (uint32_t index = 0u; index < uuid_bytes; ++index) {
        same = same && read_device[index] == device_uuid_[index] && read_driver[index] == driver_uuid_[index];
    }
    if (!same || payload_bytes != sealed_size - header_bytes) return false;
    uint64_t mac[2] = {};
    mac_of(sealed, sealed + header_bytes, static_cast<size_t>(payload_bytes), mac);
    if (((mac[0] ^ read_mac[0]) | (mac[1] ^ read_mac[1])) != 0u) return false;
    host = sealed + header_bytes;
    host_bytes = static_cast<size_t>(payload_bytes);
    return true;
}

}
