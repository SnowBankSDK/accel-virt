#include "icd/common/host_channel.hpp"
#include "icd/opengl/back_buffer_presenter.hpp"

#include "core/platform/block_source.hpp"
#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "core/log/driver_log.hpp"
#include "icd/common/present_pacing.hpp"
#include "icd/common/row_pieces.hpp"
#include "icd/common/slot_format.hpp"
#include "icd/opengl/client_array_state.hpp"
#include "icd/common/window_extent.hpp"
#include "icd/common/window_surface.hpp"
#include "icd/common/window_present_queue.hpp"
#include "icd/opengl/batch_ready.hpp"
#include "icd/opengl/guest_gl_context.hpp"
#include "proto/client/client_blob_arena.hpp"
#include "proto/client/client_transport.hpp"
#include "proto/client/transfer_room.hpp"
#include "proto/resources/texel_layout.hpp"

#include "gl_dispatch_client.h"

namespace av::glicd {

namespace {


}

static_assert(BackBufferPresenter::max_edge * 4u + TransferRoom::command_bytes <= GuestGlContext::reply_bytes,
              "a read-back of one row fits a reply");

BackBufferPresenter::BackBufferPresenter(BlockSource &memory, DriverLog &log)
    : memory_(memory), lines_(log), window_(nullptr), format_(0u, 0u, false, false, 0u), width_(0u), height_(0u),
      framebuffers_{}, texture_(0u), renderbuffers_{}, pixels_(nullptr), front_(), capacity_(0u), refusal_logged_(),
      loop_(nullptr), room_(), pending_(no_slot), undrawn_(false), pending_chained_(false), held_(false), held_mark_(), pacing_(nullptr), channel_(nullptr), chained_(),
      chain_refused_(false), current_(no_slot), rotation_refused_(false)
{
    AV_SCOPE("BackBufferPresenter::BackBufferPresenter");
}

BackBufferPresenter::~BackBufferPresenter()
{
    AV_SCOPE("BackBufferPresenter::~BackBufferPresenter");
    release(nullptr);
}

Status BackBufferPresenter::prepare(ClientTransport &wire, void *window, const PixelFormat &format,
                                    icd::WindowSurface &surface)
{
    AV_SCOPE("BackBufferPresenter::prepare");
    icd::WindowExtent        extent(surface, window, width_, height_);
    const icd::WindowExtent::Look seen = extent.look();
    const uint32_t           width = extent.width();
    const uint32_t           height = extent.height();
    if (seen == icd::WindowExtent::Look::gone || width > max_edge || height > max_edge)
        return Status::invalid_parameter;
    if (framebuffers_[draw] != 0u && window == window_ && seen == icd::WindowExtent::Look::same) return Status::ok;
    show_held_now();
    settle();
    delete_objects(wire);
    chain_refused_ = false;
    rotation_refused_ = false;
    current_ = no_slot;
    window_ = window;
    format_ = format;
    width_ = width;
    height_ = height;
    const size_t bytes = stored_bytes();
    if (bytes > capacity_) {
        front_.forget();
        if (pixels_ != nullptr) memory_.release(pixels_);
        pixels_ = static_cast<uint8_t *>(memory_.allocate(bytes, Pool::paged));
        capacity_ = pixels_ != nullptr ? bytes : 0u;
    }
    const Status made = pixels_ != nullptr ? create(wire) : Status::no_memory;
    if (made == Status::ok) return Status::ok;
    release(&wire);
    return made;
}

const FrontBuffer &BackBufferPresenter::front() const
{
    AV_SCOPE("BackBufferPresenter::front");
    return front_;
}

void    *BackBufferPresenter::window() const
{
    AV_SCOPE("BackBufferPresenter::window");
    return window_;
}
uint32_t BackBufferPresenter::framebuffer() const
{
    AV_SCOPE("BackBufferPresenter::framebuffer");
    return framebuffers_[draw];
}
uint32_t BackBufferPresenter::width() const
{
    AV_SCOPE("BackBufferPresenter::width");
    return width_;
}
uint32_t BackBufferPresenter::height() const
{
    AV_SCOPE("BackBufferPresenter::height");
    return height_;
}
bool     BackBufferPresenter::double_buffered() const
{
    AV_SCOPE("BackBufferPresenter::double_buffered");
    return format_.double_buffer();
}

uint32_t BackBufferPresenter::resolved(ClientTransport &wire)
{
    AV_SCOPE("BackBufferPresenter::resolved");
    if (framebuffers_[resolve] == 0u) return 0u;
    const auto right = static_cast<int32_t>(width_);
    const auto top = static_cast<int32_t>(height_);
    glproto::av_glBlitNamedFramebuffer(wire, framebuffers_[draw], framebuffers_[resolve], 0, 0, right, top, 0, 0,
                                        right, top, gl_color_buffer_bit, gl_nearest);
    return framebuffers_[resolve];
}

uint32_t BackBufferPresenter::resolve_framebuffer() const
{
    AV_SCOPE("BackBufferPresenter::resolve_framebuffer");
    return framebuffers_[resolve];
}

bool BackBufferPresenter::present(ClientTransport &wire, const ClientArrayState &state, void *dc,
                                  icd::WindowSurface &surface, GlPresentQueue *loop, uint64_t luid)
{
    AV_SCOPE("BackBufferPresenter::present");
    if (framebuffers_[draw] == 0u) return false;
    if (width_ == 0u || height_ == 0u) return true;
    drop_held();
    __atomic_store_n(&undrawn_, false, __ATOMIC_RELEASE);
    const auto faulted = [this] { return channel_ != nullptr && channel_->lost(); };
    if (faulted()) return false;
    static_cast<void>(resolved(wire));
    if (loop != nullptr && draw_chained(wire, *loop, luid)) return !faulted();
    if (loop != nullptr && queue_read(wire, state, *loop)) return !faulted();
    settle();
    const bool plain = pack_is_plain(state);
    if (!plain) set_pack(wire, state, true);
    read_back(wire);
    if (!plain) set_pack(wire, state, false);
    front_.presented(pixels_, width_, height_);
    if (pacing_ != nullptr) pacing_->before_show();
    if (surface.blit(dc, width_, height_, pixels_) || !refusal_logged_.first()) return true;
    LogLine(lines_).text("the window's DC refused a frame of ").number(width_).text("x").number(height_).write();
    return true;
}

void BackBufferPresenter::hand_over(const BatchMark &mark)
{
    AV_SCOPE("BackBufferPresenter::hand_over");
    if (pending_ == no_slot || loop_ == nullptr) return;
    static_cast<void>(loop_->hand(take_pending(mark)));
}

GlFrame BackBufferPresenter::take_pending(const BatchMark &mark)
{
    AV_SCOPE("BackBufferPresenter::take_pending");
    GlFrame frame(*this, pending_, pending_chained_ ? nullptr : room_pixels(pending_), GlFrame::Rows::bgra_bottom_up,
                  width_, height_, window_, mark);
    frame.paced_by(pacing_);
    pending_ = no_slot;
    pending_chained_ = false;
    return frame;
}

void BackBufferPresenter::paced_by(icd::PresentPacing &pacing)
{
    AV_SCOPE("BackBufferPresenter::paced_by");
    pacing_ = &pacing;
}

void BackBufferPresenter::watched_by(icd::HostChannel &channel)
{
    AV_SCOPE("BackBufferPresenter::watched_by");
    channel_ = &channel;
}

void BackBufferPresenter::hold_over(const BatchMark &mark, icd::PresentPacing &pacing)
{
    AV_SCOPE("BackBufferPresenter::hold_over");
    if (pending_ == no_slot || loop_ == nullptr) return;
    loop_->acquire();
    held_ = true;
    held_mark_ = mark;
    pacing_ = &pacing;
    loop_->release();
    loop_->keep(*this);
}

void BackBufferPresenter::drop_held()
{
    AV_SCOPE("BackBufferPresenter::drop_held");
    if (loop_ == nullptr) return;
    loop_->acquire();
    if (held_) {
        held_ = false;
        pending_ = no_slot;
        pending_chained_ = false;
    }
    loop_->release();
}

void BackBufferPresenter::show_held_now()
{
    AV_SCOPE("BackBufferPresenter::show_held_now");
    if (loop_ == nullptr) return;
    GlFrame frame;
    loop_->acquire();
    const bool holding = held_ && pending_ != no_slot;
    held_ = false;
    if (holding) frame = take_pending(held_mark_);
    loop_->release();
    if (holding) static_cast<void>(loop_->hand(frame));
}

uint32_t BackBufferPresenter::flush_held()
{
    AV_SCOPE("BackBufferPresenter::flush_held");
    if (loop_ == nullptr) return 0u;
    GlFrame frame;
    loop_->acquire();
    const bool     holding = held_ && pending_ != no_slot;
    const bool     admitted = holding && pacing_->admits();
    const uint32_t later = holding && !admitted ? pacing_->next_admit_milliseconds() : 0u;
    if (admitted) {
        held_ = false;
        frame = take_pending(held_mark_);
    }
    loop_->release();
    if (admitted) static_cast<void>(loop_->hand(frame));
    return later;
}

void BackBufferPresenter::done(const GlFrame &frame, bool drawn)
{
    AV_SCOPE("BackBufferPresenter::done");
    if (!drawn) __atomic_store_n(&undrawn_, true, __ATOMIC_RELEASE);
    if (!drawn || frame.chained()) return;
    const size_t bytes = static_cast<size_t>(frame.width()) * frame.height() * bytes_per_pixel;
    if (pixels_ == nullptr || bytes > capacity_) return;
    __builtin_memcpy(pixels_, frame.pixels(), bytes);
    front_.presented(pixels_, frame.width(), frame.height());
}

bool BackBufferPresenter::read_front(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t format,
                                     uint32_t type, void *pixels) const
{
    AV_SCOPE("BackBufferPresenter::read_front");
    if (chained_.opened()) return false;
    if (loop_ != nullptr) loop_->acquire();
    const bool read = front_.read(x, y, width, height, format, type, pixels);
    if (loop_ != nullptr) loop_->release();
    return read;
}

void BackBufferPresenter::release(ClientTransport *wire)
{
    AV_SCOPE("BackBufferPresenter::release");
    if (loop_ != nullptr) loop_->forget(*this);
    show_held_now();
    settle();
    give_room_back();
    pending_ = no_slot;
    pending_chained_ = false;
    current_ = no_slot;
    chained_.close(wire);
    loop_ = nullptr;
    if (wire != nullptr) delete_objects(*wire);
    forget_objects();
    front_.forget();
    if (pixels_ != nullptr) memory_.release(pixels_);
    pixels_ = nullptr;
    capacity_ = 0u;
}

void BackBufferPresenter::report(StateWriter &writer, uint32_t index) const
{
    AV_SCOPE("BackBufferPresenter::report");
    writer.open("presenter", index);
    writer.hex("hwnd", static_cast<uint64_t>(reinterpret_cast<uintptr_t>(window_)));
    writer.number("framebuffer", framebuffers_[draw]);
    writer.number("resolve", framebuffers_[resolve]);
    writer.number("width", width_);
    writer.number("height", height_);
    writer.number("samples", format_.samples());
    writer.flag("srgb", format_.srgb());
    writer.number("room", room_.bytes());
    writer.number("pending", pending_);
    writer.flag("chained", chained_.opened());
    writer.close();
}

bool BackBufferPresenter::invariants_hold() const
{
    AV_SCOPE("BackBufferPresenter::invariants_hold");
    if (pending_ != no_slot && pending_ >= (pending_chained_ ? ChainedFrames::slot_count : slot_count)) return false;
    if (pending_ != no_slot && !room_.held() && !pending_chained_) return false;
    if (pending_chained_ && (pending_ == no_slot || !chained_.opened())) return false;
    if (current_ != no_slot && (current_ >= ChainedFrames::slot_count || !chained_.opened() ||
                                (pending_chained_ && pending_ == current_)))
        return false;
    if (!chained_.invariants_hold()) return false;
    const bool multisampled = format_.samples() != 0u;
    const bool depth_stencil = format_.depth_bits() != 0u;
    if (framebuffers_[draw] == 0u)
        return framebuffers_[resolve] == 0u && texture_ == 0u && renderbuffers_[colour] == 0u &&
               renderbuffers_[depth] == 0u;
    if (texture_ == 0u || pixels_ == nullptr || capacity_ < stored_bytes()) return false;
    if (multisampled != (framebuffers_[resolve] != 0u && renderbuffers_[colour] != 0u)) return false;
    return depth_stencil == (renderbuffers_[depth] != 0u);
}

Status BackBufferPresenter::create(ClientTransport &wire)
{
    AV_SCOPE("BackBufferPresenter::create");
    const bool     multisampled = format_.samples() != 0u;
    const bool     depth_stencil = format_.depth_bits() != 0u;
    const uint32_t made_framebuffers = multisampled ? 2u : 1u;
    glproto::av_glCreateFramebuffers(wire, static_cast<GLsizei>(made_framebuffers), framebuffers_);
    glproto::av_glCreateTextures(wire, gl_texture_2d, 1, &texture_);
    uint32_t made[renderbuffers] = {};
    const uint32_t made_renderbuffers = (multisampled ? 1u : 0u) + (depth_stencil ? 1u : 0u);
    if (made_renderbuffers != 0u)
        glproto::av_glCreateRenderbuffers(wire, static_cast<GLsizei>(made_renderbuffers), made);
    renderbuffers_[colour] = multisampled ? made[0] : 0u;
    renderbuffers_[depth] = depth_stencil ? made[made_renderbuffers - 1u] : 0u;
    if (framebuffers_[draw] == 0u || !invariants_hold()) return Status::no_memory;
    const auto     edge_width = static_cast<GLsizei>(width_ != 0u ? width_ : 1u);
    const auto     edge_height = static_cast<GLsizei>(height_ != 0u ? height_ : 1u);
    const auto     samples = static_cast<GLsizei>(format_.samples());
    const uint32_t colour_format = icd::SlotFormat(icd::SlotLayout::rgba_bottom_up).gl_storage(format_.srgb());
    glproto::av_glTextureStorage2D(wire, texture_, 1, colour_format, edge_width, edge_height);
    const uint32_t sampled = multisampled ? framebuffers_[resolve] : framebuffers_[draw];
    glproto::av_glNamedFramebufferTexture(wire, sampled, gl_color_attachment0, texture_, 0);
    if (multisampled) {
        glproto::av_glNamedRenderbufferStorageMultisample(wire, renderbuffers_[colour], samples, colour_format,
                                                           edge_width, edge_height);
        glproto::av_glNamedFramebufferRenderbuffer(wire, framebuffers_[draw], gl_color_attachment0, gl_renderbuffer,
                                                    renderbuffers_[colour]);
    }
    if (depth_stencil) {
        const bool stencil = format_.stencil_bits() != 0u;
        glproto::av_glNamedRenderbufferStorageMultisample(wire, renderbuffers_[depth], samples,
                                                           stencil ? gl_depth24_stencil8 : gl_depth_component32f,
                                                           edge_width, edge_height);
        glproto::av_glNamedFramebufferRenderbuffer(wire, framebuffers_[draw],
                                                    stencil ? gl_depth_stencil_attachment : gl_depth_attachment,
                                                    gl_renderbuffer, renderbuffers_[depth]);
    }
    return Status::ok;
}

void BackBufferPresenter::delete_objects(ClientTransport &wire)
{
    AV_SCOPE("BackBufferPresenter::delete_objects");
    const uint32_t names[] = {framebuffers_[draw], framebuffers_[resolve], texture_, renderbuffers_[colour],
                              renderbuffers_[depth]};
    bool           held = false;
    for (const uint32_t name : names) held = held || name != 0u;
    if (held) {
        glproto::av_glDeleteFramebuffers(wire, framebuffers, framebuffers_);
        glproto::av_glDeleteTextures(wire, 1, &texture_);
        glproto::av_glDeleteRenderbuffers(wire, renderbuffers, renderbuffers_);
    }
    forget_objects();
}

void BackBufferPresenter::forget_objects()
{
    AV_SCOPE("BackBufferPresenter::forget_objects");
    framebuffers_[draw] = 0u;
    framebuffers_[resolve] = 0u;
    texture_ = 0u;
    renderbuffers_[colour] = 0u;
    renderbuffers_[depth] = 0u;
}

bool BackBufferPresenter::pack_is_plain(const ClientArrayState &state) const
{
    AV_SCOPE("BackBufferPresenter::pack_is_plain");
    if (state.pixel_buffer_bound(true)) return false;
    const size_t whole = static_cast<size_t>(width_) * height_ * bytes_per_pixel;
    return state.pixel_bytes(gl_bgra, gl_unsigned_byte, static_cast<int32_t>(width_), static_cast<int32_t>(height_),
                             1, true) == whole;
}

void BackBufferPresenter::set_pack(ClientTransport &wire, const ClientArrayState &state, bool plain)
{
    AV_SCOPE("BackBufferPresenter::set_pack");
    constexpr uint32_t names[] = {gl_pack_alignment,   gl_pack_row_length, gl_pack_skip_rows,
                                  gl_pack_skip_pixels, gl_pack_skip_images, gl_pack_image_height};
    glproto::av_glBindBuffer(wire, gl_pixel_pack_buffer, plain ? 0u : state.bound_buffer(gl_pixel_pack_buffer));
    for (const uint32_t name : names) {
        const int32_t neutral = name == gl_pack_alignment ? default_alignment : 0;
        glproto::av_glPixelStorei(wire, name, plain ? neutral : state.pixel_value(name));
    }
}

void BackBufferPresenter::read_back(ClientTransport &wire)
{
    AV_SCOPE("BackBufferPresenter::read_back");
    const TexelLayout pixels(bytes_per_pixel, 1u, 1u);
    const size_t      chunk = wire.room().read_piece(wire);
    icd::RowPieces    pieces(pixels, width_, height_, width_ * bytes_per_pixel, chunk, wire);
    while (pieces.next())
        glproto::av_glGetTextureSubImage(wire, source_texture(), 0, static_cast<GLint>(pieces.left()),
                                          static_cast<GLint>(pieces.top()), 0,
                                          static_cast<GLsizei>(pieces.right() - pieces.left()),
                                          static_cast<GLsizei>(pieces.bottom() - pieces.top()), 1, gl_bgra,
                                          gl_unsigned_byte, static_cast<GLsizei>(pieces.bytes()),
                                          pixels_ + pieces.offset());
}

bool BackBufferPresenter::draw_chained(ClientTransport &wire, GlPresentQueue &loop, uint64_t luid)
{
    AV_SCOPE("BackBufferPresenter::draw_chained");
    if (chain_refused_ || luid == 0u || !loop.start()) return false;
    loop_ = &loop;
    if (!chained_.fits(window_, width_, height_)) {
        settle();
        if (!chained_.open(wire, loop.chains(), window_, luid, width_, height_, format_.srgb())) {
            chain_refused_ = true;
            LogLine(lines_)
                .text("a window's frames cannot be presented as host surfaces (")
                .text(chained_.refusal())
                .text("); they are read back")
                .write();
            return false;
        }
    }
    if (current_ != no_slot) {
        rotate_chained(wire, loop);
        return true;
    }
    copy_chained(wire, loop);
    if (pending_chained_ && !rotation_refused_ && format_.double_buffer()) begin_rotation(wire, loop);
    return true;
}

bool BackBufferPresenter::lost() const
{
    AV_SCOPE("BackBufferPresenter::lost");
    return __atomic_load_n(&undrawn_, __ATOMIC_ACQUIRE) || (channel_ != nullptr && channel_->lost());
}

uint32_t BackBufferPresenter::slot_to_fill(GlPresentQueue &loop, uint32_t slots, uint32_t reserved, bool newest_wins)
{
    AV_SCOPE("BackBufferPresenter::slot_to_fill");
    if (!paced()) return newest_wins ? loop.reclaim_slot(*this, slots, reserved) : loop.free_slot(*this, slots, reserved);
    const uint32_t ready = loop.paced_slot(*this, slots, reserved);
    if (ready != slots) return ready;
    if (channel_ != nullptr) static_cast<void>(channel_->flush());
    return loop.wait_slot(*this, slots, reserved);
}

bool BackBufferPresenter::paced() const
{
    AV_SCOPE("BackBufferPresenter::paced");
    return pacing_ != nullptr && pacing_->blanks() != 0u;
}

void BackBufferPresenter::copy_chained(ClientTransport &wire, GlPresentQueue &loop)
{
    AV_SCOPE("BackBufferPresenter::copy_chained");
    const uint32_t slot = slot_to_fill(loop, ChainedFrames::slot_count, pending_, false);
    if (slot == ChainedFrames::slot_count) return;
    chained_.draw(wire, texture_, slot);
    pending_ = slot;
    pending_chained_ = true;
}

void BackBufferPresenter::begin_rotation(ClientTransport &wire, GlPresentQueue &loop)
{
    AV_SCOPE("BackBufferPresenter::begin_rotation");
    const uint32_t next = slot_to_fill(loop, ChainedFrames::slot_count, pending_, true);
    if (next == ChainedFrames::slot_count) return;
    chained_.attach(wire, sampled_framebuffer(), next);
    if (!chained_.renders_into(wire, sampled_framebuffer())) {
        glproto::av_glNamedFramebufferTexture(wire, sampled_framebuffer(), gl_color_attachment0,
                                              texture_, 0);
        rotation_refused_ = true;
        lines_.write("the host cannot render into a window's shared frames; each frame is copied into one");
        return;
    }
    current_ = next;
}

void BackBufferPresenter::rotate_chained(ClientTransport &wire, GlPresentQueue &loop)
{
    AV_SCOPE("BackBufferPresenter::rotate_chained");
    const uint32_t swapped = current_;
    const bool     ahead = paced();
    if (ahead) chained_.finish(wire);
    const uint32_t next = slot_to_fill(loop, ChainedFrames::slot_count, swapped, true);
    if (next == ChainedFrames::slot_count && ahead) return;
    if (!ahead) chained_.finish(wire);
    pending_ = swapped;
    pending_chained_ = true;
    if (next == ChainedFrames::slot_count) {
        // Nothing may follow this frame, so it is the one to show: the window draws into its own image until a slot is
        // free again.
        glproto::av_glNamedFramebufferTexture(wire, sampled_framebuffer(), gl_color_attachment0, texture_, 0);
        current_ = no_slot;
        return;
    }
    chained_.attach(wire, sampled_framebuffer(), next);
    current_ = next;
}

uint32_t BackBufferPresenter::sampled_framebuffer() const
{
    AV_SCOPE("BackBufferPresenter::sampled_framebuffer");
    return framebuffers_[resolve] != 0u ? framebuffers_[resolve] : framebuffers_[draw];
}

uint32_t BackBufferPresenter::source_texture() const
{
    AV_SCOPE("BackBufferPresenter::source_texture");
    return current_ != no_slot ? chained_.texture(current_) : texture_;
}

bool BackBufferPresenter::queue_read(ClientTransport &wire, const ClientArrayState &state, GlPresentQueue &loop)
{
    AV_SCOPE("BackBufferPresenter::queue_read");
    if (!loop.start() || !reserve_room(wire, loop)) return false;
    const uint32_t slot = slot_to_fill(loop, slot_count, pending_, false);
    if (slot == slot_count) return true;
    const bool plain = pack_is_plain(state);
    if (!plain) set_pack(wire, state, true);
    const size_t frame = frame_bytes();
    glproto::av_glGetTextureSubImage_into_blob(wire, source_texture(), 0, 0, 0, 0, static_cast<GLsizei>(width_),
                                                static_cast<GLsizei>(height_), 1, gl_bgra, gl_unsigned_byte,
                                                static_cast<GLsizei>(frame), room_.offset() + slot * frame);
    if (!plain) set_pack(wire, state, false);
    pending_ = slot;
    return true;
}

bool BackBufferPresenter::reserve_room(ClientTransport &wire, GlPresentQueue &loop)
{
    AV_SCOPE("BackBufferPresenter::reserve_room");
    const size_t wanted = frame_bytes() * slot_count;
    if (room_.held() && room_.bytes() == wanted) return true;
    loop_ = &loop;
    settle();
    give_room_back();
    return room_.open(wire, wanted);
}

void BackBufferPresenter::give_room_back()
{
    AV_SCOPE("BackBufferPresenter::give_room_back");
    room_.close();
}

void BackBufferPresenter::settle() const
{
    AV_SCOPE("BackBufferPresenter::settle");
    if (loop_ != nullptr) loop_->settle(*this);
}

uint8_t *BackBufferPresenter::room_pixels(uint32_t slot) const
{
    AV_SCOPE("BackBufferPresenter::room_pixels");
    return room_.view() + slot * frame_bytes();
}

size_t BackBufferPresenter::frame_bytes() const
{
    AV_SCOPE("BackBufferPresenter::frame_bytes");
    return static_cast<size_t>(width_) * height_ * bytes_per_pixel;
}

size_t BackBufferPresenter::stored_bytes() const
{
    AV_SCOPE("BackBufferPresenter::stored_bytes");
    const size_t width = width_ != 0u ? width_ : 1u;
    const size_t height = height_ != 0u ? height_ : 1u;
    return width * height * bytes_per_pixel;
}

}
