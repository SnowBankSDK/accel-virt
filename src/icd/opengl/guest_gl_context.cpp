#include "icd/opengl/guest_gl_context.hpp"

#include "icd/common/version_text.hpp"

#include "core/platform/block_source.hpp"
#include "core/platform/thread_lock.hpp"
#include "core/support/scope_exit.hpp"
#include "core/support/text_buffer.hpp"
#include "core/log/log_line.hpp"
#include "core/trace/function_scope.hpp"
#include "core/trace/state_writer.hpp"
#include "core/log/keyed_log.hpp"
#include "guest/kmt/kmt.hpp"
#include "guest/transport/guest_connection.hpp"
#include "guest/transport/kmt_transport.hpp"
#include "icd/common/icd_connection.hpp"
#include "icd/opengl/gl_extension_policy.hpp"
#include "proto/client/sync_call_scope.hpp"
#include "proto/context/sub_api.hpp"
#include "proto/submission/command_header.hpp"

#include "proto/generated/glmem/glmem_dispatch_client.h"

#include "gl_dispatch_client.h"

namespace av::glicd {

namespace {

constexpr uint32_t latest_major = 4u;
constexpr uint32_t latest_minor = 6u;
constexpr uint32_t latest_language_minor = 60u;
constexpr uint32_t no_error = 0u;
constexpr uint8_t  debug_context_flag = 1u;

}

GuestGlContext::GuestGlContext(icd::IcdConnection &connection, BlockSource &memory, ThreadLock &send_lock,
                               SliceGroups &groups, KeyedLog &lines, const GlExtensionPolicy &extensions,
                               icd::SharedHandles &handles, int32_t pixel_format,
                               const GlContextOptions &options)
    : memory_(memory), lines_(lines), policy_(extensions),
      pixel_format_(pixel_format),
      options_(options), state_(State::created), owner_(0u), current_dc_(nullptr), been_current_(false), error_(no_error), share_target_(0u), link_(connection), loss_(lines), loss_reported_(false),
      channel_(memory, lines, icd::ChannelShape(SubApi::opengl, ring_order, reply_bytes, staging_bytes, batch_bytes, arena_bytes), send_lock), reported_(), arrays_(memory), vertex_(memory), locations_(memory), queries_(), profile_(), pacing_(), frames_(), timeline_(channel_, send_lock), extensions_(memory), framebuffers_(memory, lines), shadows_(memory), staging_(), slices_(memory, channel_, timeline_, groups, groups.mint(), lines, this), mappings_(memory, shadows_, slices_, groups.lock(), lines), externals_(handles, memory, lines), pinned_(channel_, groups, slices_.group()),
      strings_{},
      debug_((options.flags() & debug_context_flag) != 0u), delivery_(debug_), luid_(0u)
{
    AV_SCOPE("GuestGlContext::GuestGlContext");
}

GuestGlContext::~GuestGlContext()
{
    AV_SCOPE("GuestGlContext::~GuestGlContext");
    teardown();
}

Status GuestGlContext::make()
{
    AV_SCOPE("GuestGlContext::make");
    if (state_ != State::created) return Status::invalid_state;
    if (!asked_for_itself()) return make_once();
    static constexpr struct Rungs {
        GrantedProfile::Rung      rung;
        uint32_t                  major;
        uint32_t                  minor;
        GlContextOptions::Profile profile;
    } ladder[] = {
        {GrantedProfile::Rung::compatibility_46, latest_major, latest_minor, GlContextOptions::Profile::compatibility},
        {GrantedProfile::Rung::host_default, 0u, 0u, GlContextOptions::Profile::none},
        {GrantedProfile::Rung::core_46, latest_major, latest_minor, GlContextOptions::Profile::core},
    };
    Status asked = Status::invalid_parameter;
    for (const Rungs &rung : ladder) {
        options_ = GlContextOptions(static_cast<uint8_t>(rung.major), static_cast<uint8_t>(rung.minor), rung.profile,
                                    options_.flags(), options_.share_context());
        profile_.granted(rung.rung);
        asked = make_once();
        if (asked != Status::invalid_parameter) return asked;
    }
    profile_.granted(GrantedProfile::Rung::none);
    return asked;
}

Status GuestGlContext::make_once()
{
    AV_SCOPE("GuestGlContext::make_once");
    ScopeExit    undo([&] { teardown(); });
    const Status built = build();
    if (built != Status::ok) return built;
    if (!learn()) {
        if (channel_.exhausted()) {
            lines_.write("the host has no session left for the context");
            return Status::no_memory;
        }
        if (channel_.faulted()) {
            lines_.write("the context faulted before the host answered it");
            return Status::no_memory;
        }
        lines_.write("the host refused the context's options");
        return Status::invalid_parameter;
    }
    undo.dismiss();
    state_ = State::made;
    return Status::ok;
}

bool GuestGlContext::asked_for_itself() const
{
    AV_SCOPE("GuestGlContext::asked_for_itself");
    return options_.major() == 0u;
}

GuestGlContext::State GuestGlContext::state() const
{
    AV_SCOPE("GuestGlContext::state");
    return state_;
}
uint32_t              GuestGlContext::owner() const
{
    AV_SCOPE("GuestGlContext::owner");
    return owner_;
}
void                  GuestGlContext::set_owner(uint32_t thread)
{
    AV_SCOPE("GuestGlContext::set_owner");
    owner_ = thread;
}

void *GuestGlContext::current_dc() const
{
    AV_SCOPE("GuestGlContext::current_dc");
    return current_dc_;
}

void GuestGlContext::set_current_dc(void *dc)
{
    AV_SCOPE("GuestGlContext::set_current_dc");
    current_dc_ = dc;
    if (dc != nullptr) been_current_ = true;
}
int32_t               GuestGlContext::pixel_format() const
{
    AV_SCOPE("GuestGlContext::pixel_format");
    return pixel_format_;
}
const GlContextOptions &GuestGlContext::options() const
{
    AV_SCOPE("GuestGlContext::options");
    return options_;
}

uint32_t GuestGlContext::share_name() const
{
    AV_SCOPE("GuestGlContext::share_name");
    return state_ == State::created ? 0u : channel_.transport().ring();
}

Status GuestGlContext::share_after(uint64_t target)
{
    AV_SCOPE("GuestGlContext::share_after");
    if (share_target_ != 0u || been_current_ || state_ == State::lost) return Status::invalid_state;
    if (state_ == State::made) teardown();
    share_target_ = target;
    slices_.stop_placing();
    return Status::ok;
}

uint64_t GuestGlContext::share_target() const
{
    AV_SCOPE("GuestGlContext::share_target");
    return share_target_;
}

Status GuestGlContext::share(uint32_t share_name)
{
    AV_SCOPE("GuestGlContext::share");
    if (state_ != State::created) return Status::invalid_state;
    if (options_.major() == 0u) options_ = GlContextOptions(1u, 0u, GlContextOptions::Profile::none, 0u, 0u);
    options_ = options_.sharing(share_name);
    shadows_.distrust();
    locations_.distrust();
    slices_.stop_placing();
    return Status::ok;
}

BatchMark GuestGlContext::mark() const
{
    AV_SCOPE("GuestGlContext::mark");
    return channel_.opened() ? channel_.transport().newest_mark() : BatchMark();
}

uint64_t GuestGlContext::calls_sent() const
{
    AV_SCOPE("GuestGlContext::calls_sent");
    return channel_.opened() ? channel_.transport().calls_sent() : 0u;
}

void GuestGlContext::flush()
{
    AV_SCOPE("GuestGlContext::flush");
    if (state_ != State::made) return;
    slices_.send_forgets();
    const TransportResult sent = channel_.flush();
    if (sent != TransportResult::ok) lines_.write("the held calls could not be sent");
}

Status GuestGlContext::run_held()
{
    AV_SCOPE("GuestGlContext::run_held");
    if (state_ != State::made) return Status::invalid_state;
    if (channel_.run_held() == Status::ok) return Status::ok;
    lines_.write("the held calls could not be run for another API");
    return Status::invalid_state;
}

uint32_t GuestGlContext::guest_device() const
{
    AV_SCOPE("GuestGlContext::guest_device");
    if (!link_.held()) return 0u;
    return link_.device().device();
}

void GuestGlContext::end_frame()
{
    AV_SCOPE("GuestGlContext::end_frame");
    if (state_ != State::made) return;
    flush();
    slices_.trim();
    uint64_t       frequency = 0u;
    const uint64_t now = link_.device().kmt().performance_counter(frequency);
    const uint64_t behind = frames_.end(timeline_.recording() - 1u, now, frequency, timeline_.completed());
    if (behind != 0u && !timeline_.wait(behind))
        lines_.write("the host never finished an earlier frame; the context is lost");
}

ClientTransport *GuestGlContext::wire()
{
    AV_SCOPE("GuestGlContext::wire");
    if (state_ != State::made) return nullptr;
    if (link_.lost(channel_)) {
        state_ = State::lost;
        loss_.lose(channel_.fault_code());
        static_cast<void>(loss_.refuses("an OpenGL call"));
    }
    if (state_ != State::made) return nullptr;
    if (!debug_.synchronous()) return &channel_.transport();
    delivery_.bind(channel_.transport());
    return &delivery_;
}

void GuestGlContext::send_forgets()
{
    AV_SCOPE("GuestGlContext::send_forgets");
    if (state_ == State::made) slices_.send_forgets();
}

bool GuestGlContext::shareable() const
{
    AV_SCOPE("GuestGlContext::shareable");
    return state_ == State::made && !loss_.lost() && !channel_.lost();
}

ClientArrayState &GuestGlContext::arrays()
{
    AV_SCOPE("GuestGlContext::arrays");
    return arrays_;
}

ClientVertexState &GuestGlContext::vertex()
{
    AV_SCOPE("GuestGlContext::vertex");
    return vertex_;
}

PinnedBuffers &GuestGlContext::pinned()
{
    AV_SCOPE("GuestGlContext::pinned");
    return pinned_;
}
UniformLocations &GuestGlContext::locations()
{
    AV_SCOPE("GuestGlContext::locations");
    return locations_;
}

// Framebuffer bindings exist from GL 3.0; an older host would raise the error a forwarded query raises.
bool GuestGlContext::known_integer(uint32_t pname, int32_t &value) const
{
    AV_SCOPE("GuestGlContext::known_integer");
    if (arrays_.known_pixel_value(pname, value)) return true;
    return profile_.major() >= framebuffer_major && framebuffers_.known_binding(pname, value);
}
QueryShapes      &GuestGlContext::queries()
{
    AV_SCOPE("GuestGlContext::queries");
    return queries_;
}

const GlExtensionList &GuestGlContext::extensions() const
{
    AV_SCOPE("GuestGlContext::extensions");
    return extensions_;
}

MappedBuffers &GuestGlContext::mappings()
{
    AV_SCOPE("GuestGlContext::mappings");
    return mappings_;
}

BufferShadows &GuestGlContext::shadows()
{
    AV_SCOPE("GuestGlContext::shadows");
    return shadows_;
}

SlicedBuffers &GuestGlContext::slices()
{
    AV_SCOPE("GuestGlContext::slices");
    return slices_;
}

void GuestGlContext::read_sliced(uint32_t buffer, intptr_t offset, intptr_t size, void *data)
{
    AV_SCOPE("GuestGlContext::read_sliced");
    const uint32_t error = slices_.read(buffer, offset, size, data);
    if (error != SlicedBuffers::gl_no_error) record(error);
}

void GuestGlContext::write_sliced(uint32_t buffer, intptr_t offset, intptr_t size, const void *data)
{
    AV_SCOPE("GuestGlContext::write_sliced");
    ClientTransport *const transport = wire();
    if (transport == nullptr) return;
    const uint32_t error = slices_.write(*transport, buffer, offset, size, data);
    if (error != SlicedBuffers::gl_no_error) record(error);
}

PixelStagingBuffer &GuestGlContext::staging()
{
    AV_SCOPE("GuestGlContext::staging");
    return staging_;
}

void GuestGlContext::lend()
{
    AV_SCOPE("GuestGlContext::lend");
    shadows_.distrust();
    locations_.distrust();
}

uint32_t GuestGlContext::slice_group() const
{
    AV_SCOPE("GuestGlContext::slice_group");
    return slices_.group();
}

uint32_t GuestGlContext::group_root() const
{
    AV_SCOPE("GuestGlContext::group_root");
    return slices_.group_root();
}

uint32_t GuestGlContext::slices_owned() const
{
    AV_SCOPE("GuestGlContext::slices_owned");
    return slices_.owned();
}

uint32_t GuestGlContext::slices_pinned() const
{
    AV_SCOPE("GuestGlContext::slices_pinned");
    return slices_.pinned();
}

uint32_t GuestGlContext::slices_busy() const
{
    AV_SCOPE("GuestGlContext::slices_busy");
    return slices_.busy();
}

uint32_t GuestGlContext::pins_held() const
{
    AV_SCOPE("GuestGlContext::pins_held");
    return pinned_.held();
}

uint32_t GuestGlContext::slices_deferred() const
{
    AV_SCOPE("GuestGlContext::slices_deferred");
    return slices_.deferred();
}

void GuestGlContext::slices_reclaim()
{
    AV_SCOPE("GuestGlContext::slices_reclaim");
    slices_.reclaim_deferred();
}

GlExternalObjects &GuestGlContext::externals()
{
    AV_SCOPE("GuestGlContext::externals");
    return externals_;
}

WindowFramebuffers &GuestGlContext::framebuffers()
{
    AV_SCOPE("GuestGlContext::framebuffers");
    return framebuffers_;
}

void GuestGlContext::record(uint32_t error)
{
    AV_SCOPE("GuestGlContext::record");
    if (error_ == no_error) error_ = error;
}

uint32_t GuestGlContext::take_error()
{
    AV_SCOPE("GuestGlContext::take_error");
    const uint32_t taken = error_;
    error_ = no_error;
    if (taken != no_error || state_ != State::lost || loss_reported_) return taken;
    loss_reported_ = true;
    return robust() ? gl_context_lost : gl_out_of_memory;
}

bool GuestGlContext::take_host_error(uint32_t &error)
{
    AV_SCOPE("GuestGlContext::take_host_error");
    error = no_error;
    if (!channel_.has_arena()) return false;
    error = take_counted_error(channel_.host_errors());
    return error != no_error;
}

// The host keeps one record of the context's errors, its counts of each (GlErrorWord), which the arena publishes and its
// answer to glGetError carries: whichever brought them, each new error is taken once.
uint32_t GuestGlContext::take_counted_error(uint64_t counts)
{
    AV_SCOPE("GuestGlContext::take_counted_error");
    return reported_.readable(counts) ? reported_.take(counts) : no_error;
}

const char *GuestGlContext::string(uint32_t name) const
{
    AV_SCOPE("GuestGlContext::string");
    if (state_ == State::created) return nullptr;
    for (uint32_t row = 0u; row < strings; row++)
        if (string_names[row] == name) return strings_[row];
    return nullptr;
}

const icd::HostChannel &GuestGlContext::channel() const
{
    AV_SCOPE("GuestGlContext::channel");
    return channel_;
}

icd::HostChannel &GuestGlContext::channel()
{
    AV_SCOPE("GuestGlContext::channel");
    return channel_;
}

icd::PresentPacing &GuestGlContext::pacing()
{
    AV_SCOPE("GuestGlContext::pacing");
    return pacing_;
}

const GrantedProfile &GuestGlContext::profile() const
{
    AV_SCOPE("GuestGlContext::profile");
    return profile_;
}

void GuestGlContext::asking(GrantedProfile::Rung rung)
{
    AV_SCOPE("GuestGlContext::asking");
    profile_.granted(rung);
}

GlDebugMessages &GuestGlContext::debug()
{
    AV_SCOPE("GuestGlContext::debug");
    return debug_;
}

void GuestGlContext::deliver_debug()
{
    AV_SCOPE("GuestGlContext::deliver_debug");
    if (state_ == State::made && debug_.listening()) debug_.deliver(channel_.transport());
}

bool GuestGlContext::robust() const
{
    AV_SCOPE("GuestGlContext::robust");
    const uint8_t both = GlContextOptions::robust_access | GlContextOptions::lose_context_on_reset;
    return (options_.flags() & both) == both;
}

uint32_t GuestGlContext::lost_reset_status() const
{
    AV_SCOPE("GuestGlContext::lost_reset_status");
    if (state_ != State::lost || !robust()) return no_error;
    return loss_.guilty() ? gl_guilty_context_reset : gl_unknown_context_reset;
}

void GuestGlContext::report(StateWriter &writer, uint64_t handle) const
{
    AV_SCOPE("GuestGlContext::report");
    static constexpr const char *const state_names[] = {"created", "made", "lost"};
    writer.open("context", handle);
    writer.text("state", state_names[static_cast<uint32_t>(state_)]);
    writer.number("owner", owner_);
    writer.number("pixel_format", static_cast<uint32_t>(pixel_format_));
    writer.number("major", options_.major());
    writer.number("minor", options_.minor());
    writer.number("profile", static_cast<uint32_t>(options_.profile()));
    writer.number("flags", options_.flags());
    writer.number("share", options_.share_context());
    writer.number("share_target", share_target_);
    writer.number("error", error_);
    writer.number("device", guest_device());
    loss_.report(writer);
    writer.flag("arena", channel_.has_arena());
    writer.text("renderer", state_ == State::created ? "" : strings_[renderer_row]);
    writer.number("extensions", extensions_.count());
    framebuffers_.report(writer);
    mappings_.report(writer);
    slices_.report(writer);
    shadows_.report(writer);
    writer.close();
}

bool GuestGlContext::invariants_hold() const
{
    AV_SCOPE("GuestGlContext::invariants_hold");
    const bool held = state_ != State::created;
    if (held != channel_.opened() || held != link_.held()) return false;
    if (loss_reported_ && state_ != State::lost) return false;
    if (loss_.lost() != (state_ == State::lost) || !loss_.invariants_hold()) return false;
    if (!held && staging_.name() != 0u) return false;
    for (uint32_t row = 0u; row < strings; row++)
        if (strings_[row][string_bytes - 1u] != '\0') return false;
    return arrays_.invariants_hold() && vertex_.invariants_hold() && locations_.invariants_hold() && queries_.invariants_hold() &&
           framebuffers_.invariants_hold() && mappings_.invariants_hold() && slices_.invariants_hold() && shadows_.invariants_hold() &&
           staging_.invariants_hold() && channel_.invariants_hold() && pacing_.invariants_hold();
}

Status GuestGlContext::build()
{
    AV_SCOPE("GuestGlContext::build");
    if (link_.acquire() != Status::ok) {
        lines_.write("the context could not take its device link");
        return Status::not_supported;
    }
    GuestConnection &device = link_.device();
    const Status     opened = channel_.open(device, options_);
    if (opened != Status::ok) LogLine(lines_).text("the context's host channel did not open, status ").number(static_cast<uint32_t>(opened)).write();
    if (opened == Status::invalid_parameter || opened == Status::invalid_state || opened == Status::no_space)
        return opened;
    if (opened != Status::ok) return Status::no_memory;
    if (slices_.enroll() != Status::ok) {
        lines_.write("the context's buffer slices could not be enrolled");
        return Status::no_memory;
    }
    static_cast<void>(pacing_.bind(device.kmt(), lines_, device.adapter(), device.device()));
    if (device.kmt().adapter_luid(device.adapter(), luid_) != Status::ok) luid_ = 0u;
    return Status::ok;
}

uint64_t GuestGlContext::adapter_luid() const
{
    AV_SCOPE("GuestGlContext::adapter_luid");
    return luid_;
}

bool GuestGlContext::learn()
{
    AV_SCOPE("GuestGlContext::learn");
    ClientTransport &wire = channel_.transport();
    for (uint32_t row = 0u; row < strings; row++) {
        size_t length = 0u;
        if (!glproto::av_glGetString(wire, string_names[row], strings_[row], string_bytes - 1u, &length))
            return false;
        strings_[row][length < string_bytes ? length : string_bytes - 1u] = '\0';
    }
    for (uint32_t list = 0u; list < QueryShapes::lists; list++) {
        int32_t length = 0;
        glproto::av_glGetIntegerv(wire, QueryShapes::length_queries[list], &length);
        queries_.learn(static_cast<QueryShapes::List>(list), length);
    }
    int32_t major = 0, minor = 0, mask = 0;
    glproto::av_glGetIntegerv(wire, GrantedProfile::major_query, &major);
    glproto::av_glGetIntegerv(wire, GrantedProfile::minor_query, &minor);
    glproto::av_glGetIntegerv(wire, GrantedProfile::mask_query, &mask);
    profile_.learn(major < 0 ? 0u : static_cast<uint32_t>(major), minor < 0 ? 0u : static_cast<uint32_t>(minor),
                   static_cast<uint32_t>(mask));
    if (profile_.legacy_calls_live()) {
        int32_t depth = 0;
        glproto::av_glGetIntegerv(wire, ClientArrayState::max_depth_query, &depth);
        arrays_.limit_client_depth(depth);
    }
    cap_version(version_row, latest_minor);
    cap_version(shading_row, latest_language_minor);
    policy_.learn(wire, extensions_);
    uint32_t sliced = 0u;
    if (channel_.has_arena() && glmemproto::av_glmem_QueryBufferSlicesGL(wire, &sliced) && sliced == 1u)
        slices_.grant(link_.device().kmt());
    return !channel_.lost();
}

void GuestGlContext::cap_version(uint32_t row, uint32_t most_minor)
{
    AV_SCOPE("GuestGlContext::cap_version");
    icd::VersionText version("", latest_major, most_minor);
    char *const      text = strings_[row];
    const char      *rest = nullptr;
    if (version.read(text, string_bytes, rest) != Status::ok) return;
    char capped[string_bytes];
    version.write(capped, sizeof capped, rest);
    __builtin_memcpy(text, capped, __builtin_strlen(capped) + 1u);
}

void GuestGlContext::teardown()
{
    AV_SCOPE("GuestGlContext::teardown");
    framebuffers_.release(nullptr);
    mappings_.release();
    slices_.release();
    pinned_.release();
    shadows_.forget_all();
    if (state_ == State::made)
        staging_.release(channel_.transport());
    else
        staging_.forget();
    channel_.close(state_ == State::lost);
    pacing_.unbind();
    frames_.forget();
    timeline_.forget();
    link_.release();
    loss_reported_ = false;
    loss_.forget();
    state_ = State::created;
    owner_ = 0u;
    for (auto &row : strings_) row[0] = '\0';
}

}
