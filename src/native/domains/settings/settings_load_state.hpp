#pragma once
#include <cstdint>
#include <optional>

namespace hud {
// Readiness belongs to the current document, independently of window visibility.
class SettingsLoadState {
public:
    static constexpr std::uint64_t timeoutMs=60'000;

    void start(std::uint64_t nowMs) {
        pending_=true; startedAt_=nowMs;
        navigation_.reset(); navigationComplete_=presented_=false;
        advanceTicket();
    }
    void beginNavigation(std::uint64_t navigationId,std::uint64_t nowMs) {
        // A redirect/restart cannot keep an unfinished preparation alive forever.
        if (!pending_) { pending_=true; startedAt_=nowMs; }
        navigation_=navigationId; navigationComplete_=presented_=false;
        advanceTicket();
    }
    bool navigationCompleted(std::uint64_t navigationId) {
        if (!pending_ || !ownsNavigation(navigationId) || navigationComplete_) return false;
        navigationComplete_=true; settle(); return true;
    }
    bool acknowledge(std::uint64_t documentTicket) {
        if (!pending_ || !navigation_ || documentTicket!=ticket_ || presented_) return false;
        presented_=true; settle(); return true;
    }
    bool ownsNavigation(std::uint64_t navigationId) const {
        return navigation_ && *navigation_==navigationId;
    }
    bool finished() const { return navigationComplete_ && presented_; }
    bool pending() const { return pending_; }
    bool expired(std::uint64_t nowMs) const {
        return pending_ && nowMs-startedAt_>=timeoutMs;
    }
    std::uint64_t remainingMs(std::uint64_t nowMs) const {
        if (!pending_ || expired(nowMs)) return 0;
        return timeoutMs-(nowMs-startedAt_);
    }
    std::uint64_t ticket() const { return ticket_; }
    void reset() {
        pending_=navigationComplete_=presented_=false;
        navigation_.reset(); startedAt_=0; advanceTicket();
    }
private:
    void settle() { if (finished()) pending_=false; }
    void advanceTicket() { if (++ticket_==0) ++ticket_; }
    std::uint64_t startedAt_{},ticket_{};
    std::optional<std::uint64_t> navigation_;
    bool pending_{},navigationComplete_{},presented_{};
};
}
