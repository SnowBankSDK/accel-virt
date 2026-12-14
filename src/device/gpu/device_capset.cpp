#include "device/gpu/device_capset.hpp"

#include "core/support/text_buffer.hpp"
#include "core/trace/function_scope.hpp"
#include "device/context/device_context_table.hpp"
#include "device/gpu/adapter_name.hpp"
#include "device/host/host.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/context/host_ram_policy.hpp"
#include "proto/context/mem_info_text.hpp"
#include "proto/context/vram_policy.hpp"
#include "proto/submission/ring_header.hpp"

namespace av {

DeviceCapset::DeviceCapset(Host &host) : host_(host), info_(), vram_reserve_mib_(0u), host_ram_reserve_mib_(0u), described_(false), display_resolved_(false)
{
    AV_SCOPE("DeviceCapset::DeviceCapset");
}

void DeviceCapset::describe(uint32_t gpu_index, uint32_t sub_apis, uint64_t features)
{
    AV_SCOPE("DeviceCapset::describe");
    host_.require_main_loop("DeviceCapset::describe");
    if (sub_apis == 0u) return;
    const GpuIdentity gpu = host_.gpu_identity(gpu_index);
    uint64_t       total = 0u;
    uint64_t       available = 0u;
    const uint64_t host_ram = host_ram_budget(total, available);
    const uint32_t type = gpu.device_type() > GpuIdentity::cpu ? GpuIdentity::other_gpu : gpu.device_type();
    const uint64_t vram = VramPolicy(vram_reserve_mib_).cap_for(gpu.local_memory());
    // The host's RAM budget is a cap the host enforces by what it has available at each request. The video memory of
    // a GPU whose memory is that RAM is a figure Windows is told once: it is sized by what the host has available now.
    const HostRamPolicy policy(host_ram_reserve_mib_);
    const uint64_t      shared = policy.video_told(host_ram, policy.budget_within(host_ram, total, available, guest_ram_owed()));
    const uint64_t local = type == GpuIdentity::integrated_gpu && host_ram != 0u && shared < vram ? shared : vram;
    info_ = CapsetInfo(ProtocolVersion(ProtocolVersion::current_major, ProtocolVersion::current_minor),
                       sub_apis, DeviceContextTable::max_contexts,
                       RingHeader::lowest_order, RingHeader::highest_order, features,
                       GpuIdentity(gpu.vendor_id(), gpu.device_id(), type, gpu.uuid(), local, host_ram, AdapterName(gpu.name()).text()));
    info_.reserve_vram(vram_reserve_mib_);
    info_.floor_host_ram(HostRamPolicy(host_ram_reserve_mib_).floor_for(total));
    if (host_.honours_guest_pat()) info_.announce(CapsetInfo::feature_guest_pat_honoured);
    described_ = true;
}

uint64_t DeviceCapset::host_ram_budget(uint64_t &total, uint64_t &available)
{
    AV_SCOPE("DeviceCapset::host_ram_budget");
    char   text[256] = {};
    size_t length = 0u;
    total = 0u;
    available = 0u;
    if (host_.read_file("/proc/meminfo", text, sizeof text, length) != Status::ok) return 0u;
    const MemInfoText   meminfo(text, length);
    const HostRamPolicy policy(host_ram_reserve_mib_);
    total = meminfo.total_bytes();
    available = meminfo.available_bytes();
    return policy.budget_for(total, host_.guest_memory_bytes());
}

// What this process has yet to take from the host, which the host's available memory still counts.
uint64_t DeviceCapset::guest_ram_owed()
{
    AV_SCOPE("DeviceCapset::guest_ram_owed");
    char           text[2048] = {};
    size_t         length = 0u;
    const HostRamPolicy policy(host_ram_reserve_mib_);
    if (host_.read_file("/proc/self/status", text, sizeof text, length) != Status::ok) return policy.owed_to(host_.guest_memory_bytes(), 0u, 0u);
    const MemInfoText status(text, length);
    return policy.owed_to(host_.guest_memory_bytes(), status.own_resident_bytes(), status.shared_resident_bytes());
}

void DeviceCapset::reserve_host_ram(uint32_t mib)
{
    AV_SCOPE("DeviceCapset::reserve_host_ram");
    host_ram_reserve_mib_ = mib;
}

void DeviceCapset::reserve_vram(uint32_t mib)
{
    AV_SCOPE("DeviceCapset::reserve_vram");
    vram_reserve_mib_ = mib;
}

void DeviceCapset::resolve_display(bool takes_dmabuf)
{
    AV_SCOPE("DeviceCapset::resolve_display");
    host_.require_main_loop("DeviceCapset::resolve_display");
    if (display_resolved_) return;
    display_resolved_ = true;
    if (described_ && takes_dmabuf) info_.announce(CapsetInfo::feature_dmabuf_scanout);
    host_.log(takes_dmabuf ? "virtio-gpu-av: the display shows dma-bufs; blobs may be scanned out"
                           : "virtio-gpu-av: the display shows no dma-buf; the guest keeps the 2D path");
}

void DeviceCapset::announce_hybrid(uint32_t role)
{
    AV_SCOPE("DeviceCapset::announce_hybrid");
    host_.require_main_loop("DeviceCapset::announce_hybrid");
    if (!described_) return;
    if (role == hybrid_integrated) info_.announce(CapsetInfo::feature_hybrid_integrated);
    if (role == hybrid_discrete) info_.announce(CapsetInfo::feature_hybrid_discrete);
}

// The guest offers host-visible memory only where the capset says the host has it; a domain whose executor can map no
// memory type for the guest would refuse every such request, so the capset withdraws the feature before the guest reads it.
void DeviceCapset::resolve_memory(bool shared)
{
    AV_SCOPE("DeviceCapset::resolve_memory");
    host_.require_main_loop("DeviceCapset::resolve_memory");
    if (shared || !info_.has_feature(CapsetInfo::feature_host_visible_memory)) return;
    info_.withdraw(CapsetInfo::feature_host_visible_memory);
    char       line[most_line] = {};
    TextBuffer text(line, sizeof line);
    text.append("virtio-gpu-av: ");
    text.append(info_.gpu().name());
    text.append(" gives the guest no host-visible memory: ");
    text.append(info_.has_feature(CapsetInfo::feature_guest_pat_honoured)
                    ? "the executor can export none of its memory types for the guest to map"
                    : "the guest can map none of its memory types while the host's KVM ignores the guest's page "
                      "attributes; a host kernel whose KVM honours guest PAT lets it map the write-combined ones");
    host_.log(text.text());
}

bool DeviceCapset::display_resolved() const
{
    AV_SCOPE("DeviceCapset::display_resolved");
    return display_resolved_;
}

bool DeviceCapset::described() const
{
    AV_SCOPE("DeviceCapset::described");
    return described_;
}

const CapsetInfo &DeviceCapset::info() const
{
    AV_SCOPE("DeviceCapset::info");
    return info_;
}

}
