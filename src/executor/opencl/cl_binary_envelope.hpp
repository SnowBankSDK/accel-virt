#ifndef AV_EXECUTOR_CL_BINARY_ENVELOPE_HPP
#define AV_EXECUTOR_CL_BINARY_ENVELOPE_HPP

#include <CL/cl.h>

#include <stddef.h>
#include <stdint.h>

namespace av {

struct ClBinaryEnvelopeProbe;

class ClBinaryEnvelope {
public:
    static constexpr uint32_t uuid_bytes = 16u;
    static constexpr size_t   mac_bytes = 16u;
    static constexpr size_t   header_bytes = 8u + 4u + 4u + 2u * uuid_bytes + 8u + 8u + mac_bytes;
    static constexpr uint32_t version = 2u;
    static constexpr uint32_t key_words = 4u;

    ClBinaryEnvelope();
    ClBinaryEnvelope(const ClBinaryEnvelope &) = delete;
    ClBinaryEnvelope &operator=(const ClBinaryEnvelope &) = delete;

    [[nodiscard]] bool identify(cl_platform_id platform, cl_device_id device);
    bool               identified() const;

    size_t sealed_bytes(size_t host_bytes) const;
    void   seal(const uint8_t *host, size_t host_bytes, uint8_t *into) const;
    [[nodiscard]] bool open(const uint8_t *sealed, size_t sealed_size, const uint8_t *&host,
                            size_t &host_bytes) const;

private:
    friend struct ClBinaryEnvelopeProbe;

    class Mac;

    static constexpr size_t   text_bytes = 1024u;
    static constexpr char     magic[9] = "avgpu-cl";

    void mac_of(const uint8_t *header, const uint8_t *host, size_t host_bytes, uint64_t (&mac)[2]) const;

    // Drawn at random when the envelope learns its device: only this envelope can seal a binary it opens, so
    // what the guest hands back is a binary this host compiled, not bytes for the driver's binary loader.
    uint64_t key_[key_words];
    uint8_t  device_uuid_[uuid_bytes];
    uint8_t  driver_uuid_[uuid_bytes];
    uint64_t driver_digest_;
    bool     identified_;
};

}

#endif
