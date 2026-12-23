#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "core/support/keyed_slots.hpp"
#include "device/context/device_context_table.hpp"
#include "device/context/local_context_plane.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "harness/context/local_context_plane_probe.hpp"
#include "device/memory/blob_table.hpp"
#include "device/memory/blob_window.hpp"
#include "device/renderer/doorbell_offers.hpp"
#include "device/renderer/guest_memory_table.hpp"
#include "device/renderer/image_export.hpp"
#include "device/renderer/memory_allocation.hpp"
#include "device/renderer/renderer_host_blobs.hpp"
#include "device/renderer/renderer_service.hpp"
#include "device/renderer/surface_copy.hpp"
#include "harness/executor/mock_executor_ops.hpp"
#include "harness/framework/test_registry.hpp"
#include "harness/host/mock_host.hpp"
#include "harness/host/mock_renderer_resources.hpp"
#include "harness/context/guest_ring.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/context/device_uuid.hpp"
#include "proto/context/gpu_identity.hpp"
#include "proto/context/protocol_version.hpp"
#include "proto/dma/present_region.hpp"
#include "proto/resources/host_blob_id.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/renderer/bind_context_message.hpp"
#include "proto/renderer/allocate_memory_message.hpp"
#include "proto/renderer/allocated_memory_message.hpp"
#include "proto/renderer/blob_retired_message.hpp"
#include "proto/renderer/free_memory_message.hpp"
#include "proto/renderer/context_message.hpp"
#include "proto/renderer/copy_surface_message.hpp"
#include "proto/renderer/export_image_message.hpp"
#include "proto/renderer/exported_image_message.hpp"
#include "proto/renderer/guest_blob_message.hpp"
#include "proto/renderer/hello_message.hpp"
#include "proto/renderer/interrupt_lines_message.hpp"
#include "proto/renderer/ready_message.hpp"
#include "proto/renderer/region_message.hpp"
#include "proto/renderer/renderer_extent.hpp"
#include "proto/renderer/renderer_message_header.hpp"
#include "proto/renderer/reply_message.hpp"

#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sched.h>
#include <unistd.h>

using av::MockExecutorOps;
using av::MockHost;
using av::RendererMessageHeader;
using av::RendererService;
using av::Status;
using Kind = av::RendererMessageHeader::Kind;

namespace av {

struct KeyedSlotsProbe {
    template <typename Key, typename Entry>
    static void corrupt_count(KeyedSlots<Key, Entry> &table, std::uint32_t count) { table.count_ = count; }
};

struct BlobTableProbe {
    static void corrupt(BlobTable &table) { KeyedSlotsProbe::corrupt_count(table.ids_, table.ids_.count() + 3u); }
};

struct FenceInterruptsProbe {
    static void connect_without_lock(FenceInterrupts &interrupts) { interrupts.connected_ = true; }
    static void repair(FenceInterrupts &interrupts) { interrupts.connected_ = false; }
};

struct GuestMemoryTableProbe {
    static void set_size(GuestMemoryTable &table, std::uint32_t slot, std::uint64_t size) { table.regions_[slot].size_ = size; }
};

struct DoorbellOffersProbe {
    static void set(DoorbellOffers &offers, std::uint32_t index, int descriptor) { offers.descriptors_[index] = descriptor; }
};

struct DeviceContextTableProbe {
    static void place_unstarted(DeviceContextTable &table, std::uint32_t id)
    {
        for (ObjectStorage<DeviceContext> &slot : table.slots_)
            if (!slot.constructed()) {
                static_cast<void>(slot.construct(table.host_, table.blobs_, table.owners_, table.interrupts_, table.library_,
                                                table.shares_, table.recorder_, table.ordering_, table.pulse_, id, "test"));
                return;
            }
    }
};

struct RendererServiceProbe {
    static FenceInterrupts   &interrupts(RendererService &service) { return service.interrupts_; }
    static BlobTable         &blobs(RendererService &service) { return service.blobs_; }
    static LocalContextPlane &plane(RendererService &service) { return service.plane_; }
    static RendererHostBlobs &owners(RendererService &service) { return service.owners_; }
    static void               forget_hello(RendererService &service) { service.ready_ = false; }
};

}

using av::RendererServiceProbe;

namespace {

constexpr std::uint32_t both = AV_EXECUTOR_SUB_API_VULKAN | AV_EXECUTOR_SUB_API_OPENGL;
constexpr char          library[] = "/opt/av/libav_executor.so";
constexpr std::uint8_t  uuid[av::HelloMessage::uuid_bytes] = {0x42u, 7u};
constexpr std::uint32_t region_number = 3u;
constexpr std::uint64_t region_size = 0x8000u;
constexpr std::uint32_t ring = 11u, fence = 12u, context_id = 4u, doorbell = 6u;
constexpr std::size_t   capacity = av::RendererMessageHeader::encoded_size + 4096u + 256u;

struct Published {
    bool             found;
    AvExportedImage image;
};
Published published = {};

std::uint32_t export_published(void *, std::uint32_t, std::uint64_t key, AvExportedImage *image)
{
    if (!published.found || key != 0x77u) return AV_UNKNOWN;
    *image = published.image;
    return AV_EXECUTED;
}

av::CapsetInfo capset()
{
    return av::CapsetInfo(av::ProtocolVersion(av::ProtocolVersion::current_major, av::ProtocolVersion::current_minor),
                          both, 64u, 12u, 24u, 0u,
                          av::GpuIdentity(0x1002u, 0x7550u, av::GpuIdentity::discrete_gpu, uuid, 1u, 1u, "mock gpu"));
}

int fresh_descriptor()
{
    int ends[2] = {-1, -1};
    if (::pipe2(ends, O_CLOEXEC) != 0) return -1;
    ::close(ends[1]);
    return ends[0];
}

bool is_open(int descriptor) { return ::fcntl(descriptor, F_GETFD) != -1; }

bool export_waits = false;
bool allocation_waits = false;
bool copy_waits = false;
bool copy_entered = false;
std::uint32_t (*copy_unheld)(void *, std::uint32_t, std::uint64_t, std::uint64_t, const AvCopyRegion *, std::uint32_t,
                             std::uint32_t) = nullptr;
std::uint32_t (*allocate_unheld)(void *, std::uint32_t, std::uint64_t, std::uint64_t, std::uint32_t,
                                 AvHostMemory *) = nullptr;

void hold(bool &gate) { __atomic_store_n(&gate, true, __ATOMIC_RELEASE); }
void let_go(bool &gate) { __atomic_store_n(&gate, false, __ATOMIC_RELEASE); }
void wait_at(const bool &gate)
{
    while (__atomic_load_n(&gate, __ATOMIC_ACQUIRE)) sched_yield();
}

std::uint32_t export_held(void *opaque, std::uint32_t domain, std::uint64_t key, AvExportedImage *image)
{
    wait_at(export_waits);
    return export_published(opaque, domain, key, image);
}

std::uint32_t allocate_held(void *opaque, std::uint32_t domain, std::uint64_t key, std::uint64_t size,
                            std::uint32_t request, AvHostMemory *memory)
{
    wait_at(allocation_waits);
    return allocate_unheld(opaque, domain, key, size, request, memory);
}

std::uint32_t copy_held(void *opaque, std::uint32_t domain, std::uint64_t source, std::uint64_t destination,
                        const AvCopyRegion *regions, std::uint32_t count, std::uint32_t wait_ms)
{
    __atomic_store_n(&copy_entered, true, __ATOMIC_RELEASE);
    wait_at(copy_waits);
    return copy_unheld(opaque, domain, source, destination, regions, count, wait_ms);
}

av::CopySurfaceMessage copy_request(std::uint64_t source, std::uint64_t destination)
{
    av::CopySurfaceMessage message(av::SurfacePair(source, destination));
    static_cast<void>(message.append(av::PresentRegion(1u, 2u, 3u, 4u, 5u, 6u)));
    static_cast<void>(message.append(av::PresentRegion(0u, 0u, 0u, 0u, 7u, 8u)));
    return message;
}

std::uint32_t frees_asked = 0u;
void (*free_uncounted)(void *, std::uint32_t, std::uint64_t) = nullptr;

void free_counted(void *opaque, std::uint32_t domain, std::uint64_t key)
{
    __atomic_add_fetch(&frees_asked, 1u, __ATOMIC_ACQ_REL);
    free_uncounted(opaque, domain, key);
}

std::uint32_t frees_so_far() { return __atomic_load_n(&frees_asked, __ATOMIC_ACQUIRE); }

class Rig {
public:
    Rig()
        : ops_(both), resources_(qemu_, ops_.table()), service_(host_, resources_, memory_, doorbells_), ram_{}, answer_{},
          answer_length_(0u), answer_descriptor_(-1), crossed_(-1), settles_(true)
    {
        host_.translate_guest_with(
            [](void *context, std::uint64_t address, std::uint64_t length) -> void * {
                return static_cast<av::GuestMemoryTable *>(context)->resolve(address, length);
            },
            &memory_);
        host_.forward_requests();
        qemu_.add_guest_region(region_number, ram_, region_size);
    }
    ~Rig()
    {
        service_.shut_down();
        static_cast<void>(host_.run_main_loop());
        if (crossed_ >= 0) ::close(crossed_);
        void         *base = nullptr;
        std::uint64_t size = 0u;
        int           descriptor = -1;
        if (memory_.remove(region_number, base, size, descriptor) == Status::ok) {
            resources_.unmap_region(base, size);
            resources_.close_descriptor(descriptor);
        }
    }

    MockHost                  &host() { return host_; }
    MockHost                  &qemu() { return qemu_; }
    MockExecutorOps           &ops() { return ops_; }
    av::MockRendererResources &resources() { return resources_; }
    av::GuestMemoryTable      &memory() { return memory_; }
    av::DoorbellOffers        &doorbells() { return doorbells_; }
    RendererService           &service() { return service_; }
    std::uint8_t              *ram() { return ram_; }
    const std::uint8_t        *answer() const { return answer_; }
    std::size_t                answer_length() const { return answer_length_; }
    int                        answer_descriptor() const { return answer_descriptor_; }
    int                        crossed() const { return crossed_; }

    Status send(Kind kind, std::uint64_t sequence, const std::uint8_t *body, std::uint32_t length,
                const int *descriptors = nullptr, std::uint32_t count = 0u)
    {
        std::uint8_t datagram[capacity] = {};
        static_cast<void>(RendererMessageHeader(kind, length, sequence).encode(datagram, sizeof datagram));
        if (length != 0u) std::memcpy(datagram + RendererMessageHeader::encoded_size, body, length);
        return raw(datagram, RendererMessageHeader::encoded_size + length, descriptors, count);
    }
    Status raw(const std::uint8_t *datagram, std::size_t length, const int *descriptors, std::uint32_t count,
               std::size_t room = RendererService::answer_capacity)
    {
        resources_.adopt(descriptors, count);
        if (crossed_ >= 0) ::close(crossed_);
        crossed_ = -1;
        const Status received = service_.receive(datagram, length, descriptors, count, answer_, room, answer_length_,
                                                 answer_descriptor_);
        if (!settles_) return received;
        idle();
        if (answer_length_ == 0u) collect();
        return received;
    }
    void settle_answers(bool settles) { settles_ = settles; }
    Status export_key(std::uint64_t key, std::uint64_t sequence)
    {
        std::uint8_t body[av::ExportImageMessage::encoded_size] = {};
        static_cast<void>(av::ExportImageMessage(key).encode(body, sizeof body));
        return send(Kind::export_image, sequence, body, sizeof body);
    }
    Status copy(std::uint64_t source, std::uint64_t destination, std::uint64_t sequence)
    {
        const av::CopySurfaceMessage message = copy_request(source, destination);
        std::uint8_t                 body[capacity] = {};
        static_cast<void>(message.encode(body, sizeof body));
        return send(Kind::copy_surface, sequence, body, static_cast<std::uint32_t>(message.encoded_length()));
    }
    Status copy_answer(std::uint64_t sequence)
    {
        std::uint64_t          answered = 0u;
        const av::ReplyMessage message = reply(answered);
        CHECK_EQ(answered, sequence);
        CHECK_EQ(message.sequence(), sequence);
        CHECK_EQ(answer_descriptor_, -1);
        return message.status();
    }
    av::ExportedImageMessage exported(std::uint64_t sequence)
    {
        RendererMessageHeader    header;
        av::ExportedImageMessage message;
        CHECK_STATUS(header.decode(answer_, answer_length_), Status::ok);
        CHECK(header.kind() == Kind::exported_image);
        CHECK_EQ(header.sequence(), sequence);
        CHECK_STATUS(message.decode(answer_ + RendererMessageHeader::encoded_size, header.body_length(),
                                    answer_descriptor_ >= 0 ? 1u : 0u),
                     Status::ok);
        return message;
    }
    void collect()
    {
        if (crossed_ >= 0) ::close(crossed_);
        crossed_ = -1;
        static_cast<void>(resources_.take_answer(answer_, sizeof answer_, answer_length_, answer_descriptor_, crossed_));
    }
    void idle()
    {
        for (std::uint32_t spins = 0u; spins < 50000000u && service_.outstanding() != 0u; spins++) {
            static_cast<void>(host_.run_main_loop());
            sched_yield();
        }
        static_cast<void>(host_.run_main_loop());
    }
    Status allocate(std::uint32_t context, std::uint64_t key, std::uint64_t size, std::uint64_t sequence = 5u,
                    std::size_t room = RendererService::answer_capacity)
    {
        std::uint8_t datagram[RendererMessageHeader::encoded_size + av::AllocateMemoryMessage::encoded_size] = {};
        static_cast<void>(RendererMessageHeader(Kind::allocate_memory, av::AllocateMemoryMessage::encoded_size, sequence)
                              .encode(datagram, sizeof datagram));
        static_cast<void>(av::AllocateMemoryMessage(context, 0x101u, key, size)
                              .encode(datagram + RendererMessageHeader::encoded_size,
                                      av::AllocateMemoryMessage::encoded_size));
        return raw(datagram, sizeof datagram, nullptr, 0u, room);
    }
    Status free_memory(std::uint64_t key)
    {
        std::uint8_t body[av::FreeMemoryMessage::encoded_size] = {};
        static_cast<void>(av::FreeMemoryMessage(key).encode(body, sizeof body));
        return send(Kind::free_memory, 6u, body, sizeof body);
    }
    av::AllocatedMemoryMessage allocated(std::uint64_t sequence = 5u)
    {
        RendererMessageHeader      header;
        av::AllocatedMemoryMessage message;
        CHECK_STATUS(header.decode(answer_, answer_length_), Status::ok);
        CHECK(header.kind() == Kind::allocated_memory);
        CHECK_EQ(header.sequence(), sequence);
        CHECK_STATUS(message.decode(answer_ + RendererMessageHeader::encoded_size, header.body_length(),
                                    answer_descriptor_ >= 0 ? 1u : 0u),
                     Status::ok);
        return message;
    }
    Status hello(std::uint64_t sequence = 1u)
    {
        std::uint8_t capset_bytes[av::CapsetInfo::encoded_size] = {};
        static_cast<void>(capset().encode(capset_bytes, sizeof capset_bytes));
        const av::HelloMessage message(av::HelloMessage::protocol_version, 1u, av::DeviceUuid(uuid), library, sizeof library - 1u,
                                       capset_bytes, sizeof capset_bytes);
        std::uint8_t body[capacity] = {};
        static_cast<void>(message.encode(body, sizeof body));
        return send(Kind::hello, sequence, body, static_cast<std::uint32_t>(message.encoded_length()));
    }
    Status region()
    {
        std::uint32_t number = 0u;
        int           descriptor = -1;
        std::uint64_t size = 0u;
        static_cast<void>(qemu_.guest_region(0u, number, descriptor, size));
        const int crossed = ::fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
        qemu_.close_descriptor(descriptor);
        std::uint8_t body[av::RegionMessage::encoded_size] = {};
        static_cast<void>(av::RegionMessage(number, size).encode(body, sizeof body));
        return send(Kind::region, 2u, body, sizeof body, &crossed, 1u);
    }
    Status guest_blob(std::uint32_t id, std::uint64_t offset, std::uint64_t size)
    {
        const av::RendererExtent   extent(region_number, offset, size);
        const av::GuestBlobMessage message(id, size, &extent, 1u);
        std::uint8_t               body[256] = {};
        static_cast<void>(message.encode(body, sizeof body));
        return send(Kind::guest_blob, 3u, body, static_cast<std::uint32_t>(message.encoded_length()));
    }
    Status context(Kind kind, std::uint32_t id, std::uint64_t sequence)
    {
        std::uint8_t body[av::ContextMessage::encoded_size] = {};
        static_cast<void>(av::ContextMessage(id).encode(body, sizeof body));
        return send(kind, sequence, body, sizeof body);
    }
    Status bind(std::uint32_t id, std::uint32_t page, int descriptor, std::uint64_t sequence)
    {
        const av::ContextSetup setup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::vulkan, ring, 12u, fence, page, 0u);
        std::uint8_t           setup_bytes[av::ContextSetup::encoded_size] = {};
        static_cast<void>(setup.encode(setup_bytes, sizeof setup_bytes));
        const av::BindContextMessage message(id, setup_bytes, static_cast<std::uint32_t>(av::ContextSetup::encoded_size), page);
        std::uint8_t                 body[128] = {};
        static_cast<void>(message.encode(body, sizeof body));
        return send(Kind::bind_context, sequence, body, static_cast<std::uint32_t>(message.encoded_length()),
                    &descriptor, 1u);
    }
    void rings()
    {
        av::GuestRing(ram_, 12u);
        CHECK_STATUS(guest_blob(ring, 0u, 0x2000u), Status::ok);
        CHECK_STATUS(guest_blob(fence, 0x2000u, 0x1000u), Status::ok);
    }
    av::ReplyMessage reply(std::uint64_t &sequence)
    {
        RendererMessageHeader header;
        av::ReplyMessage      message;
        sequence = 0u;
        if (header.decode(answer_, answer_length_) == Status::ok && header.kind() == Kind::reply &&
            message.decode(answer_ + RendererMessageHeader::encoded_size, header.body_length(), 0u) == Status::ok)
            sequence = header.sequence();
        return message;
    }

private:
    MockHost                  qemu_;
    MockHost                  host_;
    MockExecutorOps           ops_;
    av::MockRendererResources resources_;
    av::GuestMemoryTable      memory_;
    av::DoorbellOffers        doorbells_;
    RendererService           service_;
    alignas(4096) std::uint8_t ram_[region_size];
    std::uint8_t              answer_[RendererService::answer_capacity];
    std::size_t               answer_length_;
    int                       answer_descriptor_;
    int                       crossed_;
    bool                      settles_;
};

}

TEST(renderer_service_hello, answers_ready_with_the_librarys_sub_apis)
{ Rig rig;
  CHECK_STATUS(rig.hello(9u), Status::ok);
  CHECK(rig.service().ready());
  CHECK_EQ(rig.resources().executor_loads(), 1u);
  CHECK(std::strcmp(rig.resources().executor_path(), library) == 0);
  RendererMessageHeader header;
  CHECK_STATUS(header.decode(rig.answer(), rig.answer_length()), Status::ok);
  CHECK(header.kind() == Kind::ready);
  CHECK_EQ(header.sequence(), 9u);
  av::ReadyMessage ready;
  CHECK_STATUS(ready.decode(rig.answer() + RendererMessageHeader::encoded_size, header.body_length(), 0u), Status::ok);
  CHECK_EQ(ready.version(), av::HelloMessage::protocol_version);
  CHECK_EQ(ready.executor_abi(), static_cast<std::uint32_t>(AV_EXECUTOR_ABI_VERSION));
  CHECK_EQ(ready.sub_apis(), both);
  CHECK(ready.shares_memory());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK(rig.service().invariants_hold());
  CHECK_STATUS(rig.hello(10u), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.resources().executor_loads(), 1u); }

TEST(renderer_service_hello, the_ready_says_the_domain_shares_no_memory_when_its_executor_says_so)
{ Rig rig;
  rig.ops().share_no_memory();
  CHECK_STATUS(rig.hello(9u), Status::ok);
  RendererMessageHeader header;
  CHECK_STATUS(header.decode(rig.answer(), rig.answer_length()), Status::ok);
  av::ReadyMessage ready;
  CHECK_STATUS(ready.decode(rig.answer() + RendererMessageHeader::encoded_size, header.body_length(), 0u), Status::ok);
  CHECK(!ready.shares_memory());
  CHECK_EQ(ready.sub_apis(), both);
  CHECK_EQ(rig.ops().sharing_questions(), 1u);
  CHECK_EQ(rig.ops().last_sharing_domain(), rig.ops().last_opened_domain());
  CHECK_EQ(rig.ops().domains_opened(), 1u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_hello, refuses_another_version_a_bad_capset_or_descriptors)
{ Rig rig;
  std::uint8_t capset_bytes[av::CapsetInfo::encoded_size] = {};
  CHECK_STATUS(capset().encode(capset_bytes, sizeof capset_bytes), Status::ok);
  std::uint8_t body[capacity] = {};
  const av::HelloMessage other(av::HelloMessage::protocol_version + 1u, 1u, av::DeviceUuid(uuid), library, sizeof library - 1u,
                               capset_bytes, sizeof capset_bytes);
  CHECK_STATUS(other.encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::hello, 1u, body, static_cast<std::uint32_t>(other.encoded_length())), Status::malformed);
  std::uint8_t garbage_capset[av::CapsetInfo::encoded_size] = {};
  std::memset(garbage_capset, 0xAB, sizeof garbage_capset);
  const av::HelloMessage bad_capset(av::HelloMessage::protocol_version, 1u, av::DeviceUuid(uuid), library, sizeof library - 1u,
                                    garbage_capset, sizeof garbage_capset);
  CHECK_STATUS(bad_capset.encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::hello, 1u, body, static_cast<std::uint32_t>(bad_capset.encoded_length())),
               Status::malformed);
  const av::HelloMessage good(av::HelloMessage::protocol_version, 1u, av::DeviceUuid(uuid), library, sizeof library - 1u, capset_bytes,
                              sizeof capset_bytes);
  CHECK_STATUS(good.encode(body, sizeof body), Status::ok);
  const int carried[2] = {fresh_descriptor(), fresh_descriptor()};
  CHECK_STATUS(rig.send(Kind::hello, 1u, body, static_cast<std::uint32_t>(good.encoded_length()), carried, 2u),
               Status::malformed);
  CHECK(!is_open(carried[0]));
  CHECK(!is_open(carried[1]));
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  CHECK_EQ(rig.resources().executor_loads(), 0u);
  CHECK(!rig.service().ready());
  CHECK_EQ(rig.answer_length(), 0u); }

TEST(renderer_service_hello, a_library_that_does_not_load_or_is_refused_answers_nothing)
{ { Rig rig;
    rig.resources().refuse_executor();
    CHECK_STATUS(rig.hello(), Status::not_found);
    CHECK(!rig.service().ready());
    CHECK_EQ(rig.answer_length(), 0u);
    CHECK_STATUS(rig.hello(), Status::ok);
    CHECK(rig.service().ready()); }
  { Rig rig;
    rig.ops().editable().abi_version = 0u;
    CHECK_STATUS(rig.hello(), Status::not_supported);
    CHECK(!rig.service().ready()); }
  for (std::uint32_t lock = 1u; lock <= 4u; lock++) {
      Rig rig;
      rig.host().fail_mutex_at(lock);
      CHECK_STATUS(rig.hello(), Status::no_memory);
      CHECK(!rig.service().ready());
      CHECK_EQ(rig.answer_length(), 0u);
  }
  Rig rig;
  std::uint8_t capset_bytes[av::CapsetInfo::encoded_size] = {};
  CHECK_STATUS(capset().encode(capset_bytes, sizeof capset_bytes), Status::ok);
  const av::HelloMessage message(av::HelloMessage::protocol_version, 1u, av::DeviceUuid(uuid), library, sizeof library - 1u,
                                 capset_bytes, sizeof capset_bytes);
  std::uint8_t datagram[capacity] = {};
  CHECK_STATUS(RendererMessageHeader(Kind::hello, static_cast<std::uint32_t>(message.encoded_length()), 1u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(message.encode(datagram + RendererMessageHeader::encoded_size, sizeof datagram - 16u), Status::ok);
  std::uint8_t small[RendererMessageHeader::encoded_size + av::ReadyMessage::encoded_size - 1u] = {};
  std::size_t  answered = 7u;
  int          descriptor = 7;
  CHECK_STATUS(rig.service().receive(datagram, RendererMessageHeader::encoded_size + message.encoded_length(), nullptr,
                                     0u, small, sizeof small, answered, descriptor),
               Status::too_large);
  CHECK_EQ(answered, 0u);
  CHECK_EQ(descriptor, -1);
  CHECK(!rig.service().ready()); }

TEST(renderer_service_hello, a_library_that_loads_with_no_table_is_not_supported)
{ Rig rig;
  rig.resources().load_executor_without_table();
  CHECK_STATUS(rig.hello(), Status::not_supported);
  CHECK(!rig.service().ready());
  CHECK_EQ(rig.answer_length(), 0u); }

TEST(renderer_service_receive, nothing_but_a_hello_or_interrupts_off_is_taken_first)
{ Rig rig;
  CHECK_STATUS(rig.region(), Status::invalid_state);
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  CHECK_EQ(rig.memory().count(), 0u);
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 5u), Status::invalid_state);
  CHECK_EQ(rig.answer_length(), 0u);
  const int stray = fresh_descriptor();
  CHECK_STATUS(rig.send(Kind::interrupts_off, 6u, nullptr, 0u, &stray, 1u), Status::ok);
  CHECK(!is_open(stray));
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_receive, garbage_and_kinds_qemu_never_sends_are_malformed_and_closed)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int      first = fresh_descriptor();
  const std::uint8_t garbage[20] = {0xFFu};
  CHECK_STATUS(rig.raw(garbage, sizeof garbage, &first, 1u), Status::malformed);
  CHECK(!is_open(first));
  std::size_t answered = 0u;
  int         descriptor = -1;
  std::uint8_t answer[64] = {};
  CHECK_STATUS(rig.service().receive(nullptr, 16u, nullptr, 0u, answer, sizeof answer, answered, descriptor),
               Status::malformed);
  const Kind never_sent[] = {Kind::ready, Kind::reply, Kind::exported_image};
  for (const Kind kind : never_sent) {
      const int carried = fresh_descriptor();
      CHECK_STATUS(rig.send(kind, 3u, nullptr, 0u, &carried, 1u), Status::malformed);
      CHECK(!is_open(carried));
      CHECK_EQ(rig.answer_length(), 0u);
  }
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  const int none = -1;
  CHECK_STATUS(rig.service().receive(garbage, sizeof garbage, &none, 1u, answer, sizeof answer, answered,
                                     descriptor),
               Status::malformed); }

TEST(renderer_service_receive, descriptors_on_a_kind_that_takes_none_are_closed)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t body[av::ContextMessage::encoded_size] = {};
  CHECK_STATUS(av::ContextMessage(context_id).encode(body, sizeof body), Status::ok);
  const Kind kinds[] = {Kind::create_context, Kind::destroy_context, Kind::blob_retired, Kind::guest_blob,
                        Kind::export_image, Kind::shared_released, Kind::copy_surface};
  for (const Kind kind : kinds) {
      const int carried[2] = {fresh_descriptor(), fresh_descriptor()};
      CHECK_STATUS(rig.send(kind, 4u, body, sizeof body, carried, 2u), Status::malformed);
      CHECK(!is_open(carried[0]));
      CHECK(!is_open(carried[1]));
      CHECK_EQ(rig.answer_length(), 0u);
  }
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  CHECK_EQ(av::RendererServiceProbe::plane(rig.service()).live(), 0u); }

TEST(renderer_service_region, maps_a_region_and_refuses_one_it_cannot_map_or_already_holds)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.ram()[0x123] = 0x5Au;
  CHECK_STATUS(rig.region(), Status::ok);
  CHECK_EQ(rig.memory().count(), 1u);
  CHECK_EQ(rig.resources().live_mappings(), 1u);
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  const auto *const seen = static_cast<const std::uint8_t *>(
      rig.memory().resolve(std::uint64_t{region_number} << av::GuestMemoryTable::region_shift | 0x123u, 1u));
  CHECK(seen == rig.ram() + 0x123);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_STATUS(rig.region(), Status::conflict);
  CHECK_EQ(rig.resources().live_mappings(), 1u);
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  const int stranger = fresh_descriptor();
  std::uint8_t body[av::RegionMessage::encoded_size] = {};
  CHECK_STATUS(av::RegionMessage(5u, 0x1000u).encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::region, 2u, body, sizeof body, &stranger, 1u), Status::no_memory);
  CHECK(!is_open(stranger));
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  CHECK_STATUS(rig.send(Kind::region, 2u, body, sizeof body), Status::malformed);
  const int two[2] = {fresh_descriptor(), fresh_descriptor()};
  CHECK_STATUS(rig.send(Kind::region, 2u, body, sizeof body, two, 2u), Status::malformed);
  CHECK(!is_open(two[0]));
  CHECK(!is_open(two[1]));
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  CHECK_EQ(rig.memory().count(), 1u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_guest_blob, mirrors_the_blob_over_the_bytes_its_extents_name)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.ram()[0x1000] = 0xC3u;
  CHECK_STATUS(rig.guest_blob(21u, 0x1000u, 0x2000u), Status::ok);
  av::BlobTable &blobs = RendererServiceProbe::blobs(rig.service());
  CHECK(blobs.contains(21u));
  av::BlobWindow pages;
  CHECK_STATUS(blobs.backing(21u, pages), Status::ok);
  CHECK_EQ(pages.length(), 0x2000u);
  std::uint64_t bytes = 0u;
  CHECK(pages.extent(0u, bytes) == rig.ram() + 0x1000);
  std::uint8_t first = 0u;
  CHECK_STATUS(pages.read(0u, &first, 1u), Status::ok);
  CHECK_EQ(first, 0xC3u);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_STATUS(rig.guest_blob(21u, 0x1000u, 0x1000u), Status::conflict);
  CHECK_STATUS(rig.guest_blob(22u, region_size - 0x1000u, 0x2000u), Status::not_found);
  CHECK(!blobs.contains(22u));
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_guest_blob, refuses_an_extent_longer_than_a_memory_entry_carries)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  constexpr std::uint64_t past = 0x100000000u;
  const av::RendererExtent   extent(region_number, 0u, past);
  const av::GuestBlobMessage message(23u, past, &extent, 1u);
  std::uint8_t               body[64] = {};
  CHECK_STATUS(message.encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::guest_blob, 3u, body, static_cast<std::uint32_t>(message.encoded_length())),
               Status::invalid_parameter);
  CHECK(!RendererServiceProbe::blobs(rig.service()).contains(23u));
  const av::RendererExtent   largest(region_number, 0u, past - 1u);
  const av::GuestBlobMessage fits(23u, past - 1u, &largest, 1u);
  CHECK_STATUS(fits.encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::guest_blob, 3u, body, static_cast<std::uint32_t>(fits.encoded_length())),
               Status::not_found);
  CHECK_STATUS(rig.send(Kind::guest_blob, 3u, body, 8u), Status::malformed); }

TEST(renderer_service_allocate_memory, answers_the_librarys_memory_and_keeps_its_owner)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.ops().set_memory_caching(AV_MEMORY_WRITE_COMBINED);
  const std::uint32_t key = av::HostBlobId::first + 2u;
  CHECK_STATUS(rig.allocate(context_id, key, 0x2000u, 7u), Status::ok);
  const av::AllocatedMemoryMessage answer = rig.allocated(7u);
  CHECK(answer.allocated());
  CHECK_EQ(answer.size(), 0x2000u);
  CHECK_EQ(answer.caching(), std::uint32_t{AV_MEMORY_WRITE_COMBINED});
  CHECK(rig.answer_descriptor() >= 0);
  CHECK(!is_open(rig.answer_descriptor()));
  CHECK(is_open(rig.crossed()));
  const MockExecutorOps::MemoryRequest asked = rig.ops().last_memory_request();
  CHECK_EQ(asked.key, key);
  CHECK_EQ(asked.size, 0x2000u);
  CHECK_EQ(asked.request, 0x101u);
  CHECK(RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id + 1u, key));
  CHECK_EQ(rig.resources().live_descriptors(), 0u);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_allocate_memory, memory_it_cannot_hand_over_is_answered_as_none_and_given_back)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.ops().refuse_memory_at(1u);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0x1000u), Status::ok);
  CHECK(!rig.allocated().allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().memory_frees(), 0u);
  const std::uint64_t not_blobs[] = {5u, av::HostBlobId::first - 1u,
                                     std::uint64_t{1} << 32 | av::HostBlobId::first};
  std::uint32_t frees = 0u;
  for (const std::uint64_t key : not_blobs) {
      CHECK_STATUS(rig.allocate(context_id, key, 0x1000u), Status::ok);
      CHECK(!rig.allocated().allocated());
      CHECK_EQ(rig.answer_descriptor(), -1);
      CHECK_EQ(rig.ops().memory_frees(), ++frees);
  }
  rig.ops().withhold_memory_descriptor_at(1u);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first + 1u, 0x1000u), Status::ok);
  CHECK(!rig.allocated().allocated());
  CHECK_EQ(rig.ops().memory_frees(), frees + 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK_EQ(RendererServiceProbe::owners(rig.service()).live(), 0u);
  CHECK_EQ(rig.resources().live_descriptors(), 0u); }

TEST(renderer_service_allocate_memory, a_request_that_does_not_decode_is_refused_and_asks_the_library_nothing)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.allocate(0u, av::HostBlobId::first, 0x1000u), Status::malformed);
  CHECK_STATUS(rig.allocate(context_id, 0u, 0x1000u), Status::malformed);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0u), Status::malformed);
  std::uint8_t body[av::AllocateMemoryMessage::encoded_size] = {};
  CHECK_STATUS(av::AllocateMemoryMessage(context_id, 1u, av::HostBlobId::first, 0x1000u).encode(body, sizeof body),
               Status::ok);
  const int stray = fresh_descriptor();
  CHECK_STATUS(rig.send(Kind::allocate_memory, 5u, body, sizeof body, &stray, 1u), Status::malformed);
  CHECK(!is_open(stray));
  CHECK_EQ(rig.ops().memory_allocations(), 0u);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK_EQ(rig.resources().live_descriptors(), 0u); }

TEST(renderer_service_free_memory, frees_the_key_and_forgets_its_owner)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first + 9u, 0x1000u), Status::ok);
  CHECK(RendererServiceProbe::owners(rig.service()).owns(context_id, av::HostBlobId::first + 9u));
  CHECK_STATUS(rig.free_memory(std::uint64_t{1} << 32), Status::ok);
  CHECK_EQ(rig.ops().held_memory(), 1u);
  CHECK_STATUS(rig.free_memory(av::HostBlobId::first + 9u), Status::ok);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, av::HostBlobId::first + 9u));
  std::uint8_t body[av::FreeMemoryMessage::encoded_size] = {};
  CHECK_STATUS(rig.send(Kind::free_memory, 6u, body, sizeof body), Status::malformed);
  CHECK_STATUS(rig.send(Kind::free_memory, 6u, body, 4u), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u); }

TEST(renderer_service_blob_retired, retires_a_blob_and_refuses_one_it_does_not_hold)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  CHECK_STATUS(rig.guest_blob(21u, 0u, 0x1000u), Status::ok);
  std::uint8_t body[av::BlobRetiredMessage::encoded_size] = {};
  CHECK_STATUS(av::BlobRetiredMessage(21u).encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::blob_retired, 4u, body, sizeof body), Status::ok);
  CHECK(!RendererServiceProbe::blobs(rig.service()).contains(21u));
  CHECK_STATUS(rig.send(Kind::blob_retired, 4u, body, sizeof body), Status::not_found);
  CHECK_STATUS(rig.send(Kind::blob_retired, 4u, body, 3u), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u); }

TEST(renderer_service_context, answers_create_and_destroy_with_the_planes_outcome)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 40u), Status::ok);
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 40u);
  CHECK_EQ(rig.reply(sequence).sequence(), 40u);
  CHECK_EQ(RendererServiceProbe::plane(rig.service()).live(), 1u);
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 41u), Status::ok);
  CHECK_STATUS(rig.reply(sequence).status(), Status::conflict);
  CHECK_EQ(sequence, 41u);
  CHECK_STATUS(rig.context(Kind::destroy_context, context_id, 42u), Status::ok);
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(RendererServiceProbe::plane(rig.service()).live(), 0u);
  CHECK(rig.host().wait_for_main_loop_work(1u, 5000u));
  CHECK_EQ(rig.host().run_main_loop(), 1u);
  CHECK_STATUS(rig.context(Kind::destroy_context, context_id, 43u), Status::ok);
  CHECK_STATUS(rig.reply(sequence).status(), Status::not_found);
  CHECK_EQ(sequence, 43u);
  std::uint8_t zero[av::ContextMessage::encoded_size] = {};
  CHECK_STATUS(rig.send(Kind::create_context, 44u, zero, sizeof zero), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_context, an_answer_that_does_not_fit_is_too_large)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t datagram[RendererMessageHeader::encoded_size + av::ContextMessage::encoded_size] = {};
  CHECK_STATUS(RendererMessageHeader(Kind::create_context, av::ContextMessage::encoded_size, 5u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(av::ContextMessage(context_id).encode(datagram + RendererMessageHeader::encoded_size, av::ContextMessage::encoded_size), Status::ok);
  std::size_t  answered = 0u;
  int          descriptor = -1;
  std::uint8_t small[RendererMessageHeader::encoded_size] = {};
  CHECK_STATUS(rig.service().receive(datagram, sizeof datagram, nullptr, 0u, small, sizeof small, answered, descriptor),
               Status::too_large);
  CHECK_EQ(answered, 0u);
  CHECK_STATUS(rig.service().receive(datagram, sizeof datagram, nullptr, 0u, nullptr, 64u, answered, descriptor),
               Status::too_large);
  CHECK_EQ(RendererServiceProbe::plane(rig.service()).live(), 1u); }

TEST(renderer_service_bind, binds_the_context_to_its_doorbell_and_leaves_no_offer)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  const int bell = fresh_descriptor();
  CHECK_STATUS(rig.bind(context_id, doorbell, bell, 7u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 7u);
  CHECK(RendererServiceProbe::plane(rig.service()).holds_doorbell(doorbell));
  CHECK_EQ(rig.host().live_doorbells(), 1u);
  int left = -1;
  CHECK_STATUS(rig.doorbells().take(doorbell, left), Status::not_found);
  CHECK(!is_open(bell));
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_bind, a_refused_bind_leaves_no_doorbell_offered)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  const int bell = fresh_descriptor();
  CHECK_STATUS(rig.bind(99u, doorbell, bell, 8u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::invalid_parameter);
  CHECK_EQ(sequence, 8u);
  int left = -1;
  CHECK_STATUS(rig.doorbells().take(doorbell, left), Status::not_found);
  CHECK(!is_open(bell));
  CHECK_EQ(rig.host().live_doorbells(), 0u);
  CHECK_EQ(rig.resources().live_descriptors(), 1u); }

TEST(renderer_service_bind, a_doorbell_that_conflicts_is_refused_and_closed)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  const int standing = fresh_descriptor();
  rig.resources().adopt(&standing, 1u);
  CHECK_STATUS(rig.doorbells().offer(doorbell, standing), Status::ok);
  const int bell = fresh_descriptor();
  CHECK_STATUS(rig.bind(context_id, doorbell, bell, 9u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::conflict);
  CHECK(!is_open(bell));
  CHECK(is_open(standing));
  CHECK(!RendererServiceProbe::plane(rig.service()).holds_doorbell(doorbell));
  CHECK_EQ(rig.host().live_doorbells(), 0u);
  rig.service().shut_down();
  CHECK(!is_open(standing));
  CHECK_EQ(rig.resources().live_descriptors(), 1u); }

TEST(renderer_service_bind, a_bind_without_a_doorbell_offers_none)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  const av::ContextSetup setup(av::ProtocolVersion(av::ProtocolVersion::current_major, 0u), av::SubApi::vulkan, ring, 12u, fence, doorbell, 0u);
  std::uint8_t           setup_bytes[av::ContextSetup::encoded_size] = {};
  CHECK_STATUS(setup.encode(setup_bytes, sizeof setup_bytes), Status::ok);
  const av::BindContextMessage message(context_id, setup_bytes, static_cast<std::uint32_t>(av::ContextSetup::encoded_size));
  std::uint8_t                 body[128] = {};
  CHECK_STATUS(message.encode(body, sizeof body), Status::ok);
  CHECK_STATUS(rig.send(Kind::bind_context, 4u, body, static_cast<std::uint32_t>(message.encoded_length())), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 4u);
  int left = -1;
  CHECK_STATUS(rig.doorbells().take(doorbell, left), Status::not_found);
  CHECK_EQ(rig.resources().live_descriptors(), 1u); }

TEST(renderer_service_bind, a_bind_that_does_not_decode_is_malformed_and_closed)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t garbage_setup[av::ContextSetup::encoded_size] = {};
  std::memset(garbage_setup, 0x11, sizeof garbage_setup);
  const av::BindContextMessage message(context_id, garbage_setup, sizeof garbage_setup, doorbell);
  std::uint8_t                 body[128] = {};
  CHECK_STATUS(message.encode(body, sizeof body), Status::ok);
  const int bell = fresh_descriptor();
  CHECK_STATUS(rig.send(Kind::bind_context, 3u, body, static_cast<std::uint32_t>(message.encoded_length()), &bell, 1u),
               Status::malformed);
  CHECK(!is_open(bell));
  CHECK_STATUS(rig.send(Kind::bind_context, 3u, body, static_cast<std::uint32_t>(message.encoded_length())),
               Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.resources().live_descriptors(), 0u); }

TEST(renderer_service_interrupt_lines, takes_a_notifier_per_present_line_and_interrupts_off_drops_them)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t body[av::InterruptLinesMessage::encoded_size] = {};
  CHECK_STATUS(av::InterruptLinesMessage(3u, 0b101u).encode(body, sizeof body), Status::ok);
  const int lines[2] = {fresh_descriptor(), fresh_descriptor()};
  CHECK_STATUS(rig.send(Kind::interrupt_lines, 2u, body, sizeof body, lines, 2u), Status::ok);
  CHECK_EQ(rig.resources().interrupt_lines(), 2u);
  CHECK(rig.host().fence_interrupts_connected());
  CHECK(is_open(lines[0]));
  CHECK(is_open(lines[1]));
  CHECK_EQ(rig.answer_length(), 0u);
  const int one = fresh_descriptor();
  CHECK_STATUS(rig.send(Kind::interrupt_lines, 2u, body, sizeof body, &one, 1u), Status::malformed);
  CHECK(!is_open(one));
  CHECK_EQ(rig.resources().interrupt_lines(), 2u);
  CHECK_STATUS(rig.send(Kind::interrupts_off, 3u, nullptr, 0u), Status::ok);
  CHECK_EQ(rig.resources().interrupt_lines(), 0u);
  CHECK(!rig.host().fence_interrupts_connected());
  CHECK(!is_open(lines[0]));
  CHECK_EQ(rig.resources().live_descriptors(), 0u); }

TEST(renderer_service_export_image, sends_a_slots_dma_buf_only_when_the_image_changed)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 1u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  std::uint8_t body[av::ExportImageMessage::encoded_size] = {};
  CHECK_STATUS(av::ExportImageMessage(0x77u).encode(body, sizeof body), Status::ok);
  const auto exported = [&rig](av::ExportedImageMessage &message, std::uint64_t &sequence) {
      RendererMessageHeader header;
      sequence = 0u;
      if (header.decode(rig.answer(), rig.answer_length()) != Status::ok || header.kind() != Kind::exported_image)
          return false;
      sequence = header.sequence();
      return message.decode(rig.answer() + RendererMessageHeader::encoded_size, header.body_length(),
                            rig.answer_descriptor() >= 0 ? 1u : 0u) == Status::ok;
  };
  av::ExportedImageMessage message;
  std::uint64_t            sequence = 0u;
  CHECK_STATUS(rig.send(Kind::export_image, 60u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK_EQ(sequence, 60u);
  CHECK(message.found());
  CHECK(message.fresh());
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  CHECK_EQ(message.slot(), 1u);
  CHECK_EQ(message.width(), 64u);
  CHECK_EQ(message.height(), 32u);
  CHECK_EQ(message.stride(), 256u);
  CHECK_EQ(message.fourcc(), 0x34325258u);
  CHECK_EQ(message.modifier(), 7u);
  CHECK_STATUS(rig.send(Kind::export_image, 61u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(message.found());
  CHECK(!message.fresh());
  CHECK_EQ(rig.answer_descriptor(), -1);
  published.image.height = 48u;
  CHECK_STATUS(rig.send(Kind::export_image, 62u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(message.fresh());
  CHECK_EQ(message.height(), 48u);
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  const auto changed = [&](void (*change)(AvExportedImage &)) {
      change(published.image);
      std::uint64_t at = 0u;
      av::ExportedImageMessage again;
      return rig.send(Kind::export_image, 70u, body, sizeof body) == Status::ok && exported(again, at) &&
             again.fresh() && rig.answer_descriptor() == image_fd;
  };
  CHECK(changed([](AvExportedImage &image) { image.width = 65u; }));
  CHECK(changed([](AvExportedImage &image) { image.stride = 512u; }));
  CHECK(changed([](AvExportedImage &image) { image.offset = 32u; }));
  CHECK(changed([](AvExportedImage &image) { image.fourcc = 0x34324241u; }));
  CHECK(changed([](AvExportedImage &image) { image.modifier = 9u; }));
  CHECK_STATUS(rig.send(Kind::export_image, 71u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(!message.fresh());
  published.image.fd = -1;
  CHECK_STATUS(rig.send(Kind::export_image, 72u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(!message.found());
  published.image.fd = image_fd;
  published.image.slot = av::ExportedImageMessage::slots;
  CHECK_STATUS(rig.send(Kind::export_image, 63u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(!message.found());
  CHECK_EQ(rig.answer_descriptor(), -1);
  published.found = false;
  CHECK_STATUS(rig.send(Kind::export_image, 64u, body, sizeof body), Status::ok);
  CHECK(exported(message, sequence));
  CHECK(!message.found());
  CHECK_STATUS(rig.send(Kind::export_image, 65u, body, 7u), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK(is_open(image_fd));
  ::close(image_fd); }

TEST(renderer_service_export_image, sends_a_new_image_that_took_the_last_ones_descriptor_number)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 0u, 1920u, 1080u, 7680u, 0u, 0x34325258u, 0u, 0u}};
  std::uint8_t body[av::ExportImageMessage::encoded_size] = {};
  CHECK_STATUS(av::ExportImageMessage(0x77u).encode(body, sizeof body), Status::ok);
  const auto fresh_with = [&rig, &body](std::uint64_t sequence, int descriptor) {
      RendererMessageHeader    header;
      av::ExportedImageMessage message;
      return rig.send(Kind::export_image, sequence, body, sizeof body) == Status::ok &&
             header.decode(rig.answer(), rig.answer_length()) == Status::ok &&
             message.decode(rig.answer() + RendererMessageHeader::encoded_size, header.body_length(),
                            rig.answer_descriptor() >= 0 ? 1u : 0u) == Status::ok &&
             message.found() && message.fresh() == (descriptor >= 0) && rig.answer_descriptor() == descriptor;
  };
  CHECK(fresh_with(80u, image_fd));
  CHECK(fresh_with(81u, -1));
  const int replacement = fresh_descriptor();
  CHECK(::dup2(replacement, image_fd) == image_fd);
  ::close(replacement);
  CHECK(fresh_with(82u, image_fd));
  CHECK(fresh_with(83u, -1));
  ::close(image_fd); }

TEST(renderer_service_export_image, answers_not_found_for_an_image_whose_descriptor_is_closed)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 0u, 1920u, 1080u, 7680u, 0u, 0x34325258u, 0u, 0u}};
  CHECK_STATUS(rig.export_key(0x77u, 90u), Status::ok);
  CHECK(rig.exported(90u).found());
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  const int closed = ::fcntl(image_fd, F_DUPFD_CLOEXEC, 900);
  CHECK(closed >= 900);
  ::close(closed);
  published.image.fd = closed;
  CHECK_STATUS(rig.export_key(0x77u, 91u), Status::ok);
  CHECK(!rig.exported(91u).found());
  CHECK_EQ(rig.answer_descriptor(), -1);
  ::close(image_fd); }

TEST(renderer_service_shut_down, leaves_no_context_blob_line_or_offer)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0x1000u), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  CHECK_STATUS(rig.bind(context_id, doorbell, fresh_descriptor(), 2u), Status::ok);
  std::uint8_t body[av::InterruptLinesMessage::encoded_size] = {};
  CHECK_STATUS(av::InterruptLinesMessage(1u, 1u).encode(body, sizeof body), Status::ok);
  const int line = fresh_descriptor();
  CHECK_STATUS(rig.send(Kind::interrupt_lines, 3u, body, sizeof body, &line, 1u), Status::ok);
  const int offered = fresh_descriptor();
  rig.resources().adopt(&offered, 1u);
  CHECK_STATUS(rig.doorbells().offer(9u, offered), Status::ok);
  rig.service().shut_down();
  CHECK_EQ(RendererServiceProbe::plane(rig.service()).live(), 0u);
  CHECK_EQ(RendererServiceProbe::blobs(rig.service()).live(), 0u);
  CHECK_EQ(RendererServiceProbe::owners(rig.service()).live(), 0u);
  CHECK_EQ(rig.resources().interrupt_lines(), 0u);
  CHECK(!rig.host().fence_interrupts_connected());
  CHECK(!is_open(offered));
  CHECK(!is_open(line));
  CHECK_EQ(rig.host().live_doorbells(), 0u);
  CHECK_EQ(rig.host().live_threads(), 0u);
  CHECK_EQ(rig.resources().live_descriptors(), 1u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_invariants, a_context_without_a_hello_breaks_them)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  CHECK(rig.service().invariants_hold());
  RendererServiceProbe::forget_hello(rig.service());
  CHECK(!rig.service().invariants_hold());
  CHECK_STATUS(rig.context(Kind::destroy_context, context_id, 2u), Status::invalid_state);
  rig.service().shut_down();
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_allocate_memory, is_answered_later_whatever_room_the_receive_had_and_an_unknown_caching_is_none)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t datagram[RendererMessageHeader::encoded_size + av::AllocateMemoryMessage::encoded_size] = {};
  CHECK_STATUS(RendererMessageHeader(Kind::allocate_memory, av::AllocateMemoryMessage::encoded_size, 5u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(av::AllocateMemoryMessage(context_id, 0x101u, av::HostBlobId::first, 0x1000u)
                   .encode(datagram + RendererMessageHeader::encoded_size, av::AllocateMemoryMessage::encoded_size),
               Status::ok);
  std::size_t answered = 9u;
  int         descriptor = 5;
  CHECK_STATUS(rig.service().receive(datagram, sizeof datagram, nullptr, 0u, nullptr, 64u, answered, descriptor),
               Status::ok);
  CHECK_EQ(answered, 0u);
  CHECK_EQ(descriptor, -1);
  rig.idle();
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  rig.ops().set_memory_caching(99u);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first + 1u, 0x1000u, 6u), Status::ok);
  CHECK(!rig.allocated(6u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, av::HostBlobId::first + 1u));
  CHECK_EQ(rig.service().outstanding(), 0u); }

TEST(renderer_service_export_image, is_answered_later_whatever_room_the_receive_had_and_an_image_it_cannot_describe_is_none)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 1u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  std::uint8_t datagram[RendererMessageHeader::encoded_size + av::ExportImageMessage::encoded_size] = {};
  CHECK_STATUS(RendererMessageHeader(Kind::export_image, av::ExportImageMessage::encoded_size, 60u)
                   .encode(datagram, sizeof datagram),
               Status::ok);
  CHECK_STATUS(av::ExportImageMessage(0x77u).encode(datagram + RendererMessageHeader::encoded_size,
                                                    av::ExportImageMessage::encoded_size),
               Status::ok);
  std::size_t answered = 9u;
  int         descriptor = 5;
  CHECK_STATUS(rig.service().receive(datagram, sizeof datagram, nullptr, 0u, nullptr, 64u, answered, descriptor),
               Status::ok);
  CHECK_EQ(answered, 0u);
  CHECK_EQ(descriptor, -1);
  rig.idle();
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  published.image.width = 0u;
  published.image.slot = 0u;
  CHECK_STATUS(rig.raw(datagram, sizeof datagram, nullptr, 0u), Status::ok);
  RendererMessageHeader    header;
  av::ExportedImageMessage message;
  CHECK_STATUS(header.decode(rig.answer(), rig.answer_length()), Status::ok);
  CHECK(header.kind() == Kind::exported_image);
  CHECK_EQ(header.sequence(), 60u);
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_STATUS(message.decode(rig.answer() + RendererMessageHeader::encoded_size, header.body_length(), 0u), Status::ok);
  CHECK(!message.found());
  published.image.width = 64u;
  CHECK_STATUS(rig.raw(datagram, sizeof datagram, nullptr, 0u), Status::ok);
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  CHECK(is_open(image_fd));
  ::close(image_fd); }

TEST(renderer_service_bind, a_host_that_took_the_doorbell_itself_leaves_nothing_for_the_service_to_take)
{ Rig rig;
  rig.host().take_doorbells_from(rig.doorbells(),
                                 [](void *resources, int descriptor) {
                                     static_cast<av::MockRendererResources *>(resources)->close_descriptor(descriptor);
                                 },
                                 &rig.resources());
  CHECK_STATUS(rig.hello(), Status::ok);
  CHECK_STATUS(rig.region(), Status::ok);
  rig.rings();
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 1u), Status::ok);
  const int bell = fresh_descriptor();
  CHECK_STATUS(rig.bind(context_id, doorbell, bell, 7u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 7u);
  CHECK(RendererServiceProbe::plane(rig.service()).holds_doorbell(doorbell));
  int left = -1;
  CHECK_STATUS(rig.doorbells().take(doorbell, left), Status::not_found);
  CHECK(!is_open(bell));
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_receive, a_datagram_that_is_missing_closes_no_descriptors_it_was_not_given)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::size_t answered = 0u;
  int         descriptor = -1;
  std::uint8_t room[64] = {};
  CHECK_STATUS(rig.service().receive(nullptr, 0u, nullptr, 2u, room, sizeof room, answered, descriptor),
               Status::malformed); }

TEST(renderer_service_invariants, each_part_the_service_holds_can_break_them)
{ { Rig plane;
    CHECK_STATUS(plane.hello(), Status::ok);
    av::DeviceContextTableProbe::place_unstarted(av::LocalContextPlaneProbe::table(RendererServiceProbe::plane(plane.service())), 9u);
    CHECK(!plane.service().invariants_hold()); }
  { Rig blobs;
    CHECK_STATUS(blobs.hello(), Status::ok);
    av::BlobTableProbe::corrupt(RendererServiceProbe::blobs(blobs.service()));
    CHECK(!blobs.service().invariants_hold()); }
  { Rig interrupts;
    av::FenceInterruptsProbe::connect_without_lock(RendererServiceProbe::interrupts(interrupts.service()));
    CHECK(!interrupts.service().invariants_hold());
    av::FenceInterruptsProbe::repair(RendererServiceProbe::interrupts(interrupts.service())); }
  { Rig memory;
    CHECK_STATUS(memory.hello(), Status::ok);
    CHECK_STATUS(memory.region(), Status::ok);
    CHECK(memory.service().invariants_hold());
    av::GuestMemoryTableProbe::set_size(memory.memory(), 0u, 0u);
    CHECK(!memory.service().invariants_hold());
    av::GuestMemoryTableProbe::set_size(memory.memory(), 0u, region_size); }
  { Rig doorbells;
    CHECK_STATUS(doorbells.hello(), Status::ok);
    av::DoorbellOffersProbe::set(doorbells.doorbells(), 0u, -2);
    CHECK(!doorbells.service().invariants_hold());
    av::DoorbellOffersProbe::set(doorbells.doorbells(), 0u, -1); } }

TEST(renderer_service_export_image, waits_off_the_control_thread_which_answers_other_requests_meanwhile)
{ Rig rig;
  rig.ops().editable().export_image = &export_held;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 0u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  hold(export_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.export_key(0x77u, 60u), Status::ok);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.service().outstanding(), 1u);
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 61u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 61u);
  CHECK_EQ(rig.resources().answers(), 0u);
  let_go(export_waits);
  rig.idle();
  CHECK_EQ(rig.service().outstanding(), 0u);
  rig.collect();
  const av::ExportedImageMessage message = rig.exported(60u);
  CHECK(message.found());
  CHECK(message.fresh());
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  CHECK_EQ(rig.resources().answers(), 0u);
  ::close(image_fd); }

TEST(renderer_service_free_memory, a_free_while_the_key_is_being_allocated_follows_it_and_the_memory_is_answered_as_none)
{ Rig rig;
  allocate_unheld = rig.ops().editable().allocate_memory;
  rig.ops().editable().allocate_memory = &allocate_held;
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 4u;
  hold(allocation_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.allocate(context_id, key, 0x1000u, 5u), Status::ok);
  CHECK_STATUS(rig.free_memory(key + 1u), Status::ok);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(rig.service().outstanding(), 3u);
  let_go(allocation_waits);
  rig.settle_answers(true);
  rig.idle();
  rig.collect();
  CHECK(!rig.allocated(5u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().memory_allocations(), 1u);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK_EQ(RendererServiceProbe::owners(rig.service()).live(), 0u);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_shut_down, answers_every_errand_still_out_and_after_it_answers_at_once)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 1u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  rig.settle_answers(false);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0x1000u, 5u), Status::ok);
  CHECK_STATUS(rig.export_key(0x77u, 6u), Status::ok);
  rig.service().shut_down();
  CHECK_EQ(rig.service().outstanding(), 0u);
  CHECK_EQ(rig.host().live_threads(), 0u);
  CHECK_EQ(rig.resources().answers(), 2u);
  rig.collect();
  CHECK(rig.exported(6u).found());
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  rig.collect();
  CHECK(rig.allocated(5u).allocated());
  const std::uint32_t allocations = rig.ops().memory_allocations();
  CHECK_STATUS(rig.export_key(0x77u, 7u), Status::ok);
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  CHECK(!rig.exported(7u).found());
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first + 1u, 0x1000u, 8u), Status::ok);
  rig.collect();
  CHECK(!rig.allocated(8u).allocated());
  CHECK_EQ(rig.ops().memory_allocations(), allocations);
  CHECK_STATUS(rig.free_memory(av::HostBlobId::first), Status::ok);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  ::close(image_fd); }

TEST(renderer_service_receive, an_answer_that_cannot_be_sent_is_logged_and_one_with_no_room_to_wait_is_served)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  published = Published{false, AvExportedImage{}};
  rig.resources().refuse_answers();
  const std::uint32_t logged = rig.host().logged();
  CHECK_STATUS(rig.export_key(0x77u, 6u), Status::ok);
  CHECK_EQ(rig.host().logged(), logged + 1u);
  CHECK(std::strstr(rig.host().last_log(), "could not be sent") != nullptr);
  CHECK_EQ(rig.resources().answers(), 0u);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.export_key(0x77u, 7u), Status::ok);
  CHECK_EQ(rig.host().logged(), logged + 2u);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0x1000u, 8u), Status::ok);
  CHECK_EQ(rig.host().logged(), logged + 3u);
  CHECK(std::strstr(rig.host().last_log(), "could not be sent") != nullptr);
  CHECK_EQ(rig.ops().memory_allocations(), 0u);
  CHECK_EQ(rig.service().outstanding(), 0u); }

TEST(renderer_service_hello, a_service_thread_that_cannot_start_is_out_of_memory)
{ for (std::uint32_t nth = 1u; nth <= 3u; nth++) {
      Rig rig;
      rig.host().fail_thread_start_at(nth);
      CHECK_STATUS(rig.hello(), Status::no_memory);
      CHECK(!rig.service().ready());
      CHECK_EQ(rig.host().live_threads(), nth - 1u);
      rig.service().shut_down();
      CHECK_EQ(rig.host().live_threads(), 0u);
  } }

TEST(image_export, run_where_it_stands_answers_its_sequence_with_the_image_the_library_exported)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 1u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  av::ImageExport errand(rig.service(), RendererServiceProbe::plane(rig.service()), uuid, 41u, 0x77u);
  CHECK_EQ(errand.sequence(), 41u);
  CHECK(!errand.found());
  CHECK_EQ(errand.image().fd, -1);
  errand.run_here();
  CHECK(errand.found());
  CHECK_EQ(errand.image().fd, image_fd);
  CHECK_EQ(errand.image().width, 64u);
  rig.collect();
  const av::ExportedImageMessage message = rig.exported(41u);
  CHECK(message.fresh());
  CHECK_EQ(message.slot(), 1u);
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  ::close(image_fd); }

TEST(memory_allocation, a_forsaken_allocation_answers_none_and_leaves_the_memory_to_the_free_behind_it)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 6u;
  av::MemoryAllocation errand(rig.service(), RendererServiceProbe::plane(rig.service()), 42u,
                              av::AllocateMemoryMessage(context_id, 0x101u, key, 0x1000u));
  CHECK_EQ(errand.sequence(), 42u);
  CHECK_EQ(errand.request().key(), key);
  CHECK_STATUS(errand.status(), Status::invalid_state);
  CHECK_EQ(errand.memory().fd, -1);
  CHECK(!errand.forsaken());
  CHECK(errand.frees_itself());
  errand.forsake();
  CHECK(errand.forsaken());
  CHECK(!errand.frees_itself());
  errand.run_here();
  CHECK_STATUS(errand.status(), Status::ok);
  CHECK_EQ(errand.memory().size, 0x1000u);
  rig.collect();
  CHECK(!rig.allocated(42u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().held_memory(), 1u);
  CHECK_EQ(rig.ops().memory_frees(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(rig.ops().held_memory(), 0u); }

TEST(memory_allocation, a_disowned_allocation_answers_none_and_frees_its_own_memory)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 7u;
  av::MemoryAllocation errand(rig.service(), RendererServiceProbe::plane(rig.service()), 43u,
                              av::AllocateMemoryMessage(context_id, 0x101u, key, 0x1000u));
  errand.disown();
  CHECK(errand.forsaken());
  CHECK(errand.frees_itself());
  errand.run_here();
  CHECK_STATUS(errand.status(), Status::ok);
  rig.collect();
  CHECK(!rig.allocated(43u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key)); }

TEST(renderer_service_allocate_memory, is_answered_while_an_export_asked_before_it_still_waits)
{ Rig rig;
  rig.ops().editable().export_image = &export_held;
  CHECK_STATUS(rig.hello(), Status::ok);
  const int image_fd = fresh_descriptor();
  published = Published{true, AvExportedImage{image_fd, 0u, 64u, 32u, 256u, 0u, 0x34325258u, 0u, 7u}};
  hold(export_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.export_key(0x77u, 60u), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 8u;
  CHECK_STATUS(rig.allocate(context_id, key, 0x1000u, 61u), Status::ok);
  for (std::uint32_t spins = 0u; spins < 50000000u && rig.service().outstanding() != 1u; spins++) {
      static_cast<void>(rig.host().run_main_loop());
      sched_yield();
  }
  CHECK_EQ(rig.service().outstanding(), 1u);
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  CHECK(rig.allocated(61u).allocated());
  CHECK(RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  let_go(export_waits);
  rig.idle();
  rig.collect();
  CHECK(rig.exported(60u).found());
  CHECK_EQ(rig.answer_descriptor(), image_fd);
  CHECK_EQ(rig.service().outstanding(), 0u);
  ::close(image_fd); }

TEST(renderer_service_free_memory, a_free_that_cannot_follow_the_key_leaves_it_to_the_allocation_and_frees_now_only_with_none_out)
{ Rig rig;
  allocate_unheld = rig.ops().editable().allocate_memory;
  rig.ops().editable().allocate_memory = &allocate_held;
  free_uncounted = rig.ops().editable().free_memory;
  rig.ops().editable().free_memory = &free_counted;
  __atomic_store_n(&frees_asked, 0u, __ATOMIC_RELEASE);
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 9u;
  hold(allocation_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.allocate(context_id, key, 0x1000u, 5u), Status::ok);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.free_memory(key + 1u), Status::ok);
  CHECK_EQ(frees_so_far(), 1u);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(frees_so_far(), 1u);
  CHECK_EQ(rig.service().outstanding(), 1u);
  let_go(allocation_waits);
  rig.settle_answers(true);
  rig.idle();
  rig.collect();
  CHECK(!rig.allocated(5u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(frees_so_far(), 2u);
  CHECK_EQ(rig.ops().memory_allocations(), 1u);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK_STATUS(rig.allocate(context_id, key, 0x1000u, 7u), Status::ok);
  CHECK(rig.allocated(7u).allocated());
  CHECK_EQ(rig.ops().held_memory(), 1u);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(frees_so_far(), 3u);
  CHECK_EQ(rig.ops().memory_frees(), 2u);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(!RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_free_memory, between_two_allocations_of_one_key_forsakes_the_first_and_leaves_the_second_kept)
{ Rig rig;
  allocate_unheld = rig.ops().editable().allocate_memory;
  rig.ops().editable().allocate_memory = &allocate_held;
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t key = av::HostBlobId::first + 10u;
  hold(allocation_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.allocate(context_id, key, 0x1000u, 5u), Status::ok);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_STATUS(rig.allocate(context_id, key, 0x2000u, 7u), Status::ok);
  CHECK_EQ(rig.service().outstanding(), 3u);
  let_go(allocation_waits);
  rig.idle();
  CHECK_EQ(rig.resources().answers(), 2u);
  rig.collect();
  CHECK(!rig.allocated(5u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  rig.collect();
  const av::AllocatedMemoryMessage second = rig.allocated(7u);
  CHECK(second.allocated());
  CHECK_EQ(second.size(), 0x2000u);
  CHECK(rig.answer_descriptor() >= 0);
  CHECK_EQ(rig.ops().memory_allocations(), 2u);
  CHECK_EQ(rig.ops().memory_frees(), 1u);
  CHECK_EQ(rig.ops().held_memory(), 1u);
  CHECK(RendererServiceProbe::owners(rig.service()).owns(context_id, key));
  rig.settle_answers(true);
  CHECK_STATUS(rig.free_memory(key), Status::ok);
  CHECK_EQ(rig.ops().held_memory(), 0u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_receive, an_errand_with_no_room_to_wait_is_answered_as_none_at_once_and_served)
{ Rig rig;
  rig.ops().editable().export_image = &export_published;
  CHECK_STATUS(rig.hello(), Status::ok);
  const std::uint32_t logged = rig.host().logged();
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.export_key(0x77u, 7u), Status::ok);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK(!rig.exported(7u).found());
  CHECK_EQ(rig.answer_descriptor(), -1);
  rig.host().fail_allocation_at(1u);
  CHECK_STATUS(rig.allocate(context_id, av::HostBlobId::first, 0x1000u, 8u), Status::ok);
  CHECK_EQ(rig.host().logged(), logged);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK(!rig.allocated(8u).allocated());
  CHECK_EQ(rig.answer_descriptor(), -1);
  CHECK_EQ(rig.ops().memory_allocations(), 0u);
  CHECK_EQ(rig.service().outstanding(), 0u); }

TEST(renderer_service_copy_surface, copies_every_region_in_the_library_and_answers_whether_it_did)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.ops().serve_copy(0x55u, 0x66u, true);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 70u), Status::ok);
  CHECK_STATUS(rig.copy_answer(70u), Status::ok);
  CHECK_EQ(rig.ops().copies_taken(), 1u);
  CHECK_EQ(rig.ops().copy_regions_taken(), 2u);
  CHECK_EQ(rig.ops().copy_wait(), av::PresentFrames::copy_wait_ms);
  CHECK_STATUS(rig.copy(0x55u, 0x67u, 71u), Status::ok);
  CHECK_STATUS(rig.copy_answer(71u), Status::not_found);
  CHECK_EQ(rig.ops().copies_taken(), 2u);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK(rig.service().invariants_hold()); }

TEST(renderer_service_copy_surface, a_request_that_does_not_decode_is_refused_and_copies_nothing)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  std::uint8_t body[av::CopySurfaceMessage::fixed_size] = {};
  CHECK_STATUS(rig.send(Kind::copy_surface, 70u, body, sizeof body), Status::malformed);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.ops().copies_taken(), 0u);
  CHECK_EQ(rig.service().outstanding(), 0u); }

TEST(renderer_service_copy_surface, waits_off_the_control_thread_and_one_past_the_most_is_refused_at_once)
{ Rig rig;
  copy_unheld = rig.ops().editable().copy_surface;
  rig.ops().editable().copy_surface = &copy_held;
  rig.ops().serve_copy(0x55u, 0x66u, true);
  CHECK_STATUS(rig.hello(), Status::ok);
  hold(copy_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 70u), Status::ok);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 71u), Status::ok);
  CHECK_EQ(rig.answer_length(), 0u);
  CHECK_EQ(rig.resources().answers(), 0u);
  CHECK_EQ(rig.service().outstanding(), RendererService::max_copies);
  CHECK_STATUS(rig.context(Kind::create_context, context_id, 72u), Status::ok);
  std::uint64_t sequence = 0u;
  CHECK_STATUS(rig.reply(sequence).status(), Status::ok);
  CHECK_EQ(sequence, 72u);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 73u), Status::ok);
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(73u), Status::no_space);
  CHECK(std::strstr(rig.host().last_log(), "surface copy 73 is not made") != nullptr);
  const std::uint32_t logged = rig.host().logged();
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 75u), Status::ok);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(75u), Status::no_space);
  CHECK_EQ(rig.host().logged(), logged);
  let_go(copy_waits);
  rig.idle();
  CHECK_EQ(rig.service().outstanding(), 0u);
  CHECK_EQ(rig.resources().answers(), 2u);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(70u), Status::ok);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(71u), Status::ok);
  CHECK_EQ(rig.ops().copies_taken(), 2u);
  rig.settle_answers(true);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 74u), Status::ok);
  CHECK_STATUS(rig.copy_answer(74u), Status::ok); }

TEST(renderer_service_copy_surface, one_that_waited_for_the_thread_past_its_limit_is_not_made)
{ Rig rig;
  copy_unheld = rig.ops().editable().copy_surface;
  rig.ops().editable().copy_surface = &copy_held;
  rig.ops().serve_copy(0x55u, 0x66u, true);
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.host().set_clock(1000u);
  let_go(copy_entered);
  hold(copy_waits);
  rig.settle_answers(false);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 70u), Status::ok);
  while (!__atomic_load_n(&copy_entered, __ATOMIC_ACQUIRE)) sched_yield();
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 71u), Status::ok);
  rig.host().set_clock(1000u + std::uint64_t{av::PresentFrames::copy_wait_ms} * 1000000u);
  let_go(copy_waits);
  rig.idle();
  rig.collect();
  CHECK_STATUS(rig.copy_answer(70u), Status::ok);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(71u), Status::invalid_state);
  CHECK_EQ(rig.ops().copies_taken(), 1u); }

TEST(renderer_service_shut_down, answers_a_copy_still_out_and_after_it_refuses_at_once)
{ Rig rig;
  rig.ops().serve_copy(0x55u, 0x66u, true);
  CHECK_STATUS(rig.hello(), Status::ok);
  rig.settle_answers(false);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 70u), Status::ok);
  rig.service().shut_down();
  CHECK_EQ(rig.service().outstanding(), 0u);
  CHECK_EQ(rig.host().live_threads(), 0u);
  CHECK_EQ(rig.resources().answers(), 1u);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(70u), Status::ok);
  CHECK_STATUS(rig.copy(0x55u, 0x66u, 71u), Status::ok);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(71u), Status::invalid_state);
  CHECK_EQ(rig.ops().copies_taken(), 1u); }

TEST(surface_copy, holds_its_sequence_and_has_copied_nothing_before_it_runs)
{ Rig rig;
  CHECK_STATUS(rig.hello(), Status::ok);
  av::SurfaceCopy errand(rig.service(), rig.host(), RendererServiceProbe::plane(rig.service()), uuid, 43u,
                         copy_request(0x55u, 0x66u));
  CHECK_EQ(errand.sequence(), 43u);
  CHECK_STATUS(errand.status(), Status::invalid_state);
  rig.ops().serve_copy(0x55u, 0x66u, true);
  errand.run_here();
  CHECK_STATUS(errand.status(), Status::ok);
  rig.collect();
  CHECK_STATUS(rig.copy_answer(43u), Status::ok); }
