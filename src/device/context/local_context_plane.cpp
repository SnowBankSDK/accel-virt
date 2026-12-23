#include "device/context/local_context_plane.hpp"
#include "device/abi/av_executor.h"

#include "device/memory/host_blob_errand.hpp"
#include "device/threading/service_thread.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/resources/host_memory_request.hpp"

#include "core/trace/function_scope.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"

namespace av {

LocalContextPlane::LocalContextPlane(Host &host, BlobTable &blobs, HostBlobOwners &owners, FenceInterrupts &interrupts,
                                     WireRecorder &recorder)
    : library_(), contexts_(host, blobs, owners, interrupts, library_, recorder)
{
    AV_SCOPE("LocalContextPlane::LocalContextPlane");
}

LocalContextPlane::~LocalContextPlane()
{
    AV_SCOPE("LocalContextPlane::~LocalContextPlane");
    stop();
}

Status LocalContextPlane::accept(const AvExecutorOps *executor)
{
    AV_SCOPE("LocalContextPlane::accept");
    return library_.accept(executor);
}

Status LocalContextPlane::initialize()
{
    AV_SCOPE("LocalContextPlane::initialize");
    return contexts_.initialize() == Status::no_memory ? Status::no_memory : Status::ok;
}

Status LocalContextPlane::start(const uint8_t *gpu_uuid, const CapsetInfo &capset)
{
    AV_SCOPE("LocalContextPlane::start");
    const uint32_t flags =
        capset.has_feature(CapsetInfo::feature_guest_pat_honoured) ? AV_DOMAIN_GUEST_PAT_HONOURED : 0u;
    if (library_.domain() == 0u) static_cast<void>(library_.open_domain(gpu_uuid, capset.vram_reserve_mib(),
                                                                      capset.gpu().shared_memory(), capset.host_ram_floor(),
                                                                      flags, capset.gpu().local_memory()));
    return Status::ok;
}

void LocalContextPlane::stop()
{
    AV_SCOPE("LocalContextPlane::stop");
    contexts_.destroy_all();
    if (contexts_.reaping() == 0u) library_.close_domain();
}

void LocalContextPlane::blob_created(uint32_t)
{
    AV_SCOPE("LocalContextPlane::blob_created");
}

void LocalContextPlane::blob_released(uint32_t)
{
    AV_SCOPE("LocalContextPlane::blob_released");
}

void LocalContextPlane::shared_released(const uint8_t *, uint64_t object_id)
{
    AV_SCOPE("LocalContextPlane::shared_released");
    library_.release_shared(object_id);
}

void LocalContextPlane::interrupts_changed(bool)
{
    AV_SCOPE("LocalContextPlane::interrupts_changed");
}

void LocalContextPlane::renderer_lost()
{
    AV_SCOPE("LocalContextPlane::renderer_lost");
}

uint32_t LocalContextPlane::sub_apis() const
{
    AV_SCOPE("LocalContextPlane::sub_apis");
    return library_.sub_apis();
}

Status LocalContextPlane::allocate_memory(uint32_t context, uint64_t key, uint64_t size, uint32_t request,
                                          AvHostMemory &memory)
{
    AV_SCOPE("LocalContextPlane::allocate_memory");
    static_cast<void>(context);
    if (HostMemoryRequest(request).places()) return Status::not_supported;
    return library_.allocate_memory(key, size, request, memory);
}

Status LocalContextPlane::hand_memory(HostBlobErrand &errand, ServiceThread &service)
{
    AV_SCOPE("LocalContextPlane::hand_memory");
    if (!errand.places()) return service.post(errand);
    DeviceContext *const placing = contexts_.find(errand.context());
    return placing != nullptr ? placing->hand_placement(errand) : Status::not_found;
}

Status LocalContextPlane::hand_off(Errand &errand, ServiceThread &service)
{
    AV_SCOPE("LocalContextPlane::hand_off");
    return service.post(errand);
}

void LocalContextPlane::free_memory(uint64_t key)
{
    AV_SCOPE("LocalContextPlane::free_memory");
    library_.free_memory(key);
}

Status LocalContextPlane::alias_memory(uint64_t key, const ContextPlane &lender, uint64_t lender_key,
                                       AvHostMemory &memory)
{
    AV_SCOPE("LocalContextPlane::alias_memory");
    return library_.alias_memory(key, lender.memory_domain(), lender_key, memory);
}

uint32_t LocalContextPlane::memory_domain() const
{
    AV_SCOPE("LocalContextPlane::memory_domain");
    return library_.domain();
}

bool LocalContextPlane::shares_memory() const
{
    AV_SCOPE("LocalContextPlane::shares_memory");
    return library_.shares_memory();
}

Status LocalContextPlane::create(uint32_t id, const char *name, ContextReply &)
{
    AV_SCOPE("LocalContextPlane::create");
    return contexts_.create(id, name);
}

Status LocalContextPlane::destroy(uint32_t id)
{
    AV_SCOPE("LocalContextPlane::destroy");
    return contexts_.destroy(id);
}

void LocalContextPlane::destroy_all()
{
    AV_SCOPE("LocalContextPlane::destroy_all");
    contexts_.destroy_all();
}

bool LocalContextPlane::holds(uint32_t id)
{
    AV_SCOPE("LocalContextPlane::holds");
    return contexts_.find(id) != nullptr;
}

Status LocalContextPlane::bind(uint32_t id, const ContextSetup &setup, const CapsetInfo &capset, ContextReply &)
{
    AV_SCOPE("LocalContextPlane::bind");
    DeviceContext *const context = contexts_.find(id);
    const uint32_t share = setup.options().share_context();
    if (context == nullptr || (share != 0u && !contexts_.can_share(id, share))) return Status::invalid_parameter;
    return context->bind(setup, capset);
}

bool LocalContextPlane::holds_doorbell(uint32_t index)
{
    AV_SCOPE("LocalContextPlane::holds_doorbell");
    return contexts_.holds_doorbell(index);
}

bool LocalContextPlane::retiring_pins(uint32_t resource)
{
    AV_SCOPE("LocalContextPlane::retiring_pins");
    return contexts_.retiring_pins(resource);
}

bool LocalContextPlane::awaits_retiring_writer(uint32_t resource)
{
    AV_SCOPE("LocalContextPlane::awaits_retiring_writer");
    return contexts_.awaits_retiring_writer(resource);
}

uint32_t LocalContextPlane::live() const
{
    AV_SCOPE("LocalContextPlane::live");
    return contexts_.live();
}

uint32_t LocalContextPlane::reaping() const
{
    AV_SCOPE("LocalContextPlane::reaping");
    return contexts_.reaping();
}

bool LocalContextPlane::export_image(const uint8_t *, uint64_t key, AvExportedImage &image)
{
    AV_SCOPE("LocalContextPlane::export_image");
    contexts_.settle_d3d();
    return library_.export_image(key, image);
}

bool LocalContextPlane::exports_off_main_loop() const
{
    AV_SCOPE("LocalContextPlane::exports_off_main_loop");
    return true;
}

bool LocalContextPlane::post_export(const uint8_t *, uint32_t, uint64_t)
{
    AV_SCOPE("LocalContextPlane::post_export");
    return false;
}

bool LocalContextPlane::exporting(uint32_t) const
{
    AV_SCOPE("LocalContextPlane::exporting");
    return false;
}

void LocalContextPlane::take_answers()
{
    AV_SCOPE("LocalContextPlane::take_answers");
}

bool LocalContextPlane::composes() const
{
    AV_SCOPE("LocalContextPlane::composes");
    return library_.composes();
}

bool LocalContextPlane::compose_planes(const uint8_t *, const AvScanoutPlane *planes, uint32_t count, uint32_t width,
                                       uint32_t height, AvExportedImage &image)
{
    AV_SCOPE("LocalContextPlane::compose_planes");
    return library_.compose_planes(planes, count, width, height, image);
}

bool LocalContextPlane::read_image(const uint8_t *, uint64_t key, void *pixels, uint32_t stride, uint32_t width,
                                   uint32_t height)
{
    AV_SCOPE("LocalContextPlane::read_image");
    contexts_.settle_d3d();
    return library_.read_image(key, pixels, stride, width, height);
}

bool LocalContextPlane::reads_frames() const
{
    AV_SCOPE("LocalContextPlane::reads_frames");
    return library_.available();
}

bool LocalContextPlane::map_frame(const uint8_t *, const SurfacePoint &frame, uint32_t wait_ms, AvFrameView &view)
{
    AV_SCOPE("LocalContextPlane::map_frame");
    return library_.map_frame(frame, wait_ms, view);
}

void LocalContextPlane::unmap_frame(const uint8_t *, const SurfacePoint &frame)
{
    AV_SCOPE("LocalContextPlane::unmap_frame");
    library_.unmap_frame(frame);
}

bool LocalContextPlane::copies_surfaces() const
{
    AV_SCOPE("LocalContextPlane::copies_surfaces");
    return library_.available();
}

bool LocalContextPlane::copy_surface(const uint8_t *, const SurfacePair &surfaces, const AvCopyRegion *regions,
                                     uint32_t count, uint32_t wait_ms)
{
    AV_SCOPE("LocalContextPlane::copy_surface");
    contexts_.settle_d3d();
    return library_.copy_surface(surfaces, regions, count, wait_ms);
}

bool LocalContextPlane::reads_surfaces() const
{
    AV_SCOPE("LocalContextPlane::reads_surfaces");
    return library_.available();
}

bool LocalContextPlane::map_surface(const uint8_t *, uint64_t surface, uint32_t wait_ms, AvFrameView &view)
{
    AV_SCOPE("LocalContextPlane::map_surface");
    contexts_.settle_d3d();
    return library_.map_surface(surface, wait_ms, view);
}

void LocalContextPlane::unmap_surface(const uint8_t *, uint64_t surface)
{
    AV_SCOPE("LocalContextPlane::unmap_surface");
    library_.unmap_surface(surface);
}

bool LocalContextPlane::exports_surfaces() const
{
    AV_SCOPE("LocalContextPlane::exports_surfaces");
    return library_.available();
}

bool LocalContextPlane::export_surface(const uint8_t *, uint64_t surface, uint32_t flags, AvExportedImage &image)
{
    AV_SCOPE("LocalContextPlane::export_surface");
    return library_.export_surface(surface, flags, image);
}

bool LocalContextPlane::sync_surface(const uint8_t *, uint64_t surface, uint32_t flags, uint64_t &writes, int &fd)
{
    AV_SCOPE("LocalContextPlane::sync_surface");
    return library_.sync_surface(surface, flags, writes, fd);
}

void LocalContextPlane::report(StateWriter &writer)
{
    AV_SCOPE("LocalContextPlane::report");
    contexts_.report(writer);
}

bool LocalContextPlane::invariants_hold() const
{
    AV_SCOPE("LocalContextPlane::invariants_hold");
    return contexts_.invariants_hold();
}

}
