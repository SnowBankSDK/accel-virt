#include "executor/shim/gl_host_import.hpp"

#include "core/trace/function_scope.hpp"
#include "executor/owned_fd.hpp"
#include "executor/sharing/shared_payload.hpp"
#include "executor/shim/gl_context.hpp"
#include "executor/shim/gl_dma_buf_images.hpp"

namespace av {

namespace {
constexpr GLenum handle_type_opaque_fd = 0x9586u;
constexpr GLenum dedicated_memory_object = 0x9581u;
constexpr GLenum major_version = 0x821Bu;
constexpr GLenum minor_version = 0x821Cu;
constexpr GLint  first_version_with_named_storage = 45;
constexpr GLenum device_uuid_count = 0x9596u;
constexpr GLenum device_uuid = 0x9597u;
constexpr GLenum driver_uuid = 0x9598u;

}

GlHostImport::GlHostImport()
    : create_memory_objects_(nullptr), import_memory_fd_(nullptr), memory_parameter_(nullptr),
      delete_memory_objects_(nullptr),
      gen_semaphores_(nullptr), import_semaphore_fd_(nullptr), delete_semaphores_(nullptr),
      get_integerv_(nullptr), unsigned_bytes_(nullptr), unsigned_bytes_at_(nullptr), devices_{}, device_count_(0u),
      extensions_(), errors_(), context_(nullptr), images_(nullptr),
      memory_(false), dma_bufs_(false), buffers_(false), fences_(false), pins_(false)
{
    AV_SCOPE("GlHostImport::GlHostImport");
}

void GlHostImport::attach(GlDmaBufImages &images)
{
    AV_SCOPE("GlHostImport::attach");
    images_ = &images;
}

void GlHostImport::configure(GlContext &context)
{
    AV_SCOPE("GlHostImport::configure");
    context_ = &context;
    if (!context.make_current()) return;
    create_memory_objects_ =
        reinterpret_cast<void(APIENTRY *)(GLsizei, GLuint *)>(context.resolve("glCreateMemoryObjectsEXT"));
    import_memory_fd_ =
        reinterpret_cast<void(APIENTRY *)(GLuint, GLuint64, GLenum, GLint)>(context.resolve("glImportMemoryFdEXT"));
    memory_parameter_ = reinterpret_cast<void(APIENTRY *)(GLuint, GLenum, const GLint *)>(
        context.resolve("glMemoryObjectParameterivEXT"));
    delete_memory_objects_ =
        reinterpret_cast<void(APIENTRY *)(GLsizei, const GLuint *)>(context.resolve("glDeleteMemoryObjectsEXT"));
    gen_semaphores_ = reinterpret_cast<void(APIENTRY *)(GLsizei, GLuint *)>(context.resolve("glGenSemaphoresEXT"));
    import_semaphore_fd_ =
        reinterpret_cast<void(APIENTRY *)(GLuint, GLenum, GLint)>(context.resolve("glImportSemaphoreFdEXT"));
    delete_semaphores_ =
        reinterpret_cast<void(APIENTRY *)(GLsizei, const GLuint *)>(context.resolve("glDeleteSemaphoresEXT"));
    get_integerv_ = reinterpret_cast<void(APIENTRY *)(GLenum, GLint *)>(context.resolve("glGetIntegerv"));
    unsigned_bytes_ =
        reinterpret_cast<void(APIENTRY *)(GLenum, GLubyte *)>(context.resolve("glGetUnsignedBytevEXT"));
    unsigned_bytes_at_ =
        reinterpret_cast<void(APIENTRY *)(GLenum, GLuint, GLubyte *)>(context.resolve("glGetUnsignedBytei_vEXT"));
    extensions_.configure(context);
    errors_.resolve(context);
    learn_devices();
    memory_ = create_memory_objects_ != nullptr && import_memory_fd_ != nullptr &&
              memory_parameter_ != nullptr && delete_memory_objects_ != nullptr && errors_.resolved() && lists("GL_EXT_memory_object_fd");
    dma_bufs_ = memory_ && lists_device(context.dma_buf_driver());
    buffers_ = dma_bufs_ && lists("GL_EXT_memory_object") && names_buffers();
    fences_ = gen_semaphores_ != nullptr && import_semaphore_fd_ != nullptr && delete_semaphores_ != nullptr &&
              errors_.resolved() && lists("GL_EXT_semaphore_fd");
    pins_ = memory_ && lists("GL_AMD_pinned_memory");
}

void GlHostImport::give_back()
{
    AV_SCOPE("GlHostImport::give_back");
    context_ = nullptr;
    device_count_ = 0u;
    memory_ = false;
    dma_bufs_ = false;
    buffers_ = false;
    fences_ = false;
    pins_ = false;
}

// EXT_external_objects names the driver and the devices of the context; an OPAQUE_FD payload is valid here only
// from a driver and device among them.
void GlHostImport::learn_devices()
{
    AV_SCOPE("GlHostImport::learn_devices");
    device_count_ = 0u;
    if (unsigned_bytes_ == nullptr || unsigned_bytes_at_ == nullptr || get_integerv_ == nullptr ||
        !errors_.resolved() || (!lists("GL_EXT_semaphore") && !lists("GL_EXT_memory_object")))
        return;
    static_cast<void>(errors_.clear());
    GLubyte driver[DriverUuids::bytes] = {};
    GLint   count = 0;
    unsigned_bytes_(driver_uuid, driver);
    get_integerv_(device_uuid_count, &count);
    for (GLint index = 0; index < count && device_count_ < most_devices; index++) {
        GLubyte device[DriverUuids::bytes] = {};
        unsigned_bytes_at_(device_uuid, static_cast<GLuint>(index), device);
        devices_[device_count_++] = DriverUuids(driver, device);
    }
    if (!errors_.clear()) device_count_ = 0u;
}

bool GlHostImport::lists_device(const DriverUuids &driver) const
{
    AV_SCOPE("GlHostImport::lists_device");
    for (uint32_t index = 0u; index < device_count_; index++)
        if (devices_[index].same(driver)) return true;
    return false;
}

int GlHostImport::opaque_of(const SharedPayload &payload) const
{
    AV_SCOPE("GlHostImport::opaque_of");
    for (uint32_t index = 0u; index < device_count_; index++) {
        const int fd = payload.opaque_for(devices_[index]);
        if (fd >= 0) return fd;
    }
    return -1;
}

GlContext *GlHostImport::current()
{
    AV_SCOPE("GlHostImport::current");
    if (context_ == nullptr || !context_->make_current()) return nullptr;
    return context_;
}

bool GlHostImport::lists(const char *extension) const
{
    AV_SCOPE("GlHostImport::lists");
    return extensions_.lists(extension);
}

// Every block of memory the executor hands a GL is a dma-buf, and EXT_external_objects_fd imports only an OPAQUE_FD of
// the GL's own driver and device: a dma-buf is one only where the host's Vulkan says so for this GPU and the GL is that
// driver. NVIDIA's GL answers any other descriptor with GL_OUT_OF_MEMORY, and in a process with no X display the
// refusal leaves its Vulkan driver unable to allocate device-local host-visible memory from then on.
bool GlHostImport::imports_memory() const
{
    AV_SCOPE("GlHostImport::imports_memory");
    return dma_bufs_;
}

bool GlHostImport::names_buffers() const
{
    AV_SCOPE("GlHostImport::names_buffers");
    if (lists("GL_ARB_direct_state_access") || lists("GL_EXT_direct_state_access")) return true;
    if (get_integerv_ == nullptr) return false;
    GLint major = 0, minor = 0;
    get_integerv_(major_version, &major);
    get_integerv_(minor_version, &minor);
    return major * 10 + minor >= first_version_with_named_storage;
}

bool GlHostImport::places_buffers() const
{
    AV_SCOPE("GlHostImport::places_buffers");
    return buffers_;
}

// AMD_pinned_memory: the GL reads lent pages through the executor's mapping of them, so a pin needs no memory object of
// them, only a name the GL keeps for it.
bool GlHostImport::pins_pages() const
{
    AV_SCOPE("GlHostImport::pins_pages");
    return pins_;
}

bool GlHostImport::import_memory(int fd, uint64_t size, uint32_t &name)
{
    AV_SCOPE("GlHostImport::import_memory");
    return import_with(fd, size, 0, name);
}

bool GlHostImport::import_dedicated_memory(int fd, uint64_t size, uint32_t &name)
{
    AV_SCOPE("GlHostImport::import_dedicated_memory");
    return import_with(fd, size, 1, name);
}

bool GlHostImport::import_with(int fd, uint64_t size, GLint dedicated, uint32_t &name)
{
    AV_SCOPE("GlHostImport::import_with");
    OwnedFd taken;
    if (!dma_bufs_ || current() == nullptr || !taken.hold_copy(fd)) return false;
    GLuint made = 0u;
    create_memory_objects_(1, &made);
    static_cast<void>(errors_.clear());
    memory_parameter_(made, dedicated_memory_object, &dedicated);
    const FileIdentity before = taken.identity();
    import_memory_fd_(made, static_cast<GLuint64>(size), handle_type_opaque_fd, taken.fd());
    if (!errors_.clear()) {
        taken.settle_failed_import(before);
        delete_memory_objects_(1, &made);
        static_cast<void>(errors_.clear());
        return false;
    }
    static_cast<void>(taken.take());
    name = made;
    return true;
}

// A memory object never imported into, kept only for its name: an image-only share needs a name that the
// GL can not hand to another memory object while the share lives.
bool GlHostImport::reserve_memory(uint32_t &name)
{
    AV_SCOPE("GlHostImport::reserve_memory");
    if (!memory_ || current() == nullptr) return false;
    static_cast<void>(errors_.clear());
    GLuint made = 0u;
    create_memory_objects_(1, &made);
    if (!errors_.clear() || made == 0u) {
        if (made != 0u) delete_memory_objects_(1, &made);
        static_cast<void>(errors_.clear());
        return false;
    }
    name = made;
    return true;
}

bool GlHostImport::import_semaphore(const SharedPayload &payload, uint32_t &name)
{
    AV_SCOPE("GlHostImport::import_semaphore");
    OwnedFd taken;
    if (!fences_ || !taken.hold_copy(opaque_of(payload)) || current() == nullptr) return false;
    GLuint made = 0u;
    gen_semaphores_(1, &made);
    static_cast<void>(errors_.clear());
    const FileIdentity before = taken.identity();
    import_semaphore_fd_(made, handle_type_opaque_fd, taken.fd());
    if (!errors_.clear()) {
        taken.settle_failed_import(before);
        delete_semaphores_(1, &made);
        static_cast<void>(errors_.clear());
        return false;
    }
    static_cast<void>(taken.take());
    name = made;
    return true;
}

void GlHostImport::delete_memory(uint32_t name)
{
    AV_SCOPE("GlHostImport::delete_memory");
    delete_memory(name, *this);
}

void GlHostImport::delete_memory(uint32_t name, GlHostImport &owner)
{
    AV_SCOPE("GlHostImport::delete_memory");
    if (owner.images_ != nullptr) owner.images_->forget(name);
    if (!memory_ || current() == nullptr) return;
    const GLuint named = name;
    delete_memory_objects_(1, &named);
    static_cast<void>(errors_.clear());
}

void GlHostImport::delete_semaphore(uint32_t name)
{
    AV_SCOPE("GlHostImport::delete_semaphore");
    if (!fences_ || current() == nullptr) return;
    const GLuint named = name;
    delete_semaphores_(1, &named);
    static_cast<void>(errors_.clear());
}

}
