#pragma once
#include <cstdint>
#include <map>
#include <optional>

namespace hud {
// The target held by the press is independent of UI selection.
class ClickGesture {
public:
    void begin(std::uint64_t id) { target_ = id; }
    bool matches(std::optional<std::uint64_t> hit) const { return target_ && target_ == hit; }
    std::optional<std::uint64_t> release(std::optional<std::uint64_t> hit = {}) {
        const auto result = matches(hit) ? target_ : std::nullopt;
        cancel();
        return result;
    }
    void cancel() { target_.reset(); }
    bool active() const { return target_.has_value(); }
private:
    std::optional<std::uint64_t> target_;
};

class ActivationGate {
public:
    bool begin(std::uint64_t id, std::uint64_t now, unsigned doubleClickMs) {
        if (pending_) return false;
        const auto previous = last_.find(id);
        if (previous != last_.end() && now - previous->second < doubleClickMs) return false;
        last_[id] = now; pending_ = id; return true;
    }
    void finish() { pending_.reset(); }
private:
    std::map<std::uint64_t, std::uint64_t> last_;
    std::optional<std::uint64_t> pending_;
};
}
