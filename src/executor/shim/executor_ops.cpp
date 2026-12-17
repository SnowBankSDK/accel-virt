#include "core/support/object_storage.hpp"
#include "core/trace/function_scope.hpp"
#include "device/abi/av_executor.h"
#include "executor/context_session.hpp"
#include "executor/egl_entry_gate.hpp"
#include "executor/executor_log.hpp"
#include "executor/executor_root.hpp"
#include "device/host/stdio_log.hpp"
#include "device/shim/host_trace.hpp"
#include "device/shim/implicit_layer_gate.hpp"
#include "executor/shim/loader_host_apis.hpp"
#include "executor/shim/reporter_state_source.hpp"
#include "device/shim/state_socket.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"

#include <EGL/egl.h>
#include <dlfcn.h>

namespace {

class Library {
public:
    av::ContextSession *create(uint32_t sub_api, const AvContextOptions &options, av::ContextSession *share)
    {
        AV_SCOPE("Library::create");
        return root().open(sub_api, options, share);
    }

    void destroy(av::ContextSession *session)
    {
        AV_SCOPE("Library::destroy");
        root().close(session);
    }

    av::ExecutorRoot &root()
    {
        AV_SCOPE("Library::root");
        if (!asked_) {
            asked_ = true;
            av::ImplicitLayerGate().close_implicit_layers();
            (void)trace_.construct();
            (void)trace_.object().start("executor");
            (void)sink_.construct(stderr);
            (void)log_.construct(sink_.object());
            (void)apis_.construct(log_.object());
            (void)root_.construct(log_.object());
            apis_.object().open();
            (void)root_.object().initialize(apis_.object());
            if (trace_.object().started()) serve_state();
        }
        return root_.object();
    }

    void close_devices()
    {
        AV_SCOPE("Library::close_devices");
        if (!asked_) return;
        if (root_.object().wait_empty()) apis_.object().close_direct3d();
        else log_.object().sessions().write("the host's Direct3D devices stay open at the end of the process: a session is still on them");
    }

private:
    void serve_state()
    {
        AV_SCOPE("Library::serve_state");
        Dl_info self = {};
        if (dladdr(static_cast<void *>(this), &self) == 0 || self.dli_fname == nullptr) return;
        if (dlopen(self.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) == nullptr) return;
        (void)source_.construct(root_.object());
        (void)socket_.construct();
        (void)socket_.object().start("executor", trace_.object().process(), source_.object());
    }

    av::ObjectStorage<av::HostTrace>      trace_;
    av::ObjectStorage<av::StdioLog>       sink_;
    av::ObjectStorage<av::ExecutorLog>    log_;
    av::ObjectStorage<av::LoaderHostApis> apis_;
    av::ObjectStorage<av::ExecutorRoot>   root_;
    av::ObjectStorage<av::ReporterStateSource> source_;
    av::ObjectStorage<av::StateSocket>    socket_;
    bool                                  asked_ = false;
};

Library library;

av::ContextSession *session_of(AvExecutor *executor)
{
    AV_SCOPE("session_of");
    return static_cast<av::ContextSession *>(static_cast<void *>(executor));
}

AvExecutor *handle_of(av::ContextSession *session)
{
    AV_SCOPE("handle_of");
    return static_cast<AvExecutor *>(static_cast<void *>(session));
}

uint32_t sub_apis(void *)
{
    AV_SCOPE("sub_apis");
    return library.root().sub_apis();
}

uint32_t open_domain(void *, const uint8_t *gpu_uuid, uint32_t vram_reserve_mib, uint64_t host_ram_bytes,
                     uint64_t host_ram_floor_bytes, uint32_t flags, uint64_t video_bytes)
{
    AV_SCOPE("open_domain");
    return library.root().open_domain(gpu_uuid, vram_reserve_mib, host_ram_bytes, host_ram_floor_bytes, flags, video_bytes);
}

void close_domain(void *, uint32_t domain)
{
    AV_SCOPE("close_domain");
    library.root().close_domain(domain);
}

uint32_t shares_memory(void *, uint32_t domain)
{
    AV_SCOPE("shares_memory");
    return library.root().shares_memory(domain) ? 1u : 0u;
}

AvExecutor *create(void *, uint32_t sub_api, const AvContextOptions *options, AvExecutor *share)
{
    AV_SCOPE("create");
    return options != nullptr ? handle_of(library.create(sub_api, *options, session_of(share))) : nullptr;
}

void destroy(void *, AvExecutor *executor)
{
    AV_SCOPE("destroy");
    library.destroy(session_of(executor));
}

uint32_t execute(void *, AvExecutor *executor, uint32_t command_id, const uint8_t *payload,
                 size_t size, uint8_t *reply, size_t reply_capacity, size_t *reply_size)
{
    AV_SCOPE("execute");
    av::ContextSession *const session = session_of(executor);
    size_t                    answer = 0u;
    const uint32_t result = session != nullptr
                                ? session->execute(command_id, payload, size, reply, reply_capacity,
                                                   answer)
                                : AV_DEVICE_LOST;
    if (reply_size != nullptr) *reply_size = answer;
    return result;
}

size_t answer_part(void *, AvExecutor *executor, uint64_t offset, uint8_t *out, size_t capacity, uint64_t *length)
{
    AV_SCOPE("answer_part");
    av::ContextSession *const session = session_of(executor);
    uint64_t                  kept = 0u;
    const size_t copied = session != nullptr ? session->answer_part(offset, out, capacity, kept) : 0u;
    if (length != nullptr) *length = kept;
    return copied;
}

uint32_t allocate_memory(void *, uint32_t domain, uint64_t key, uint64_t size, uint32_t request,
                         AvHostMemory *memory)
{
    AV_SCOPE("allocate_memory");
    if (memory == nullptr) return 1u;
    return library.root().allocate_memory(domain, key, size, request, *memory) == av::Status::ok ? 0u : 1u;
}

void free_memory(void *, uint32_t domain, uint64_t key)
{
    AV_SCOPE("free_memory");
    library.root().free_memory(domain, key);
}

uint32_t alias_memory(void *, uint32_t domain, uint64_t key, uint32_t from_domain, uint64_t from_key,
                      AvHostMemory *memory)
{
    AV_SCOPE("alias_memory");
    if (memory == nullptr) return 1u;
    return library.root().alias_memory(domain, key, from_domain, from_key, *memory) == av::Status::ok ? 0u : 1u;
}

uint32_t import_blob(void *, AvExecutor *executor, uint64_t blob_id, uint64_t memory_key, uint32_t role,
                     uint64_t role_named)
{
    AV_SCOPE("import_blob");
    av::ContextSession *const session = session_of(executor);
    av::BlobRole        decoded;
    if (session == nullptr || decoded.decode(role, role_named) != av::Status::ok) return AV_UNDECODABLE;
    return session->import_blob(blob_id, memory_key, decoded);
}

void release_blob(void *, AvExecutor *executor, uint64_t blob_id)
{
    AV_SCOPE("release_blob");
    av::ContextSession *const session = session_of(executor);
    if (session != nullptr) session->release_blob(blob_id);
}

uint64_t imported_handle(void *, AvExecutor *executor, uint64_t blob_id)
{
    AV_SCOPE("imported_handle");
    return library.root().imported_handle(session_of(executor), blob_id);
}

void set_signal(void *, AvExecutor *executor, void (*signal)(void *context), void *context)
{
    AV_SCOPE("set_signal");
    library.root().set_signal(session_of(executor), signal, context);
}

uint32_t share_object(void *, AvExecutor *executor, uint64_t object_id, uint32_t kind, uint64_t size,
                      uint64_t wire_handle)
{
    AV_SCOPE("share_object");
    return library.root().share_object(session_of(executor), object_id, kind, size, wire_handle);
}

uint32_t open_object(void *, AvExecutor *executor, uint64_t object_id, uint32_t kind, uint64_t size, uint64_t into,
                     uint64_t *wire_handle)
{
    AV_SCOPE("open_object");
    return wire_handle != nullptr
               ? library.root().open_object(session_of(executor), object_id, kind, size, into, *wire_handle)
               : AV_SHARED_REFUSED;
}

void close_object(void *, AvExecutor *executor, uint64_t object_id, uint64_t wire_handle)
{
    AV_SCOPE("close_object");
    library.root().close_object(session_of(executor), object_id, wire_handle);
}

uint32_t read_image(void *, uint32_t domain, uint64_t key, void *pixels, uint32_t stride, uint32_t width,
                    uint32_t height)
{
    AV_SCOPE("read_image");
    return library.root().read_image(domain, key, pixels, stride, width, height) ? AV_EXECUTED : AV_UNKNOWN;
}

uint32_t export_image(void *, uint32_t domain, uint64_t key, AvExportedImage *image)
{
    AV_SCOPE("export_image");
    return image != nullptr && library.root().export_image(domain, key, *image) ? AV_EXECUTED : AV_UNKNOWN;
}

uint32_t compose_planes(void *, uint32_t domain, const AvScanoutPlane *planes, uint32_t count, uint32_t width,
                        uint32_t height, AvExportedImage *image)
{
    AV_SCOPE("compose_planes");
    return image != nullptr && library.root().compose_planes(domain, planes, count, width, height, *image)
               ? AV_EXECUTED
               : AV_UNKNOWN;
}

uint32_t map_frame(void *, uint32_t domain, uint64_t surface, uint32_t point, uint32_t wait_ms, AvFrameView *view)
{
    AV_SCOPE("map_frame");
    return view != nullptr && library.root().map_frame(domain, av::SurfacePoint(surface, point), wait_ms, *view)
               ? AV_EXECUTED
               : AV_UNKNOWN;
}

void unmap_frame(void *, uint32_t domain, uint64_t surface, uint32_t point)
{
    AV_SCOPE("unmap_frame");
    library.root().unmap_frame(domain, av::SurfacePoint(surface, point));
}

uint32_t export_surface(void *, uint32_t domain, uint64_t surface, uint32_t flags, AvExportedImage *image)
{
    AV_SCOPE("export_surface");
    if (image == nullptr) return AV_UNKNOWN;
    if (library.root().export_surface(domain, surface, flags, *image)) return AV_EXECUTED;
    return image->reserved == AV_EXPORT_UNAVAILABLE ? AV_EXPORT_UNAVAILABLE : AV_UNKNOWN;
}

uint32_t sync_surface(void *, uint32_t domain, uint64_t surface, uint32_t flags, uint64_t *writes, int *fd)
{
    AV_SCOPE("sync_surface");
    return writes != nullptr && fd != nullptr && library.root().sync_surface(domain, surface, flags, *writes, *fd)
               ? AV_EXECUTED
               : AV_UNKNOWN;
}

uint32_t copy_surface(void *, uint32_t domain, uint64_t source, uint64_t destination, const AvCopyRegion *regions,
                      uint32_t count, uint32_t wait_ms)
{
    AV_SCOPE("copy_surface");
    return regions != nullptr && library.root().copy_surface(domain, av::SurfacePair(source, destination), regions, count, wait_ms)
               ? AV_EXECUTED
               : AV_UNKNOWN;
}

uint32_t map_surface(void *, uint32_t domain, uint64_t surface, uint32_t wait_ms, AvFrameView *view)
{
    AV_SCOPE("map_surface");
    return view != nullptr && library.root().map_surface(domain, surface, wait_ms, *view) ? AV_EXECUTED : AV_UNKNOWN;
}

void unmap_surface(void *, uint32_t domain, uint64_t surface)
{
    AV_SCOPE("unmap_surface");
    library.root().unmap_surface(domain, surface);
}

void release_shared(void *, uint32_t domain, uint64_t object_id)
{
    AV_SCOPE("release_shared");
    library.root().release_shared(domain, object_id);
}

void end_batch(void *, AvExecutor *executor)
{
    AV_SCOPE("end_batch");
    av::ContextSession *const session = session_of(executor);
    if (session != nullptr) session->end_batch();
}

void await_batch(void *, AvExecutor *executor)
{
    AV_SCOPE("await_batch");
    av::ContextSession *const session = session_of(executor);
    if (session != nullptr) session->await_batch();
}

uint32_t poll(void *, AvExecutor *executor)
{
    AV_SCOPE("poll");
    av::ContextSession *const session = session_of(executor);
    return session != nullptr ? session->poll() : AV_POLL_IDLE;
}

uint32_t lose_device(void *, AvExecutor *executor)
{
    AV_SCOPE("lose_device");
    return library.root().lose_device(session_of(executor));
}

void gpu_progress(void *, AvExecutor *executor, uint64_t *marked, uint64_t *reached)
{
    AV_SCOPE("gpu_progress");
    uint64_t                  at = 0u;
    uint64_t                  done = 0u;
    av::ContextSession *const session = session_of(executor);
    if (session != nullptr) session->gpu_progress(at, done);
    if (marked != nullptr) *marked = at;
    if (reached != nullptr) *reached = done;
}

void channel_stats(void *, AvExecutor *executor, uint32_t context_id, const uint8_t *body, size_t size)
{
    AV_SCOPE("channel_stats");
    av::ContextSession *const session = session_of(executor);
    if (session != nullptr && body != nullptr) session->channel_stats(context_id, body, size);
}

uint32_t place_memory(void *, AvExecutor *executor, uint64_t size, uint32_t request, uint64_t named, AvHostMemory *memory)
{
    AV_SCOPE("place_memory");
    if (memory == nullptr) return 1u;
    return library.root().place_memory(session_of(executor), size, request, named, *memory) == av::Status::ok ? 0u : 1u;
}

uint64_t extend_lease(void *, AvExecutor *executor, uint32_t kind, uint64_t bytes, uint64_t least)
{
    AV_SCOPE("extend_lease");
    return library.root().extend_lease(session_of(executor), kind, bytes, least);
}

void return_lease(void *, AvExecutor *executor, uint32_t kind, uint64_t bytes)
{
    AV_SCOPE("return_lease");
    library.root().return_lease(session_of(executor), kind, bytes);
}

void *leave_thread(void *)
{
    AV_SCOPE("leave_thread");
    void *const kept = av::EglEntryGate::process().retire();
    if (kept != nullptr) static_cast<void>(eglReleaseThread());
    return kept;
}

void thread_joined(void *, void *left)
{
    AV_SCOPE("thread_joined");
    av::EglEntryGate::process().joined(left);
}

void close_devices(void *)
{
    AV_SCOPE("close_devices");
    library.close_devices();
}

const AvExecutorOps table = {AV_EXECUTOR_ABI_VERSION,
                              nullptr,
                              sub_apis,
                              open_domain,
                              close_domain,
                              shares_memory,
                              allocate_memory,
                              free_memory,
                              alias_memory,
                              create,
                              destroy,
                              execute,
                              end_batch,
                              await_batch,
                              poll,
                              gpu_progress,
                              set_signal,
                              import_blob,
                              release_blob,
                              imported_handle,
                              share_object,
                              open_object,
                              close_object,
                              release_shared,
                              read_image,
                              export_image,
                              map_frame,
                              unmap_frame,
                              export_surface,
                              sync_surface,
                              copy_surface,
                              map_surface,
                              unmap_surface,
                              compose_planes,
                              lose_device,
                              answer_part,
                              channel_stats,
                              place_memory,
                              extend_lease,
                              return_lease,
                              leave_thread,
                              thread_joined,
                              close_devices};

}

extern "C" __attribute__((visibility("default"))) const AvExecutorOps *av_executor_ops(void)
{
    return &table;
}
