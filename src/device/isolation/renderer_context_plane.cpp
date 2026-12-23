#include "device/isolation/renderer_context_plane.hpp"

#include "device/memory/host_blob_errand.hpp"

#include "core/support/text_buffer.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "device/abi/entry_points.hpp"
#include "device/fence/fence_interrupts.hpp"
#include "device/host/host.hpp"
#include "device/isolation/renderer_answer.hpp"
#include "device/memory/blob_window.hpp"
#include "proto/context/capset_info.hpp"
#include "proto/context/context_setup.hpp"
#include "proto/renderer/blob_retired_message.hpp"
#include "proto/renderer/context_message.hpp"
#include "proto/renderer/export_image_message.hpp"
#include "proto/renderer/allocate_memory_message.hpp"
#include "proto/resources/host_memory_request.hpp"
#include "proto/renderer/allocated_memory_message.hpp"
#include "proto/renderer/free_memory_message.hpp"
#include "proto/renderer/interrupt_lines_message.hpp"
#include "proto/renderer/region_message.hpp"
#include "proto/renderer/reply_message.hpp"
#include "proto/renderer/shared_released_message.hpp"
#include "proto/resources/surface_pair.hpp"
#include "proto/resources/surface_point.hpp"

namespace av {

RendererContextPlane::RendererContextPlane(Host &host, BlobTable &blobs, FenceInterrupts &interrupts)
    : host_(host), blobs_(blobs), interrupts_(interrupts), link_(host, *this), copy_(host), renderer_{}, executor_{},
      executor_length_(0u), gpu_uuid_(), capset_{}, capset_length_(0u), ready_(), configured_(false), alive_(false),
      interrupts_on_(false), taking_(false), draining_(false), doomed_(false), wake_at_(unwatched), epoch_(0u),
      greeting_(0u), greeting_deadline_(0u), sent_copies_{}, losses_{}, loss_count_(0u), images_{}, posted_{},
      asked_(host, Pool::paged), held_creates_(host, Pool::paged), asked_creates_(host, Pool::paged),
      mirrored_(host, Pool::paged), slots_{}, extents_{}, body_{}
{
    AV_SCOPE("RendererContextPlane::RendererContextPlane");
    for (int &image : images_) image = -1;
}

RendererContextPlane::~RendererContextPlane()
{
    AV_SCOPE("RendererContextPlane::~RendererContextPlane");
    for (ObjectStorage<RemoteContext> &slot : slots_) slot.destroy();
    drop_images();
}

Status RendererContextPlane::configure(const char *renderer, const char *executor)
{
    AV_SCOPE("RendererContextPlane::configure");
    if (renderer == nullptr || executor == nullptr) return Status::invalid_parameter;
    TextBuffer renderer_path(renderer_, sizeof renderer_);
    TextBuffer executor_path(executor_, sizeof executor_);
    renderer_path.append(renderer);
    executor_path.append(executor);
    executor_length_ = static_cast<uint32_t>(executor_path.length());
    configured_ = renderer_path.length() != 0u && renderer_path.length() <= max_path && executor_length_ != 0u &&
                  executor_length_ <= max_path;
    return configured_ ? Status::ok : Status::invalid_parameter;
}

Status RendererContextPlane::accept(const AvExecutorOps *executor)
{
    AV_SCOPE("RendererContextPlane::accept");
    return executor == nullptr ? Status::ok : Status::invalid_parameter;
}

Status RendererContextPlane::initialize()
{
    AV_SCOPE("RendererContextPlane::initialize");
    if (!configured_) return Status::invalid_state;
    return copy_.initialize(&AvRendererCopySend, this);
}

Status RendererContextPlane::start(const uint8_t *gpu_uuid, const CapsetInfo &capset)
{
    AV_SCOPE("RendererContextPlane::start");
    host_.require_main_loop("RendererContextPlane::start");
    if (!configured_ || gpu_uuid == nullptr) return Status::invalid_state;
    gpu_uuid_ = DeviceUuid(gpu_uuid);
    static_cast<void>(capset.encode(capset_, sizeof capset_));
    capset_length_ = static_cast<uint32_t>(CapsetInfo::encoded_size);
    const Status launched = launch();
    if (launched == Status::ok) copy_.admit();
    return launched;
}

Status RendererContextPlane::launch()
{
    AV_SCOPE("RendererContextPlane::launch");
    Status status = host_.start_renderer(renderer_);
    if (status != Status::ok) return status;
    const uint32_t length = next_hello();
    status = link_.greet(body_, length, ready_);
    if (status == Status::ok) status = introduce();
    if (status != Status::ok) {
        host_.kill_renderer();
        return status;
    }
    alive_ = true;
    return Status::ok;
}

void RendererContextPlane::stop()
{
    AV_SCOPE("RendererContextPlane::stop");
    host_.require_main_loop("RendererContextPlane::stop");
    refuse_copies();
    if (!alive_) return;
    alive_ = false;
    forget_copies();
    host_.kill_renderer();
    fail_asked_creates();
    for (ObjectStorage<RemoteContext> &slot : slots_) {
        if (slot.constructed()) slot.object().answer_bind(Status::invalid_state);
        slot.destroy();
    }
    drop_images();
}

void RendererContextPlane::relaunch()
{
    AV_SCOPE("RendererContextPlane::relaunch");
    if (host_.start_renderer(renderer_) != Status::ok) {
        host_.log("virtio-gpu-av: the renderer could not be started again");
        return;
    }
    uint64_t       sequence = 0u;
    const uint32_t length = next_hello();
    if (link_.ask(RendererMessageHeader::Kind::hello, body_, length, nullptr, 0u, sequence) != Status::ok) {
        host_.kill_renderer();
        host_.log("virtio-gpu-av: the renderer could not be started again");
        return;
    }
    greeting_ = sequence;
    greeting_deadline_ = host_.monotonic_nanoseconds() + greeting_patience_ns;
    watch();
}

uint32_t RendererContextPlane::next_hello()
{
    AV_SCOPE("RendererContextPlane::next_hello");
    epoch_++;
    const HelloMessage hello(HelloMessage::protocol_version, epoch_, gpu_uuid_, executor_, executor_length_, capset_, capset_length_);
    static_cast<void>(hello.encode(body_, sizeof body_));
    return static_cast<uint32_t>(hello.encoded_length());
}

Status RendererContextPlane::introduce()
{
    AV_SCOPE("RendererContextPlane::introduce");
    Status status = send_regions();
    for (uint32_t index = 0u; index < mirrored_.size() && status == Status::ok; index++) {
        status = mirror(mirrored_.at(index));
        if (status == Status::invalid_parameter) status = Status::ok;
    }
    if (status == Status::ok && interrupts_on_) status = send_interrupt_lines();
    return status;
}

Status RendererContextPlane::send_regions()
{
    AV_SCOPE("RendererContextPlane::send_regions");
    const uint32_t count = host_.guest_region_count();
    uint32_t       sent = 0u;
    for (uint32_t index = 0u; index < count; index++) {
        uint32_t     region = 0u;
        int          descriptor = -1;
        uint64_t     size = 0u;
        Status       status = host_.guest_region(index, region, descriptor, size);
        if (status == Status::not_supported) continue;
        if (status != Status::ok) return status;
        sent++;
        const RegionMessage message(region, size);
        status = message.encode(body_, sizeof body_);
        if (status == Status::ok)
            status = link_.post(RendererMessageHeader::Kind::region, body_, RegionMessage::encoded_size, &descriptor, 1u);
        host_.close_descriptor(descriptor);
        if (status != Status::ok) return status;
    }
    return sent != 0u ? Status::ok : Status::not_supported;
}

uint32_t RendererContextPlane::sub_apis() const
{
    AV_SCOPE("RendererContextPlane::sub_apis");
    return ready_.sub_apis();
}

Status RendererContextPlane::hand_memory(HostBlobErrand &errand, ServiceThread &)
{
    AV_SCOPE("RendererContextPlane::hand_memory");
    host_.require_main_loop("RendererContextPlane::hand_memory");
    uint8_t    body[AllocateMemoryMessage::encoded_size] = {};
    const bool asks = alive_ && errand.kind() != HostBlobErrand::Kind::alias && !errand.request().places() &&
                      AllocateMemoryMessage(errand.context(), errand.request().encoded(), errand.id(), errand.size())
                              .encode(body, sizeof body) == Status::ok;
    if (!asks) {
        errand.run_here();
        return Status::ok;
    }
    if (asked_.reserve(asked_.size() + 1u) != Status::ok) return Status::no_memory;
    uint64_t sequence = 0u;
    if (link_.ask(RendererMessageHeader::Kind::allocate_memory, body, sizeof body, nullptr, 0u, sequence) !=
        Status::ok) {
        give_up();
        return Status::no_memory;
    }
    static_cast<void>(asked_.append(AskedMemory(errand, sequence, host_.monotonic_nanoseconds() + answer_patience_ns)));
    watch();
    return Status::ok;
}

Status RendererContextPlane::hand_off(Errand &errand, ServiceThread &)
{
    AV_SCOPE("RendererContextPlane::hand_off");
    errand.run_here();
    return Status::ok;
}

Status RendererContextPlane::allocate_memory(uint32_t, uint64_t, uint64_t, uint32_t request, AvHostMemory &)
{
    AV_SCOPE("RendererContextPlane::allocate_memory");
    return HostMemoryRequest(request).places() ? Status::not_supported : Status::no_memory;
}

void RendererContextPlane::free_memory(uint64_t key)
{
    AV_SCOPE("RendererContextPlane::free_memory");
    if (!alive_) return;
    uint8_t body[FreeMemoryMessage::encoded_size] = {};
    static_cast<void>(FreeMemoryMessage(key).encode(body, sizeof body));
    if (link_.post(RendererMessageHeader::Kind::free_memory, body, FreeMemoryMessage::encoded_size, nullptr, 0u) !=
        Status::ok)
        give_up();
}

Status RendererContextPlane::alias_memory(uint64_t, const ContextPlane &, uint64_t, AvHostMemory &)
{
    AV_SCOPE("RendererContextPlane::alias_memory");
    return Status::no_memory;
}

uint32_t RendererContextPlane::memory_domain() const
{
    AV_SCOPE("RendererContextPlane::memory_domain");
    return 0u;
}

bool RendererContextPlane::shares_memory() const
{
    AV_SCOPE("RendererContextPlane::shares_memory");
    return ready_.shares_memory();
}

ObjectStorage<RemoteContext> *RendererContextPlane::slot_of(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::slot_of");
    for (ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && !slot.object().retiring() && slot.object().id() == id) return &slot;
    return nullptr;
}

Status RendererContextPlane::create(uint32_t id, const char *name, ContextReply &reply)
{
    AV_SCOPE("RendererContextPlane::create");
    host_.require_main_loop("RendererContextPlane::create");
    if (id == 0u) return Status::invalid_parameter;
    if (slot_of(id) != nullptr || holds_create(id)) return Status::conflict;
    if (greeting_ != 0u) return hold_create(id, name, reply);
    const Status room = room_to_ask();
    if (room != Status::ok) return room;
    const Status held = reply.hold();
    if (held != Status::ok) return held;
    ask_create(HeldCreate(id, name, reply));
    return Status::ok;
}

Status RendererContextPlane::room_to_ask()
{
    AV_SCOPE("RendererContextPlane::room_to_ask");
    if (!alive_) return Status::invalid_state;
    uint32_t free = 0u;
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (!slot.constructed()) free++;
    if (free <= asked_creates_.size()) return Status::no_space;
    return asked_creates_.reserve(asked_creates_.size() + 1u) == Status::ok ? Status::ok : Status::no_memory;
}

void RendererContextPlane::ask_create(HeldCreate held)
{
    AV_SCOPE("RendererContextPlane::ask_create");
    uint8_t  body[ContextMessage::encoded_size] = {};
    uint64_t sequence = 0u;
    static_cast<void>(ContextMessage(held.id(), held.name()).encode(body, sizeof body));
    const Status sent = link_.ask(RendererMessageHeader::Kind::create_context, body, ContextMessage::encoded_size,
                                  nullptr, 0u, sequence);
    held.asked(sequence, host_.monotonic_nanoseconds() + request_patience_ns);
    static_cast<void>(asked_creates_.append(held));
    // A create that cannot be sent is failed by the loss that follows, as one the renderer never answers is.
    if (sent != Status::ok) give_up();
    else watch();
}

Status RendererContextPlane::occupy_slot(uint32_t id, const char *name)
{
    AV_SCOPE("RendererContextPlane::occupy_slot");
    for (ObjectStorage<RemoteContext> &slot : slots_)
        if (!slot.constructed()) return slot.construct(host_, blobs_, interrupts_, id, name);
    return Status::no_space;
}

Status RendererContextPlane::hold_create(uint32_t id, const char *name, ContextReply &reply)
{
    AV_SCOPE("RendererContextPlane::hold_create");
    if (held_creates_.size() >= max_contexts) return Status::no_space;
    if (held_creates_.reserve(held_creates_.size() + 1u) != Status::ok) return Status::no_memory;
    const Status held = reply.hold();
    if (held != Status::ok) return held;
    static_cast<void>(held_creates_.append(HeldCreate(id, name, reply)));
    return Status::ok;
}

bool RendererContextPlane::holds_create(uint32_t id) const
{
    AV_SCOPE("RendererContextPlane::holds_create");
    for (const HeldCreate &held : held_creates_)
        if (held.id() == id) return true;
    for (const HeldCreate &asked : asked_creates_)
        if (asked.id() == id) return true;
    return false;
}

void RendererContextPlane::create_held()
{
    AV_SCOPE("RendererContextPlane::create_held");
    while (alive_ && held_creates_.size() != 0u) {
        HeldCreate held = held_creates_.at(0u);
        held_creates_.remove_at(0u);
        const Status room = room_to_ask();
        if (room == Status::ok) ask_create(held);
        else held.conclude(room);
    }
}

void RendererContextPlane::fail_asked_creates()
{
    AV_SCOPE("RendererContextPlane::fail_asked_creates");
    forsake_asked_creates();
    asked_creates_.truncate(0u);
}

void RendererContextPlane::forsake_asked_creates()
{
    AV_SCOPE("RendererContextPlane::forsake_asked_creates");
    for (uint32_t index = 0u; index < asked_creates_.size(); index++)
        asked_creates_.at(index).conclude(Status::invalid_state);
}

void RendererContextPlane::fail_held_creates()
{
    AV_SCOPE("RendererContextPlane::fail_held_creates");
    while (held_creates_.size() != 0u) {
        HeldCreate held = held_creates_.at(0u);
        held_creates_.remove_at(0u);
        held.conclude(Status::invalid_state);
    }
}

Status RendererContextPlane::destroy(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::destroy");
    host_.require_main_loop("RendererContextPlane::destroy");
    for (uint32_t index = 0u; index < held_creates_.size(); index++) {
        if (held_creates_.at(index).id() != id) continue;
        HeldCreate held = held_creates_.at(index);
        held_creates_.remove_at(index);
        held.conclude(Status::invalid_state);
        return Status::ok;
    }
    for (uint32_t index = 0u; index < asked_creates_.size(); index++) {
        HeldCreate &asked = asked_creates_.at(index);
        if (asked.id() != id || !asked.wanted()) continue;
        // The renderer still makes the context; its answer then ends it there.
        asked.conclude(Status::invalid_state);
        return Status::ok;
    }
    ObjectStorage<RemoteContext> *const slot = slot_of(id);
    if (slot == nullptr) return Status::not_found;
    if (!alive_ || slot->object().lost()) {
        slot->destroy();
        return Status::ok;
    }
    uint8_t  body[ContextMessage::encoded_size] = {};
    uint64_t sequence = 0u;
    static_cast<void>(ContextMessage(id).encode(body, sizeof body));
    if (link_.ask(RendererMessageHeader::Kind::destroy_context, body, ContextMessage::encoded_size, nullptr, 0u,
                  sequence) != Status::ok) {
        give_up();
        slot->destroy();
        return Status::ok;
    }
    // The renderer may still write the context's ring and fence until it answers, so what they pin stays pinned.
    slot->object().retire(sequence, host_.monotonic_nanoseconds() + answer_patience_ns);
    watch();
    return Status::ok;
}

void RendererContextPlane::destroy_all()
{
    AV_SCOPE("RendererContextPlane::destroy_all");
    for (PostedExport &posted : posted_) posted.reset();
    fail_held_creates();
    forsake_asked_creates();
    for (ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed()) static_cast<void>(destroy(slot.object().id()));
    while (mirrored_.size() != 0u) blob_released(mirrored_.at(mirrored_.size() - 1u));
}

bool RendererContextPlane::holds(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::holds");
    return slot_of(id) != nullptr;
}

Status RendererContextPlane::bind(uint32_t id, const ContextSetup &setup, const CapsetInfo &capset,
                                  ContextReply &reply)
{
    AV_SCOPE("RendererContextPlane::bind");
    host_.require_main_loop("RendererContextPlane::bind");
    ObjectStorage<RemoteContext> *const slot = slot_of(id);
    if (slot == nullptr) return Status::invalid_parameter;
    if (setup.validate_against(capset) == Status::ok && setup.doorbell() >= InterruptLinesMessage::max_lines)
        return Status::invalid_parameter;
    if (!alive_) return Status::invalid_state;
    Status       outcome = Status::invalid_state;
    const Status sent = slot->object().bind(setup, capset, link_, reply,
                                            host_.monotonic_nanoseconds() + request_patience_ns, outcome);
    if (sent != Status::ok) {
        give_up();
        return Status::invalid_state;
    }
    if (outcome == Status::ok) watch();
    return outcome;
}

bool RendererContextPlane::retiring_pins(uint32_t resource)
{
    AV_SCOPE("RendererContextPlane::retiring_pins");
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && slot.object().retiring() && slot.object().pins(resource)) return true;
    return false;
}

bool RendererContextPlane::awaits_retiring_writer(uint32_t resource)
{
    AV_SCOPE("RendererContextPlane::awaits_retiring_writer");
    return retiring_pins(resource);
}

bool RendererContextPlane::holds_doorbell(uint32_t index)
{
    AV_SCOPE("RendererContextPlane::holds_doorbell");
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && !slot.object().retiring() && slot.object().bound() && slot.object().doorbell() == index)
            return true;
    return false;
}

uint32_t RendererContextPlane::live() const
{
    AV_SCOPE("RendererContextPlane::live");
    uint32_t count = 0u;
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && !slot.object().retiring()) count++;
    return count;
}

uint32_t RendererContextPlane::reaping() const
{
    AV_SCOPE("RendererContextPlane::reaping");
    uint32_t count = 0u;
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && slot.object().retiring()) count++;
    return count;
}

void RendererContextPlane::blob_created(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::blob_created");
    if (mirrored_.append(id) != Status::ok) {
        host_.log("virtio-gpu-av: no memory to give a blob to the renderer");
        return;
    }
    if (!alive_) return;
    const Status status = mirror(id);
    if (status == Status::ok) return;
    if (status == Status::invalid_parameter) {
        mirrored_.truncate(mirrored_.size() - 1u);
        host_.log("virtio-gpu-av: a blob outside the renderer's memory is not given to it");
        return;
    }
    give_up();
}

void RendererContextPlane::blob_released(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::blob_released");
    for (uint32_t index = 0u; index < mirrored_.size(); index++) {
        if (mirrored_.at(index) != id) continue;
        mirrored_.remove_swap(index);
        uint8_t body[BlobRetiredMessage::encoded_size] = {};
        if (alive_ && (BlobRetiredMessage(id).encode(body, sizeof body) != Status::ok ||
                       link_.post(RendererMessageHeader::Kind::blob_retired, body, BlobRetiredMessage::encoded_size,
                                  nullptr, 0u) != Status::ok))
            give_up();
        return;
    }
}

void RendererContextPlane::shared_released(const uint8_t *, uint64_t object_id)
{
    AV_SCOPE("RendererContextPlane::shared_released");
    if (!alive_) return;
    uint8_t body[SharedReleasedMessage::encoded_size] = {};
    static_cast<void>(SharedReleasedMessage(object_id).encode(body, sizeof body));
    if (link_.post(RendererMessageHeader::Kind::shared_released, body, SharedReleasedMessage::encoded_size, nullptr,
                   0u) != Status::ok)
        give_up();
}

Status RendererContextPlane::mirror(uint32_t id)
{
    AV_SCOPE("RendererContextPlane::mirror");
    BlobWindow pages;
    if (blobs_.backing(id, pages) != Status::ok) return Status::invalid_parameter;
    return mirror_guest(id, pages);
}

Status RendererContextPlane::mirror_guest(uint32_t id, const BlobWindow &pages)
{
    AV_SCOPE("RendererContextPlane::mirror_guest");
    const uint32_t count = pages.extents();
    if (count > GuestBlobMessage::max_extents) return Status::invalid_parameter;
    for (uint32_t index = 0u; index < count; index++) {
        uint64_t          bytes = 0u;
        const void *const run = pages.extent(index, bytes);
        uint32_t          region = 0u;
        uint64_t          offset = 0u;
        const Status      located = host_.locate_guest(run, bytes, region, offset);
        if (located != Status::ok) return Status::invalid_parameter;
        extents_[index] = RendererExtent(region, offset, bytes);
    }
    const GuestBlobMessage message(id, pages.length(), extents_, count);
    static_cast<void>(message.encode(body_, sizeof body_));
    return link_.post(RendererMessageHeader::Kind::guest_blob, body_, static_cast<uint32_t>(message.encoded_length()),
                      nullptr, 0u);
}

void RendererContextPlane::interrupts_changed(bool connected)
{
    AV_SCOPE("RendererContextPlane::interrupts_changed");
    interrupts_on_ = connected;
    if (!alive_) return;
    const Status status = connected ? send_interrupt_lines()
                                    : link_.post(RendererMessageHeader::Kind::interrupts_off, nullptr, 0u, nullptr, 0u);
    if (status != Status::ok) give_up();
}

Status RendererContextPlane::send_interrupt_lines()
{
    AV_SCOPE("RendererContextPlane::send_interrupt_lines");
    int      descriptors[InterruptLinesMessage::max_lines] = {};
    uint32_t count = 0u;
    uint64_t present = 0u;
    for (uint32_t line = 0u; line < InterruptLinesMessage::max_lines; line++) {
        const int descriptor = host_.fence_interrupt_descriptor(line);
        if (descriptor < 0) continue;
        descriptors[count++] = descriptor;
        present |= uint64_t{1} << line;
    }
    const InterruptLinesMessage message(InterruptLinesMessage::max_lines, present);
    static_cast<void>(message.encode(body_, sizeof body_));
    const Status                status = link_.post(RendererMessageHeader::Kind::interrupt_lines, body_,
                                                    InterruptLinesMessage::encoded_size, descriptors, count);
    for (uint32_t index = 0u; index < count; index++) host_.close_descriptor(descriptors[index]);
    return status;
}

void RendererContextPlane::give_up()
{
    AV_SCOPE("RendererContextPlane::give_up");
    if (taking_) {
        doomed_ = true;
        return;
    }
    host_.log("virtio-gpu-av: the renderer did not answer; it is ended and its contexts lost");
    host_.kill_renderer();
    renderer_lost();
}

bool RendererContextPlane::may_restart()
{
    AV_SCOPE("RendererContextPlane::may_restart");
    const uint64_t now = host_.monotonic_nanoseconds();
    uint32_t       recent = 0u;
    for (uint32_t index = 0u; index < loss_count_; index++)
        if (now - losses_[index] < loss_window_ns) losses_[recent++] = losses_[index];
    loss_count_ = recent;
    if (loss_count_ == max_losses) return false;
    losses_[loss_count_++] = now;
    return true;
}

void RendererContextPlane::renderer_lost()
{
    AV_SCOPE("RendererContextPlane::renderer_lost");
    host_.require_main_loop("RendererContextPlane::renderer_lost");
    if (greeting_ != 0u) {
        greeting_ = 0u;
        host_.log("virtio-gpu-av: the renderer could not be started again");
    } else if (alive_) {
        alive_ = false;
        forget_copies();
        drop_images();
        for (ObjectStorage<RemoteContext> &slot : slots_) {
            if (!slot.constructed()) continue;
            if (slot.object().retiring()) slot.destroy();
            else slot.object().lose();
        }
        fail_asked_memory();
        fail_asked_creates();
        copy_.fail();
        if (may_restart()) relaunch();
        else host_.log("virtio-gpu-av: the renderer keeps dying; it is not started again");
    }
    if (greeting_ == 0u) fail_held_creates();
}

void RendererContextPlane::drop_images()
{
    AV_SCOPE("RendererContextPlane::drop_images");
    for (int &image : images_) {
        if (image >= 0) host_.close_descriptor(image);
        image = -1;
    }
    for (PostedExport &posted : posted_) posted = PostedExport{};
}

bool RendererContextPlane::composes() const
{
    AV_SCOPE("RendererContextPlane::composes");
    return false;
}

bool RendererContextPlane::exports_off_main_loop() const
{
    AV_SCOPE("RendererContextPlane::exports_off_main_loop");
    return false;
}

bool RendererContextPlane::post_export(const uint8_t *, uint32_t head, uint64_t key)
{
    AV_SCOPE("RendererContextPlane::post_export");
    host_.require_main_loop("RendererContextPlane::post_export");
    if (!alive_ || head >= max_heads) return false;
    if (!posted_[head].post(key) || send_export(head, key) == Status::ok) return true;
    give_up();
    return false;
}

bool RendererContextPlane::exporting(uint32_t head) const
{
    AV_SCOPE("RendererContextPlane::exporting");
    return alive_ && head < max_heads && !posted_[head].idle();
}

Status RendererContextPlane::send_export(uint32_t head, uint64_t key)
{
    AV_SCOPE("RendererContextPlane::send_export");
    uint8_t  body[ExportImageMessage::encoded_size] = {};
    uint64_t sequence = 0u;
    static_cast<void>(ExportImageMessage(key).encode(body, sizeof body));
    const Status sent = link_.ask(RendererMessageHeader::Kind::export_image, body, sizeof body, nullptr, 0u, sequence);
    if (sent != Status::ok) return sent;
    posted_[head].sent(sequence, host_.monotonic_nanoseconds() + answer_patience_ns);
    watch();
    return Status::ok;
}

Status RendererContextPlane::take(const RendererAnswer &answer)
{
    AV_SCOPE("RendererContextPlane::take");
    taking_ = true;
    Status taken = Status::not_found;
    if (answer.kind() == RendererMessageHeader::Kind::exported_image) taken = take_export(answer);
    if (answer.kind() == RendererMessageHeader::Kind::allocated_memory) taken = take_memory(answer);
    if (answer.kind() == RendererMessageHeader::Kind::ready) taken = take_ready(answer);
    if (answer.kind() == RendererMessageHeader::Kind::reply) taken = take_reply(answer);
    taking_ = false;
    if (!draining_) {
        wake_at_ = host_.monotonic_nanoseconds();
        watch();
    }
    if (!doomed_) return taken;
    doomed_ = false;
    return Status::invalid_state;
}

Status RendererContextPlane::take_memory(const RendererAnswer &answer)
{
    AV_SCOPE("RendererContextPlane::take_memory");
    uint32_t index = 0u;
    while (index < asked_.size() && !asked_.at(index).awaits(answer.sequence())) index++;
    if (index == asked_.size()) return Status::not_found;
    const AskedMemory asked = asked_.at(index);
    asked_.remove_swap(index);
    AllocatedMemoryMessage allocated;
    if (answer.decode(allocated) != Status::ok) {
        answer.close();
        asked.answer(Status::no_memory, AvHostMemory{-1, 0u, 0u});
        return Status::malformed;
    }
    if (!allocated.allocated()) asked.answer(Status::no_memory, AvHostMemory{-1, 0u, 0u});
    else asked.answer(Status::ok, AvHostMemory{answer.descriptor(), allocated.caching(), allocated.size()});
    return Status::ok;
}

Status RendererContextPlane::take_ready(const RendererAnswer &answer)
{
    AV_SCOPE("RendererContextPlane::take_ready");
    if (greeting_ == 0u || answer.sequence() != greeting_) return Status::not_found;
    if (answer.decode(ready_) != Status::ok) {
        answer.close();
        return Status::malformed;
    }
    const Status introduced = introduce();
    if (introduced != Status::ok) return introduced;
    greeting_ = 0u;
    alive_ = true;
    return Status::ok;
}

Status RendererContextPlane::take_reply(const RendererAnswer &answer)
{
    AV_SCOPE("RendererContextPlane::take_reply");
    const uint64_t                sequence = answer.sequence();
    ObjectStorage<RemoteContext> *awaiting = nullptr;
    for (ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && (slot.object().awaits(sequence) || slot.object().awaits_bind(sequence)))
            awaiting = &slot;
    uint32_t index = 0u;
    while (index < asked_creates_.size() && !asked_creates_.at(index).awaits(sequence)) index++;
    ReplyMessage reply;
    const bool   garbled = answer.decode(reply) != Status::ok || reply.sequence() != sequence;
    const bool   waited = copy_.answer(sequence, !garbled && reply.status() == Status::ok);
    const bool   copying = end_copy(sequence) || waited;
    if (!copying && awaiting == nullptr && index == asked_creates_.size()) return Status::not_found;
    if (garbled) {
        answer.close();
        return Status::malformed;
    }
    if (copying) return Status::ok;
    if (awaiting == nullptr) take_created(index, reply.status());
    else if (awaiting->object().retiring()) awaiting->destroy();
    else awaiting->object().answer_bind(reply.status());
    return Status::ok;
}

void RendererContextPlane::take_created(uint32_t index, Status outcome)
{
    AV_SCOPE("RendererContextPlane::take_created");
    HeldCreate created = asked_creates_.at(index);
    asked_creates_.remove_at(index);
    if (outcome != Status::ok) {
        created.conclude(outcome);
        return;
    }
    const bool   wanted = created.wanted();
    const Status made = occupy_slot(created.id(), created.name());
    created.conclude(made);
    // The guest let go of the context while the renderer made it, so it is ended there like any other.
    if (made == Status::ok && !wanted) static_cast<void>(destroy(created.id()));
}

void RendererContextPlane::fail_asked_memory()
{
    AV_SCOPE("RendererContextPlane::fail_asked_memory");
    while (asked_.size() != 0u) {
        const AskedMemory asked = asked_.at(asked_.size() - 1u);
        asked_.truncate(asked_.size() - 1u);
        asked.answer(Status::no_memory, AvHostMemory{-1, 0u, 0u});
    }
}

Status RendererContextPlane::take_export(const RendererAnswer &answer)
{
    AV_SCOPE("RendererContextPlane::take_export");
    uint32_t head = 0u;
    while (head < max_heads && !posted_[head].awaits(answer.sequence())) head++;
    if (head == max_heads) return Status::not_found;
    PostedExport &posted = posted_[head];
    const bool    shown = posted.answered();
    ExportedImageMessage exported;
    if (answer.decode(exported) != Status::ok) {
        answer.close();
        return Status::malformed;
    }
    AvExportedImage image = {};
    if (adopt_export(exported, answer.descriptor(), image) && shown) static_cast<void>(host_.show_image(head, image));
    uint64_t key = 0u;
    if (!posted.next(key)) return Status::ok;
    return send_export(head, key) == Status::ok ? Status::ok : Status::invalid_state;
}

void RendererContextPlane::take_answers()
{
    AV_SCOPE("RendererContextPlane::take_answers");
    host_.require_main_loop("RendererContextPlane::take_answers");
    wake_at_ = unwatched;
    if (!alive_ && greeting_ == 0u) return;
    draining_ = true;
    const Status drained = link_.drain();
    draining_ = false;
    if (drained != Status::ok || host_.monotonic_nanoseconds() >= earliest_deadline()) {
        give_up();
        return;
    }
    create_held();
    watch();
}

uint64_t RendererContextPlane::earliest_deadline() const
{
    AV_SCOPE("RendererContextPlane::earliest_deadline");
    if (greeting_ != 0u) return greeting_deadline_;
    uint64_t deadline = unwatched;
    for (const SentCopy &sent : sent_copies_)
        if (sent.sequence_ != 0u && sent.deadline_ < deadline) deadline = sent.deadline_;
    for (const PostedExport &posted : posted_) posted.earlier(deadline);
    for (const AskedMemory &asked : asked_) asked.earlier(deadline);
    for (const HeldCreate &asked : asked_creates_) asked.earlier(deadline);
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed()) slot.object().earlier(deadline);
    return deadline;
}

void RendererContextPlane::watch()
{
    AV_SCOPE("RendererContextPlane::watch");
    const uint64_t earliest = earliest_deadline();
    const uint64_t deadline = wake_at_ < earliest ? wake_at_ : earliest;
    if (deadline != unwatched) host_.renderer_deadline(deadline);
}

RendererContextPlane::PostedExport::PostedExport()
    : sent_(false), stale_(false), queued_(false), sequence_(0u), deadline_(0u), queued_key_(0u)
{
    AV_SCOPE("RendererContextPlane::PostedExport::PostedExport");
}

bool RendererContextPlane::PostedExport::post(uint64_t key)
{
    AV_SCOPE("RendererContextPlane::PostedExport::post");
    if (!sent_) return true;
    queued_ = true;
    queued_key_ = key;
    return false;
}

void RendererContextPlane::PostedExport::sent(uint64_t sequence, uint64_t deadline)
{
    AV_SCOPE("RendererContextPlane::PostedExport::sent");
    sent_ = true;
    stale_ = false;
    sequence_ = sequence;
    deadline_ = deadline;
}

bool RendererContextPlane::PostedExport::awaits(uint64_t sequence) const
{
    AV_SCOPE("RendererContextPlane::PostedExport::awaits");
    return sent_ && sequence_ == sequence;
}

bool RendererContextPlane::PostedExport::answered()
{
    AV_SCOPE("RendererContextPlane::PostedExport::answered");
    sent_ = false;
    return !stale_;
}

bool RendererContextPlane::PostedExport::next(uint64_t &key)
{
    AV_SCOPE("RendererContextPlane::PostedExport::next");
    if (!queued_) return false;
    queued_ = false;
    key = queued_key_;
    return true;
}

void RendererContextPlane::PostedExport::reset()
{
    AV_SCOPE("RendererContextPlane::PostedExport::reset");
    stale_ = sent_;
    queued_ = false;
}

void RendererContextPlane::PostedExport::earlier(uint64_t &deadline) const
{
    AV_SCOPE("RendererContextPlane::PostedExport::earlier");
    if (sent_ && deadline_ < deadline) deadline = deadline_;
}

bool RendererContextPlane::PostedExport::idle() const
{
    AV_SCOPE("RendererContextPlane::PostedExport::idle");
    return !sent_ && !queued_;
}

RendererContextPlane::HeldCreate::HeldCreate(uint32_t id, const char *name, const ContextReply &reply)
    : id_(id), label_(name), reply_(reply), sequence_(0u), deadline_(0u)
{
    AV_SCOPE("RendererContextPlane::HeldCreate::HeldCreate");
}

uint32_t RendererContextPlane::HeldCreate::id() const
{
    AV_SCOPE("RendererContextPlane::HeldCreate::id");
    return id_;
}

const char *RendererContextPlane::HeldCreate::name() const
{
    AV_SCOPE("RendererContextPlane::HeldCreate::name");
    return label_.text();
}

bool RendererContextPlane::HeldCreate::wanted() const
{
    AV_SCOPE("RendererContextPlane::HeldCreate::wanted");
    return reply_.held();
}

void RendererContextPlane::HeldCreate::conclude(Status status)
{
    AV_SCOPE("RendererContextPlane::HeldCreate::conclude");
    reply_.conclude(status);
}

void RendererContextPlane::HeldCreate::asked(uint64_t sequence, uint64_t deadline)
{
    AV_SCOPE("RendererContextPlane::HeldCreate::asked");
    sequence_ = sequence;
    deadline_ = deadline;
}

bool RendererContextPlane::HeldCreate::awaits(uint64_t sequence) const
{
    AV_SCOPE("RendererContextPlane::HeldCreate::awaits");
    return sequence_ == sequence;
}

void RendererContextPlane::HeldCreate::earlier(uint64_t &deadline) const
{
    AV_SCOPE("RendererContextPlane::HeldCreate::earlier");
    if (deadline_ < deadline) deadline = deadline_;
}

RendererContextPlane::AskedMemory::AskedMemory(HostBlobErrand &errand, uint64_t sequence, uint64_t deadline)
    : errand_(&errand), sequence_(sequence), deadline_(deadline)
{
    AV_SCOPE("RendererContextPlane::AskedMemory::AskedMemory");
}

bool RendererContextPlane::AskedMemory::awaits(uint64_t sequence) const
{
    AV_SCOPE("RendererContextPlane::AskedMemory::awaits");
    return sequence_ == sequence;
}

void RendererContextPlane::AskedMemory::answer(Status status, const AvHostMemory &memory) const
{
    AV_SCOPE("RendererContextPlane::AskedMemory::answer");
    errand_->answer(status, memory);
}

void RendererContextPlane::AskedMemory::earlier(uint64_t &deadline) const
{
    AV_SCOPE("RendererContextPlane::AskedMemory::earlier");
    if (deadline_ < deadline) deadline = deadline_;
}

bool RendererContextPlane::compose_planes(const uint8_t *, const AvScanoutPlane *, uint32_t, uint32_t, uint32_t,
                                          AvExportedImage &)
{
    AV_SCOPE("RendererContextPlane::compose_planes");
    return false;
}

bool RendererContextPlane::export_image(const uint8_t *, uint64_t key, AvExportedImage &image)
{
    AV_SCOPE("RendererContextPlane::export_image");
    host_.require_main_loop("RendererContextPlane::export_image");
    if (!alive_) return false;
    uint8_t body[ExportImageMessage::encoded_size] = {};
    static_cast<void>(ExportImageMessage(key).encode(body, sizeof body));
    const uint8_t *answer = nullptr;
    uint32_t       answer_length = 0u;
    int            received = -1;
    uint32_t       count = 0u;
    const Status   status = link_.exchange(RendererMessageHeader::Kind::export_image, body, sizeof body,
                                           RendererMessageHeader::Kind::exported_image, answer, answer_length,
                                           &received, 1u, count);
    if (status != Status::ok) {
        give_up();
        return false;
    }
    ExportedImageMessage exported;
    if (exported.decode(answer, answer_length, count) != Status::ok) {
        if (count != 0u) host_.close_descriptor(received);
        give_up();
        return false;
    }
    return adopt_export(exported, received, image);
}

bool RendererContextPlane::adopt_export(const ExportedImageMessage &exported, int received, AvExportedImage &image)
{
    AV_SCOPE("RendererContextPlane::adopt_export");
    if (!exported.found()) return false;
    int &held = images_[exported.slot()];
    if (exported.fresh()) {
        if (held >= 0) host_.close_descriptor(held);
        held = received;
    }
    if (held < 0) return false;
    image.fd = held;
    image.slot = exported.slot();
    image.width = exported.width();
    image.height = exported.height();
    image.stride = exported.stride();
    image.offset = exported.offset();
    image.fourcc = exported.fourcc();
    image.reserved = 0u;
    image.modifier = exported.modifier();
    return true;
}

bool RendererContextPlane::read_image(const uint8_t *, uint64_t, void *, uint32_t, uint32_t, uint32_t)
{
    AV_SCOPE("RendererContextPlane::read_image");
    return false;
}

bool RendererContextPlane::reads_frames() const
{
    AV_SCOPE("RendererContextPlane::reads_frames");
    return false;
}

bool RendererContextPlane::map_frame(const uint8_t *, const SurfacePoint &, uint32_t, AvFrameView &)
{
    AV_SCOPE("RendererContextPlane::map_frame");
    return false;
}

void RendererContextPlane::unmap_frame(const uint8_t *, const SurfacePoint &)
{
    AV_SCOPE("RendererContextPlane::unmap_frame");
}

bool RendererContextPlane::copies_surfaces() const
{
    AV_SCOPE("RendererContextPlane::copies_surfaces");
    return true;
}

bool RendererContextPlane::reads_surfaces() const
{
    AV_SCOPE("RendererContextPlane::reads_surfaces");
    return false;
}

bool RendererContextPlane::copy_surface(const uint8_t *, const SurfacePair &surfaces, const AvCopyRegion *regions,
                                        uint32_t count, uint32_t wait_ms)
{
    AV_SCOPE("RendererContextPlane::copy_surface");
    return copy_.copy(surfaces, regions, count, wait_ms);
}

void RendererContextPlane::send_copy()
{
    AV_SCOPE("RendererContextPlane::send_copy");
    host_.require_main_loop("RendererContextPlane::send_copy");
    uint32_t length = 0u;
    if (!copy_.take(body_, sizeof body_, length)) return;
    if (!alive_) {
        copy_.fail();
        return;
    }
    uint64_t sequence = 0u;
    if (link_.ask(RendererMessageHeader::Kind::copy_surface, body_, length, nullptr, 0u, sequence) != Status::ok) {
        give_up();
        return;
    }
    copy_.sent(sequence);
    watch_copy(sequence);
    watch();
}

void RendererContextPlane::watch_copy(uint64_t sequence)
{
    AV_SCOPE("RendererContextPlane::watch_copy");
    // With every entry taken the oldest copy has waited its whole patience, so the renderer is about to be given up.
    for (SentCopy &sent : sent_copies_) {
        if (sent.sequence_ != 0u) continue;
        sent = SentCopy{sequence, host_.monotonic_nanoseconds() + copy_patience_ns};
        return;
    }
}

bool RendererContextPlane::end_copy(uint64_t sequence)
{
    AV_SCOPE("RendererContextPlane::end_copy");
    for (SentCopy &sent : sent_copies_) {
        if (sent.sequence_ == 0u || sent.sequence_ != sequence) continue;
        sent = SentCopy{};
        return true;
    }
    return false;
}

void RendererContextPlane::forget_copies()
{
    AV_SCOPE("RendererContextPlane::forget_copies");
    for (SentCopy &sent : sent_copies_) sent = SentCopy{};
}

void RendererContextPlane::refuse_copies()
{
    AV_SCOPE("RendererContextPlane::refuse_copies");
    copy_.refuse();
}

void RendererContextPlane::abandon_copies()
{
    AV_SCOPE("RendererContextPlane::abandon_copies");
    copy_.abandon();
}

bool RendererContextPlane::map_surface(const uint8_t *, uint64_t, uint32_t, AvFrameView &)
{
    AV_SCOPE("RendererContextPlane::map_surface");
    return false;
}

void RendererContextPlane::unmap_surface(const uint8_t *, uint64_t)
{
    AV_SCOPE("RendererContextPlane::unmap_surface");
}

bool RendererContextPlane::exports_surfaces() const
{
    AV_SCOPE("RendererContextPlane::exports_surfaces");
    return false;
}

bool RendererContextPlane::export_surface(const uint8_t *, uint64_t, uint32_t, AvExportedImage &)
{
    AV_SCOPE("RendererContextPlane::export_surface");
    return false;
}

bool RendererContextPlane::sync_surface(const uint8_t *, uint64_t, uint32_t, uint64_t &, int &)
{
    AV_SCOPE("RendererContextPlane::sync_surface");
    return false;
}

bool RendererContextPlane::alive() const
{
    AV_SCOPE("RendererContextPlane::alive");
    return alive_;
}

uint32_t RendererContextPlane::epoch() const
{
    AV_SCOPE("RendererContextPlane::epoch");
    return epoch_;
}

void RendererContextPlane::report(StateWriter &writer)
{
    AV_SCOPE("RendererContextPlane::report");
    writer.open("renderer", 0u);
    writer.flag("alive", alive_);
    writer.number("epoch", epoch_);
    writer.number("losses", loss_count_);
    writer.number("blobs", mirrored_.size());
    writer.number("held_creates", held_creates_.size());
    writer.number("asked_creates", asked_creates_.size());
    writer.number("contexts", live());
    writer.close();
    writer.open("contexts", 0u);
    writer.number("live", live());
    for (const ObjectStorage<RemoteContext> &slot : slots_) {
        if (!slot.constructed()) continue;
        writer.open("context", slot.object().id());
        writer.text("name", slot.object().label());
        writer.close();
    }
    writer.close();
}

bool RendererContextPlane::invariants_hold() const
{
    AV_SCOPE("RendererContextPlane::invariants_hold");
    if (!copy_.invariants_hold()) return false;
    for (const SentCopy &sent : sent_copies_)
        if (!alive_ && sent.sequence_ != 0u) return false;
    if (!mirrored_.invariants_hold() || loss_count_ > max_losses || (alive_ && !configured_)) return false;
    if (!asked_.invariants_hold() || (!alive_ && asked_.size() != 0u) || (alive_ && greeting_ != 0u)) return false;
    if (!held_creates_.invariants_hold() || (!alive_ && greeting_ == 0u && held_creates_.size() != 0u)) return false;
    if (!asked_creates_.invariants_hold() || (!alive_ && asked_creates_.size() != 0u)) return false;
    for (const PostedExport &posted : posted_)
        if (!alive_ && !posted.idle()) return false;
    for (const ObjectStorage<RemoteContext> &slot : slots_)
        if (slot.constructed() && (!slot.object().invariants_hold() || (!alive_ && slot.object().retiring())))
            return false;
    return true;
}

}
