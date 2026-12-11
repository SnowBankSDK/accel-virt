#ifndef AV_DISPLAY_SHOW_HPP
#define AV_DISPLAY_SHOW_HPP

#include "core/support/status.hpp"
#include "device/abi/av_executor.h"
#include "device/display/display_clock.hpp"
#include "device/host/host.hpp"
#include "device/threading/main_loop_call.hpp"

#include <stdint.h>

namespace av {

struct DisplayShowProbe;

class DisplayShow {
public:
    DisplayShow(Host &host, HostRoutine exporter, void *context, HostRoutine shown, void *shown_context);
    ~DisplayShow();
    DisplayShow(const DisplayShow &) = delete;
    DisplayShow &operator=(const DisplayShow &) = delete;

    static constexpr uint64_t stop_budget_nanoseconds = 2000000000u;

    [[nodiscard]] Status start();
    void                 wake();
    void                 ask(uint32_t head, uint64_t key);
    bool                 take_asked(uint32_t head, uint64_t &key);
    void                 forget();
    uint32_t             generation() const;
    void                 stop();
    void                 run();
    [[nodiscard]] Status hold(uint32_t head, const AvExportedImage &image, uint32_t generation);
    void                 announce();
    bool                 take(uint32_t head, AvExportedImage &image);
    bool                 running() const;
    bool                 abandoned() const;

    bool invariants_hold() const;

private:
    Status keep(uint32_t head, const AvExportedImage &image);
    void   release(uint32_t head);

    Host            &host_;
    HostRoutine      exporter_;
    void            *context_;
    HostRoutine      shown_;
    void            *shown_context_;
    MainLoopCall     shown_call_;
    void            *lock_;
    void            *wake_;
    void            *exited_;
    void            *thread_;
    bool             stopping_;
    bool             abandoned_;
    uint32_t         generation_;
    bool             held_[DisplayClock::heads];
    AvExportedImage  images_[DisplayClock::heads];
    bool             asked_[DisplayClock::heads];
    uint64_t         keys_[DisplayClock::heads];

    friend struct DisplayShowProbe;
};

}

#endif
