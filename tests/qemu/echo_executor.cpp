#include "av_executor.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr std::uint32_t echo = 0x10001u;
constexpr std::uint32_t undecodable = 0x10002u;
constexpr std::uint32_t lose_device = 0x10003u;
constexpr std::uint32_t crash = 0x10007u;
constexpr std::uint32_t count = 0x10004u;
constexpr std::uint32_t peek = 0x10005u;
constexpr std::uint32_t poke = 0x10006u;
constexpr std::uint32_t options_asked = 0x30007u;
constexpr std::uint64_t handle_bit = 0x4000000000000000u;
constexpr std::uint64_t page = 4096u;
constexpr std::size_t   max_imports = 16u;
constexpr std::size_t   max_memories = 256u;

struct Memory {
    std::uint32_t domain;
    std::uint64_t key;
    std::uint32_t request;
    int           fd;
    std::uint8_t *pointer;
    std::uint64_t size;
    bool          live;
};

Memory          memories[max_memories];
pthread_mutex_t memories_lock = PTHREAD_MUTEX_INITIALIZER;

struct Import {
    std::uint64_t  blob_id;
    std::uint8_t  *pointer;
    std::uint64_t  size;
    std::uint32_t  memory_type;
    bool           live;
};

struct Executor {
    pthread_t     thread;
    std::uint64_t executed;
    std::uint64_t ordinal;
    bool          one_thread;
    Import        imports[max_imports];
    AvContextOptions options;
    std::uint64_t     shares;
    bool              lost;
    std::uint8_t     *kept;
    std::size_t       kept_length;
};

Executor *executor_of(AvExecutor *handle) { return static_cast<Executor *>(static_cast<void *>(handle)); }

Import *import_named(Executor *executor, std::uint64_t handle)
{
    for (Import &import : executor->imports)
        if (import.live && (import.blob_id | handle_bit) == handle) return &import;
    return nullptr;
}

std::uint32_t live_imports(const Executor *executor)
{
    std::uint32_t live = 0u;
    for (const Import &import : executor->imports) live += import.live ? 1u : 0u;
    return live;
}

std::uint8_t *range_of(Executor *executor, const std::uint8_t *payload, std::size_t size, std::size_t length,
                       Import *&import)
{
    std::uint64_t handle = 0u;
    std::uint64_t offset = 0u;
    if (size < 16u) return nullptr;
    std::memcpy(&handle, payload, 8u);
    std::memcpy(&offset, payload + 8u, 8u);
    import = import_named(executor, handle);
    if (import == nullptr || offset > import->size || length > import->size - offset) return nullptr;
    return import->pointer + offset;
}

void answer_peek(Executor *executor, const std::uint8_t *payload, std::size_t size, std::uint8_t *reply,
                 std::size_t capacity, std::size_t *reply_size)
{
    std::uint32_t wanted = 0u;
    if (size >= 20u) std::memcpy(&wanted, payload + 16u, 4u);
    Import *import = nullptr;
    const std::uint8_t *const bytes = range_of(executor, payload, size, wanted, import);
    *reply_size = 16u + (bytes != nullptr ? wanted : 0u);
    if (capacity < *reply_size) return;
    std::memset(reply, 0, 16u);
    if (import == nullptr) return;
    const std::uint32_t live = live_imports(executor);
    std::memcpy(reply, &import->memory_type, 4u);
    std::memcpy(reply + 4u, &live, 4u);
    std::memcpy(reply + 8u, &import->size, 8u);
    if (bytes != nullptr && wanted != 0u) std::memcpy(reply + 16u, bytes, wanted);
}

void answer_poke(Executor *executor, const std::uint8_t *payload, std::size_t size, std::uint8_t *reply,
                 std::size_t capacity, std::size_t *reply_size)
{
    Import *import = nullptr;
    const std::size_t          length = size > 16u ? size - 16u : 0u;
    std::uint8_t *const        bytes = range_of(executor, payload, size, length, import);
    const std::uint32_t        written = bytes != nullptr ? 1u : 0u;
    if (bytes != nullptr && length != 0u) std::memcpy(bytes, payload + 16u, length);
    *reply_size = 4u;
    if (capacity >= 4u) std::memcpy(reply, &written, 4u);
}

std::uint64_t created = 0u;
std::uint32_t domains = 0u;

std::uint64_t from_environment(const char *name)
{
    const char *const value = std::getenv(name);
    if (value == nullptr) return 0u;
    std::uint64_t number = 0u;
    for (const char *digit = value; *digit >= '0' && *digit <= '9'; digit++)
        number = number * 10u + static_cast<std::uint64_t>(*digit - '0');
    return number;
}

void stall(std::uint64_t milliseconds)
{
    if (milliseconds == 0u) return;
    const timespec sleep = {static_cast<time_t>(milliseconds / 1000u),
                            static_cast<long>((milliseconds % 1000u) * 1000000u)};
    static_cast<void>(nanosleep(&sleep, nullptr));
}

std::uint32_t sub_apis(void *)
{
    const std::uint32_t opengl = std::getenv("AV_ECHO_OPENGL") != nullptr ? AV_EXECUTOR_SUB_API_OPENGL : 0u;
    return AV_EXECUTOR_SUB_API_VULKAN | opengl;
}

AvExecutor *make(void *opaque, std::uint32_t sub_api)
{
    if ((sub_apis(opaque) & sub_api) == 0u || sub_api == 0u || (sub_api & (sub_api - 1u)) != 0u) return nullptr;
    if (std::getenv("AV_ECHO_FAIL_CREATE") != nullptr) return nullptr;
    auto *const executor = static_cast<Executor *>(std::calloc(1u, sizeof(Executor)));
    if (executor == nullptr) return nullptr;
    executor->thread = pthread_self();
    executor->ordinal = ++created;
    executor->one_thread = true;
    return static_cast<AvExecutor *>(static_cast<void *>(executor));
}

bool defaults(const AvContextOptions *options)
{
    return options == nullptr || (options->major == 0u && options->minor == 0u && options->profile == 0u &&
                                  options->flags == 0u);
}

AvExecutor *create(void *opaque, std::uint32_t sub_api, const AvContextOptions *options, AvExecutor *share)
{
    const bool opengl = sub_api == AV_EXECUTOR_SUB_API_OPENGL;
    if (options == nullptr || options->domain == 0u || options->domain > __atomic_load_n(&domains, __ATOMIC_ACQUIRE)) return nullptr;
    if ((!defaults(options) || share != nullptr) && !opengl) return nullptr;
    if (options->major > 4u) return nullptr;
    AvExecutor *const made = make(opaque, sub_api);
    if (made == nullptr) return nullptr;
    Executor *const executor = executor_of(made);
    executor->options = *options;
    executor->shares = share != nullptr ? executor_of(share)->ordinal : 0u;
    return made;
}

void destroy(void *, AvExecutor *handle)
{
    std::free(executor_of(handle)->kept);
    std::free(handle);
}

void keep(Executor *executor, const std::uint8_t *payload, std::size_t size)
{
    executor->kept = static_cast<std::uint8_t *>(std::malloc(size));
    if (executor->kept != nullptr) std::memcpy(executor->kept, payload, size);
    executor->kept_length = executor->kept != nullptr ? size : 0u;
}

std::size_t answer_part(void *, AvExecutor *handle, std::uint64_t offset, std::uint8_t *out, std::size_t capacity,
                        std::uint64_t *length)
{
    const Executor *const executor = executor_of(handle);
    *length = executor->kept_length;
    if (offset >= executor->kept_length) return 0u;
    const std::size_t left = executor->kept_length - static_cast<std::size_t>(offset);
    const std::size_t copied = left < capacity ? left : capacity;
    std::memcpy(out, executor->kept + offset, copied);
    return copied;
}

std::uint32_t execute(void *, AvExecutor *handle, std::uint32_t id, const std::uint8_t *payload, std::size_t size,
                      std::uint8_t *reply, std::size_t capacity, std::size_t *reply_size)
{
    auto *const executor = static_cast<Executor *>(static_cast<void *>(handle));
    executor->one_thread = executor->one_thread && pthread_equal(executor->thread, pthread_self()) != 0;
    *reply_size = 0u;
    if (executor->lost) return AV_DEVICE_LOST;
    std::free(executor->kept);
    executor->kept = nullptr;
    executor->kept_length = 0u;
    const std::uint64_t only = from_environment("AV_ECHO_ONLY_NTH");
    const bool steered = only == 0u || only == executor->ordinal;
    if (steered) stall(from_environment("AV_ECHO_STALL_MS"));
    const std::uint64_t fault_after = from_environment("AV_ECHO_FAULT_AFTER");
    if (steered && fault_after != 0u && executor->executed + 1u >= fault_after) return AV_DEVICE_LOST;
    switch (id) {
    case echo:
        *reply_size = size;
        if (size <= capacity && size != 0u) std::memcpy(reply, payload, size);
        if (size > capacity && reply != nullptr) keep(executor, payload, size);
        break;
    case undecodable: return AV_UNDECODABLE;
    case lose_device: return AV_DEVICE_LOST;
    case crash:
        if (std::getenv("AV_ECHO_ALLOW_CRASH") == nullptr) return AV_UNKNOWN;
        std::abort();
    case peek: answer_peek(executor, payload, size, reply, capacity, reply_size); break;
    case poke: answer_poke(executor, payload, size, reply, capacity, reply_size); break;
    case options_asked: {
        *reply_size = 12u;
        if (capacity < 12u) break;
        reply[0] = executor->options.major;
        reply[1] = executor->options.minor;
        reply[2] = executor->options.profile;
        reply[3] = executor->options.flags;
        std::memcpy(reply + 4u, &executor->shares, 8u);
        break;
    }
    case count: {
        const std::uint32_t flag = executor->one_thread ? 1u : 0u;
        *reply_size = 12u;
        if (capacity >= 12u) {
            std::memcpy(reply, &executor->executed, 8u);
            std::memcpy(reply + 8, &flag, 4u);
        }
        break;
    }
    default: return AV_UNKNOWN;
    }
    executor->executed++;
    return AV_EXECUTED;
}

std::uint32_t allocate_memory(void *, std::uint32_t domain, std::uint64_t key, std::uint64_t size,
                              std::uint32_t request, AvHostMemory *memory)
{
    if (memory == nullptr || size == 0u || size % page != 0u) return 1u;
    if (domain == 0u || domain > __atomic_load_n(&domains, __ATOMIC_ACQUIRE)) return 1u;
    const int fd = memfd_create("av-echo-memory", MFD_CLOEXEC);
    if (fd < 0) return 1u;
    void *const mapped =
        ftruncate(fd, static_cast<off_t>(size)) == 0 ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
                                                     : MAP_FAILED;
    pthread_mutex_lock(&memories_lock);
    Memory *slot = nullptr;
    for (Memory &held : memories)
        if (!held.live && slot == nullptr) slot = &held;
    if (slot != nullptr && mapped != MAP_FAILED)
        *slot = Memory{domain, key, request, fd, static_cast<std::uint8_t *>(mapped), size, true};
    pthread_mutex_unlock(&memories_lock);
    if (slot == nullptr || mapped == MAP_FAILED) {
        if (mapped != MAP_FAILED) munmap(mapped, size);
        close(fd);
        return 1u;
    }
    memory->fd = dup(fd);
    memory->caching = AV_MEMORY_WRITE_BACK;
    memory->size = size;
    return 0u;
}

void free_memory(void *, std::uint32_t domain, std::uint64_t key)
{
    pthread_mutex_lock(&memories_lock);
    for (Memory &held : memories)
        if (held.live && held.domain == domain && held.key == key) held.live = false;
    pthread_mutex_unlock(&memories_lock);
}

std::uint32_t alias_memory(void *, std::uint32_t, std::uint64_t, std::uint32_t, std::uint64_t, AvHostMemory *)
{
    return 1u;
}

std::uint32_t import_blob(void *, AvExecutor *handle, std::uint64_t blob_id, std::uint64_t memory_key, std::uint32_t,
                          std::uint64_t)
{
    Executor *const executor = executor_of(handle);
    pthread_mutex_lock(&memories_lock);
    const Memory *found = nullptr;
    for (const Memory &held : memories)
        if (held.live && held.domain == executor->options.domain && held.key == memory_key) found = &held;
    const Memory memory = found != nullptr ? *found : Memory{};
    pthread_mutex_unlock(&memories_lock);
    if (found == nullptr) return AV_UNDECODABLE;
    for (Import &import : executor->imports) {
        if (import.live) continue;
        import = Import{blob_id, memory.pointer, memory.size, memory.request, true};
        return AV_EXECUTED;
    }
    return AV_UNDECODABLE;
}

void release_blob(void *, AvExecutor *handle, std::uint64_t blob_id)
{
    for (Import &import : executor_of(handle)->imports)
        if (import.live && import.blob_id == blob_id) import.live = false;
}

std::uint64_t imported_handle(void *, AvExecutor *handle, std::uint64_t blob_id)
{
    return import_named(executor_of(handle), blob_id | handle_bit) != nullptr ? blob_id | handle_bit : 0u;
}

void set_signal(void *, AvExecutor *, void (*)(void *), void *) {}

std::uint32_t open_domain(void *, const std::uint8_t *, std::uint32_t, std::uint64_t, std::uint64_t, std::uint32_t, std::uint64_t) { return __atomic_add_fetch(&domains, 1u, __ATOMIC_ACQ_REL); }
void          close_domain(void *, std::uint32_t) {}
std::uint32_t shares_memory(void *, std::uint32_t domain) { return domain != 0u && domain <= __atomic_load_n(&domains, __ATOMIC_ACQUIRE) ? 1u : 0u; }

void          end_batch(void *, AvExecutor *) {}
void          await_batch(void *, AvExecutor *) {}
std::uint32_t poll(void *, AvExecutor *handle)
{
    return handle != nullptr && executor_of(handle)->lost ? AV_POLL_LOST : AV_POLL_IDLE;
}

std::uint32_t lose_executor_device(void *, AvExecutor *handle)
{
    if (handle == nullptr) return AV_UNKNOWN;
    executor_of(handle)->lost = true;
    return AV_EXECUTED;
}
void          gpu_progress(void *, AvExecutor *, std::uint64_t *marked, std::uint64_t *reached)
{
    *marked = 0u;
    *reached = 0u;
}

std::uint32_t share_object(void *, AvExecutor *, std::uint64_t, std::uint32_t, std::uint64_t, std::uint64_t)
{
    return AV_SHARED_REFUSED;
}
std::uint32_t open_object(void *, AvExecutor *, std::uint64_t, std::uint32_t, std::uint64_t, std::uint64_t,
                          std::uint64_t *)
{
    return AV_SHARED_REFUSED;
}
void close_object(void *, AvExecutor *, std::uint64_t, std::uint64_t) {}

std::uint32_t read_image(void *, std::uint32_t, std::uint64_t, void *, std::uint32_t, std::uint32_t, std::uint32_t)
{
    return AV_UNKNOWN;
}
std::uint32_t export_image(void *, std::uint32_t, std::uint64_t, AvExportedImage *) { return AV_UNKNOWN; }
std::uint32_t map_frame(void *, std::uint32_t, std::uint64_t, std::uint32_t, std::uint32_t, AvFrameView *)
{
    return AV_UNKNOWN;
}
void unmap_frame(void *, std::uint32_t, std::uint64_t, std::uint32_t) {}

constexpr std::uint32_t surface_edge = 64u;
constexpr std::size_t   max_released = 64u;
pthread_mutex_t         released_lock = PTHREAD_MUTEX_INITIALIZER;
std::uint64_t           released[max_released] = {};

bool surface_released(std::uint64_t surface)
{
    pthread_mutex_lock(&released_lock);
    bool found = surface == 0u;
    for (const std::uint64_t gone : released) found = found || gone == surface;
    pthread_mutex_unlock(&released_lock);
    return found;
}

void release_shared(void *, std::uint32_t, std::uint64_t object_id)
{
    pthread_mutex_lock(&released_lock);
    if (object_id == 0u) std::memset(released, 0, sizeof released);
    for (std::uint64_t &slot : released) {
        if (object_id == 0u || slot != 0u) continue;
        slot = object_id;
        break;
    }
    pthread_mutex_unlock(&released_lock);
}

std::uint32_t export_surface(void *, std::uint32_t, std::uint64_t surface, std::uint32_t, AvExportedImage *image)
{
    constexpr std::uint32_t stride = surface_edge * 4u;
    constexpr std::size_t   bytes = std::size_t{stride} * surface_edge;
    if (image == nullptr || surface_released(surface)) return AV_UNKNOWN;
    const int fd = memfd_create("echo-surface", MFD_CLOEXEC);
    if (fd < 0) return AV_UNKNOWN;
    void *mapped = MAP_FAILED;
    if (ftruncate(fd, static_cast<off_t>(bytes)) == 0)
        mapped = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return AV_UNKNOWN;
    }
    std::memcpy(mapped, &surface, sizeof surface);
    munmap(mapped, bytes);
    *image = AvExportedImage{fd, 0u, surface_edge, surface_edge, stride, 0u, 0x34325241u , 0u, 0u};
    return AV_EXECUTED;
}

std::uint32_t sync_surface(void *, std::uint32_t, std::uint64_t surface, std::uint32_t, std::uint64_t *writes, int *fd)
{
    if (writes == nullptr || fd == nullptr || surface_released(surface)) return AV_UNKNOWN;
    *fd = eventfd(1u, EFD_CLOEXEC);
    if (*fd < 0) return AV_UNKNOWN;
    *writes = surface * 2u;
    return AV_EXECUTED;
}

std::uint32_t copy_surface(void *, std::uint32_t, std::uint64_t, std::uint64_t, const AvCopyRegion *, std::uint32_t,
                           std::uint32_t)
{
    return AV_UNKNOWN;
}

std::uint32_t map_surface(void *, std::uint32_t, std::uint64_t, std::uint32_t, AvFrameView *) { return AV_UNKNOWN; }

void unmap_surface(void *, std::uint32_t, std::uint64_t) {}

void channel_stats(void *, AvExecutor *, std::uint32_t, const std::uint8_t *, std::size_t) {}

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
                              nullptr,
                              lose_executor_device,
                              answer_part,
                              channel_stats,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr,
                              nullptr};

}

extern "C" {

__attribute__((visibility("default")))
const AvExecutorOps *av_executor_ops(void)
{
    return &table;
}

}
