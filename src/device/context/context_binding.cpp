#include "device/context/context_binding.hpp"

#include "core/support/scope_exit.hpp"
#include "core/trace/function_scope.hpp"
#include "device/host/host.hpp"
#include "device/fence/fence_window.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/blob_window.hpp"
#include "device/context/ring_window.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/submission/fence_page.hpp"
#include "proto/submission/ring_header.hpp"

namespace av {

ContextBinding::ContextBinding(Host &host, BlobTable &blobs)
    : host_(host), blobs_(blobs), version_(0u, 0u), sub_api_(SubApi::vulkan), ring_resource_(0u), ring_order_(0u),
      fence_resource_(0u), doorbell_(0u), reply_resource_(0u), ring_blob_(nullptr), fence_blob_(nullptr),
      reply_blob_(nullptr), bound_(false)
      {
          AV_SCOPE("ContextBinding::ContextBinding");
      }

ContextBinding::~ContextBinding()
{
    AV_SCOPE("ContextBinding::~ContextBinding");
    unbind();
}

Status ContextBinding::bind(const ContextSetup &setup, const CapsetInfo &capset)
{
    AV_SCOPE("ContextBinding::bind");
    host_.require_main_loop("ContextBinding::bind");
    if (bound_) return Status::invalid_state;
    if (setup.validate_against(capset) != Status::ok) return Status::not_supported;
    const uint64_t ring_bytes = RingHeader::encoded_size + (uint64_t{1} << setup.ring_order());
    BlobResource *ring_blob = nullptr;
    const Status  ring = blobs_.pin(setup.ring_resource(), ring_bytes, ring_blob);
    if (ring != Status::ok) return ring;
    ScopeExit     release_ring([this, ring_blob] { blobs_.unpin(ring_blob); });
    BlobResource *fence_blob = nullptr;
    const Status  fence = blobs_.pin(setup.fence_resource(), FencePage::encoded_size, fence_blob);
    if (fence != Status::ok) return fence;
    ScopeExit     release_fence([this, fence_blob] { blobs_.unpin(fence_blob); });
    BlobResource *reply_blob = nullptr;
    const Status  reply = setup.reply_resource() != 0u
                              ? blobs_.pin(setup.reply_resource(), min_reply_bytes, reply_blob)
                              : Status::ok;
    if (reply != Status::ok) return reply;
    release_fence.dismiss();
    release_ring.dismiss();
    version_ = capset.version().negotiated_with(setup.version());
    sub_api_ = setup.sub_api();
    ring_resource_ = setup.ring_resource();
    ring_order_ = setup.ring_order();
    fence_resource_ = setup.fence_resource();
    doorbell_ = setup.doorbell();
    reply_resource_ = setup.reply_resource();
    ring_blob_ = ring_blob;
    fence_blob_ = fence_blob;
    reply_blob_ = reply_blob;
    bound_ = true;
    return Status::ok;
}

void ContextBinding::unbind()
{
    AV_SCOPE("ContextBinding::unbind");
    host_.require_main_loop("ContextBinding::unbind");
    if (!bound_) return;
    blobs_.unpin(ring_blob_);
    blobs_.unpin(fence_blob_);
    if (reply_blob_ != nullptr) blobs_.unpin(reply_blob_);
    ring_blob_ = nullptr;
    fence_blob_ = nullptr;
    reply_blob_ = nullptr;
    bound_ = false;
}

bool ContextBinding::pins(uint32_t resource) const
{
    AV_SCOPE("ContextBinding::pins");
    return bound_ && resource != 0u &&
           (blobs_.names(resource, ring_blob_) || blobs_.names(resource, fence_blob_) ||
            blobs_.names(resource, reply_blob_));
}

bool ContextBinding::bound() const
{
    AV_SCOPE("ContextBinding::bound");
    return bound_;
}

const ProtocolVersion &ContextBinding::version() const
{
    AV_SCOPE("ContextBinding::version");
    return version_;
}

SubApi ContextBinding::sub_api() const
{
    AV_SCOPE("ContextBinding::sub_api");
    return sub_api_;
}

uint32_t ContextBinding::ring_resource() const
{
    AV_SCOPE("ContextBinding::ring_resource");
    return ring_resource_;
}

uint8_t ContextBinding::ring_order() const
{
    AV_SCOPE("ContextBinding::ring_order");
    return ring_order_;
}

uint32_t ContextBinding::fence_resource() const
{
    AV_SCOPE("ContextBinding::fence_resource");
    return fence_resource_;
}

uint32_t ContextBinding::doorbell() const
{
    AV_SCOPE("ContextBinding::doorbell");
    return doorbell_;
}

RingWindow ContextBinding::ring_window()
{
    AV_SCOPE("ContextBinding::ring_window");
    host_.require_main_loop("ContextBinding::ring_window");
    BlobWindow blob;
    if (bound_) static_cast<void>(blobs_.window(ring_resource_, blob));
    return RingWindow(blob, bound_ ? ring_order_ : uint8_t{0});
}

uint32_t ContextBinding::reply_resource() const
{
    AV_SCOPE("ContextBinding::reply_resource");
    return reply_resource_;
}

BlobWindow ContextBinding::reply_window()
{
    AV_SCOPE("ContextBinding::reply_window");
    host_.require_main_loop("ContextBinding::reply_window");
    BlobWindow blob;
    if (bound_ && reply_resource_ != 0u) static_cast<void>(blobs_.window(reply_resource_, blob));
    return blob;
}

FenceWindow ContextBinding::fence_window()
{
    AV_SCOPE("ContextBinding::fence_window");
    host_.require_main_loop("ContextBinding::fence_window");
    BlobWindow blob;
    if (bound_) static_cast<void>(blobs_.window(fence_resource_, blob));
    return FenceWindow(blob);
}

}
