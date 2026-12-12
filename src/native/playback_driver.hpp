#pragma once

#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include "core/playback.hpp"

namespace hud {

// One project-wide one-shot deadline. The Windows wait pool posts at most one
// pending timing message, including inside native file/confirmation dialogs.
class PlaybackDriver {
public:
    using Clock = std::chrono::steady_clock;
    PlaybackDriver() {
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                       TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (!timer_ && GetLastError() == ERROR_INVALID_PARAMETER)
            timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (!timer_) throw HRESULT_FROM_WIN32(GetLastError());
        wait_ = CreateThreadpoolWait(wake, this, nullptr);
        if (!wait_) { const auto error = GetLastError(); CloseHandle(timer_); throw HRESULT_FROM_WIN32(error); }
    }
    ~PlaybackDriver() {
        stopWait();
        CloseThreadpoolWait(wait_);
        CloseHandle(timer_);
    }
    PlaybackDriver(const PlaybackDriver&) = delete;
    PlaybackDriver& operator=(const PlaybackDriver&) = delete;
    HANDLE handle() const { return timer_; }
    unsigned fps() const { return settings_.framesPerSecond; }
    bool active() const { return active_; }
    std::optional<Clock::time_point> scheduledDue() const { return active_?std::optional(next_):std::nullopt; }
    void bind(HWND window, UINT message) { window_ = window; message_ = message; }
    bool ready(WPARAM generation) const { return active_ && generation == generation_; }
    void setFps(unsigned fps) {
        if (!PlaybackSettings::valid(fps)) throw E_INVALIDARG;
        settings_.framesPerSecond=fps;
    }
    Clock::duration frameInterval() const { return interval(); }
    Clock::duration objectInterval(std::int32_t updateMs) const {
        return std::max(interval(),std::chrono::duration_cast<Clock::duration>(
            std::chrono::milliseconds(std::max<std::int32_t>(0,updateMs))));
    }
    void scheduleAt(std::optional<Clock::time_point> next) {
        if (active_==next.has_value() && (!next || next_==*next)) return;
        stopWait();
        ++generation_;
        active_=next.has_value();
        if (!next) return;
        next_=*next;
        arm();
    }
    void consumed(WPARAM generation) {
        if (ready(generation)) active_=false;
    }
    void configure(unsigned fps, bool active) {
        if (!PlaybackSettings::valid(fps)) throw E_INVALIDARG;
        if (active_ == active && fps == settings_.framesPerSecond) return;
        stopWait();
        ++generation_;
        settings_.framesPerSecond = fps;
        active_ = active;
        if (!active) return;
        next_ = Clock::now() + interval();
        arm();
    }
    void scheduleNext() {
        if (!active_) return;
        const auto now = Clock::now();
        const auto step = interval();
        next_ += step;
        if (next_ <= now) next_ += step * ((now - next_) / step + 1);
        arm();
    }
private:
    static void CALLBACK wake(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT) {
        const auto self = static_cast<PlaybackDriver*>(context);
        PostMessageW(self->window_, self->message_, self->generation_, 0);
    }
    void stopWait() {
        SetThreadpoolWait(wait_, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(wait_, TRUE);
        CancelWaitableTimer(timer_);
    }
    Clock::duration interval() const {
        return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / fps()));
    }
    void arm() {
        const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(next_ - Clock::now()).count();
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(1, remaining / 100);
        if (!SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
            throw HRESULT_FROM_WIN32(GetLastError());
        if (window_) SetThreadpoolWait(wait_, timer_, nullptr);
    }
    HANDLE timer_{};
    PTP_WAIT wait_{};
    HWND window_{};
    UINT message_{};
    UINT_PTR generation_{};
    PlaybackSettings settings_;
    bool active_{};
    Clock::time_point next_{};
};

} // namespace hud
