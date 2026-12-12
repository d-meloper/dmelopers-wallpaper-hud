#pragma once

#include <chrono>
#include <cmath>
#include <compare>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace hud {

// The scene/component owner supplies a fresh configGeneration when a binding
// is replaced, including removal and recreation of the same object ID. This
// value is not a persisted component field or a frame counter.
struct LoopOwnerKey {
    std::string sceneId;
    std::uint64_t sceneEpoch{},objectId{},configGeneration{},executionGeneration{};
    bool valid() const { return !sceneId.empty() && objectId && configGeneration && executionGeneration; }
    bool operator==(const LoopOwnerKey&) const = default;
    auto operator<=>(const LoopOwnerKey&) const = default;
};

enum class LoopIntent : std::uint8_t { Play,Paused,Stopped };
enum class LoopCommand : std::uint8_t { Start,Pause,Resume,Stop,Restart };
enum class LoopBlocker : std::uint32_t {
    Offscreen=1u<<0,Mode=1u<<1,Host=1u<<2,Power=1u<<3,Device=1u<<4,DisplayPolicy=1u<<5
};
using LoopBlockerMask=std::uint32_t;
inline constexpr LoopBlockerMask allLoopBlockers=(1u<<6)-1;
inline constexpr LoopBlockerMask loopBlockerBit(LoopBlocker reason) { return static_cast<LoopBlockerMask>(reason); }
enum class LoopBackend : std::uint8_t { Cpu,Preparing,Compositor };
enum class LoopExecutionState : std::uint8_t { Unprepared,Preparing,Running,Paused,Stopped,Terminated };

struct LoopPhase {
    double periodMs{},legElapsedMs{};
    bool reverse{};
    double sampleTimeMs() const {
        if (!(periodMs>0)) return 0;
        return reverse?periodMs-legElapsedMs:legElapsedMs;
    }
};

// A preparation attempt is distinct from the playback identity. In particular,
// returning to CPU and retrying on the same device cannot admit the first
// attempt's late result into the second attempt's binding.
struct LoopNativeToken {
    LoopOwnerKey owner;
    std::uint64_t rendererGeneration{},preparationGeneration{};
    bool operator==(const LoopNativeToken&) const = default;
    auto operator<=>(const LoopNativeToken&) const = default;
};

struct LoopSnapshot {
    using Clock=std::chrono::steady_clock;
    LoopOwnerKey owner;
    LoopIntent intent{LoopIntent::Play};
    LoopBlockerMask blockers{};
    LoopBackend backend{LoopBackend::Cpu};
    LoopExecutionState state{LoopExecutionState::Unprepared};
    LoopPhase phase;
    Clock::time_point sampledAt{};
    std::uint64_t rendererGeneration{},preparationGeneration{};
    std::uint64_t rejectedRendererGeneration{};
    bool alternate{},varying{},cpuFrames{};
};

// Loop policy and the active monotonic clock have one owner. No COM object,
// scene object, callback, timer, history, or per-cycle allocation lives here.
// The surrounding effect owns the immutable declaration and samples its
// channels at phase.sampleTimeMs(). Renderer bindings consume a native token.
class AnimationLoopState {
public:
    using Clock=std::chrono::steady_clock;

    // Returns whether configuration/execution changed. An invalid definition
    // invalidates the old execution; available() then reports false. Identity
    // comparison deliberately excludes the caller's executionGeneration.
    bool configure(const LoopOwnerKey& identity,double periodMs,bool alternate,bool varying,Clock::time_point now) {
        if (identity.sceneId.empty() || !identity.objectId || !identity.configGeneration ||
            !std::isfinite(periodMs) || periodMs<0 || exhausted_) return terminate(now);
        const bool same=available_ && identity.sceneId==owner_.sceneId && identity.sceneEpoch==owner_.sceneEpoch &&
            identity.objectId==owner_.objectId && identity.configGeneration==owner_.configGeneration &&
            phase_.periodMs==periodMs && alternate_==alternate && varying_==(varying && periodMs>0);
        if (same) return false;
        // Complete a potentially throwing key copy before changing the live
        // execution. Manual intent and independently owned blockers survive a
        // definition replacement; only its playback phase starts at zero.
        auto next=identity;
        if (!advanceExecution()) return true;
        next.executionGeneration=owner_.executionGeneration;
        owner_=std::move(next);
        phase_={periodMs,0,false};alternate_=alternate;varying_=varying && periodMs>0;
        if (now<anchor_) now=anchor_;
        anchor_=now;available_=everConfigured_=true;terminated_=false;
        detachNative();
        return true;
    }

    bool available() const { return available_; }
    const LoopOwnerKey& owner() const { return owner_; }
    LoopIntent intent() const { return intent_; }
    LoopBlockerMask blockers() const { return blockers_; }
    LoopBackend backend() const { return backend_; }
    LoopPhase phase(Clock::time_point now) const {
        auto result=phase_;
        if (canRun() && now>=anchor_) advancePhase(result,alternate_,milliseconds(now-anchor_));
        return result;
    }
    // Active CPU sampling folds time without copying the string identity or
    // allocating a diagnostic snapshot on every frame.
    LoopPhase sampleClock(Clock::time_point now) {settle(now);return phase_;}

    // Nonzero command generations are per-owner monotonic admission numbers,
    // not persisted state. One high-water mark rejects duplicate/late commands
    // without retaining a command history. A fresh Restart intentionally starts
    // again; a redelivered Restart must carry its original generation.
    bool commandWouldChange(LoopCommand command,std::uint64_t commandGeneration=0) const {
        return classifyCommand(command,commandGeneration).changed;
    }
    bool command(LoopCommand command,Clock::time_point now,std::uint64_t commandGeneration=0) {
        const auto transition=classifyCommand(command,commandGeneration);
        if (!transition.admitted) return false;
        if (commandGeneration) commandGeneration_=commandGeneration;
        if (!transition.changed) return false;
        if (now<anchor_) now=anchor_;
        settle(now);
        if (!advanceExecution()) return true;
        intent_=transition.intent;
        if (transition.reset) {phase_.legElapsedMs=0;phase_.reverse=false;}
        anchor_=now;
        detachNative();
        return true;
    }

    bool setBlocker(LoopBlocker reason,bool blocked,Clock::time_point now) {
        const auto bit=loopBlockerBit(reason);
        if (!bit || (bit&~allLoopBlockers) || (bit&(bit-1))) return false;
        const auto next=blocked?blockers_|bit:blockers_&~bit;
        if (next==blockers_) return false;
        if (now<anchor_) now=anchor_;
        settle(now);
        blockers_=next;anchor_=now;
        if (available_) advanceExecution();
        detachNative();
        return true;
    }

    // Preparation leaves CPU evaluation in charge. Publication is the only
    // operation that transfers the Idle frame reason to the compositor. The
    // caller must detach any old native property binding before CPU submits it.
    std::optional<LoopNativeToken> prepareNative(const LoopOwnerKey& expected,std::uint64_t rendererGeneration,
        Clock::time_point now) {
        if (!canRun() || !varying_ || !rendererGeneration || expected!=owner_ || nativeExhausted_ ||
            (rejectedRendererGeneration_==rendererGeneration && rejectedExecutionGeneration_==owner_.executionGeneration)) return {};
        if ((backend_==LoopBackend::Preparing || backend_==LoopBackend::Compositor) && rendererGeneration_==rendererGeneration)
            return LoopNativeToken{owner_,rendererGeneration_,preparationGeneration_};
        if (preparationGeneration_==std::numeric_limits<std::uint64_t>::max()) {
            nativeExhausted_=true;detachNative();return {};
        }
        // Allocate the result key before publishing preparation ownership.
        LoopNativeToken result{owner_,rendererGeneration,preparationGeneration_+1};
        settle(now);
        ++preparationGeneration_;rendererGeneration_=rendererGeneration;backend_=LoopBackend::Preparing;
        return result;
    }

    bool publishNative(const LoopNativeToken& token,Clock::time_point now) {
        if (!matchesNative(token) || !canRun() || !varying_) return false;
        settle(now);backend_=LoopBackend::Compositor;return true;
    }

    bool returnToCpu(const LoopNativeToken& token,Clock::time_point now) {
        if (!matchesNative(token)) return false;
        settle(now);detachNative();return true;
    }

    // Failure is local to this execution and renderer registry. A repeated
    // full-scene synchronization cannot make it a per-frame preparation loop.
    // A deliberate action/configuration/blocker transition gets a new execution
    // generation; a recreated renderer gets a new registry generation.
    bool rejectNative(const LoopNativeToken& token,Clock::time_point now) {
        if (!matchesNative(token)) return false;
        settle(now);
        rejectedRendererGeneration_=token.rendererGeneration;
        rejectedExecutionGeneration_=owner_.executionGeneration;
        detachNative();return true;
    }

    // Normal lifecycle disposal preserves no running phase or native lease.
    // A surrounding still-existing component may retain only manual intent
    // and blockers; configuring its next visible execution begins at phase 0.
    bool terminate(Clock::time_point now) {
        if (!available_ && terminated_) return false;
        const bool changed=available_ || backend_!=LoopBackend::Cpu;
        if (now<anchor_) now=anchor_;
        settle(now);
        if (available_) advanceExecution();
        available_=false;terminated_=true;varying_=false;phase_={};anchor_=now;detachNative();
        return changed;
    }

    LoopSnapshot snapshot(Clock::time_point now) const {
        const auto currentPhase=phase(now);
        auto state=LoopExecutionState::Unprepared;
        if (!available_) state=(terminated_ || everConfigured_)?LoopExecutionState::Terminated:LoopExecutionState::Unprepared;
        else if (intent_==LoopIntent::Stopped) state=LoopExecutionState::Stopped;
        else if (intent_==LoopIntent::Paused || blockers_) state=LoopExecutionState::Paused;
        else if (backend_==LoopBackend::Preparing) state=LoopExecutionState::Preparing;
        else state=LoopExecutionState::Running;
        return {owner_,intent_,blockers_,backend_,state,currentPhase,now>=anchor_?now:anchor_,
            rendererGeneration_,preparationGeneration_,rejectedRendererGeneration_,alternate_,varying_,needsCpuFrames()};
    }

    bool needsCpuFrames() const { return canRun() && varying_ && backend_!=LoopBackend::Compositor; }

private:
    struct CommandTransition {
        bool admitted{},changed{},reset{};
        LoopIntent intent{LoopIntent::Play};
    };
    CommandTransition classifyCommand(LoopCommand command,std::uint64_t generation) const {
        if (!available_ || static_cast<unsigned>(command)>static_cast<unsigned>(LoopCommand::Restart) ||
            (generation && generation<=commandGeneration_)) return {};
        switch (command) {
        case LoopCommand::Start:return {true,intent_!=LoopIntent::Play,intent_==LoopIntent::Stopped,LoopIntent::Play};
        case LoopCommand::Pause:return {true,intent_==LoopIntent::Play,false,LoopIntent::Paused};
        case LoopCommand::Resume:return {true,intent_==LoopIntent::Paused,false,LoopIntent::Play};
        case LoopCommand::Stop:return {true,intent_!=LoopIntent::Stopped,true,LoopIntent::Stopped};
        case LoopCommand::Restart:return {true,true,true,LoopIntent::Play};
        }
        return {};
    }
    LoopOwnerKey owner_;
    LoopIntent intent_{LoopIntent::Play};
    LoopBlockerMask blockers_{};
    LoopBackend backend_{LoopBackend::Cpu};
    LoopPhase phase_;
    Clock::time_point anchor_{};
    std::uint64_t rendererGeneration_{},preparationGeneration_{},commandGeneration_{};
    std::uint64_t rejectedRendererGeneration_{},rejectedExecutionGeneration_{};
    bool available_{},everConfigured_{},terminated_{},alternate_{},varying_{},exhausted_{},nativeExhausted_{};

    static double milliseconds(Clock::duration duration) {
        return std::chrono::duration<double,std::milli>(duration).count();
    }
    bool canRun() const { return available_ && intent_==LoopIntent::Play && blockers_==0; }
    void detachNative() { backend_=LoopBackend::Cpu;rendererGeneration_=0; }
    bool matchesNative(const LoopNativeToken& token) const {
        return available_ && backend_!=LoopBackend::Cpu && token.owner==owner_ &&
            token.rendererGeneration==rendererGeneration_ && token.preparationGeneration==preparationGeneration_;
    }
    bool advanceExecution() {
        if (owner_.executionGeneration==std::numeric_limits<std::uint64_t>::max()) {
            exhausted_=true;available_=false;terminated_=true;detachNative();return false;
        }
        ++owner_.executionGeneration;return true;
    }
    void settle(Clock::time_point now) {
        if (now<anchor_) return;
        if (canRun()) advancePhase(phase_,alternate_,milliseconds(now-anchor_));
        anchor_=now;
    }
    static void advancePhase(LoopPhase& phase,bool alternate,double deltaMs) {
        const auto period=phase.periodMs;
        if (!(period>0) || !(deltaMs>0) || !std::isfinite(deltaMs)) return;
        // remquo exposes the quotient's low bits without constructing a cycle
        // count or 2*period, both of which can overflow on very long playback.
        int quotient{};
        auto remainder=std::remquo(deltaMs,period,&quotient);
        bool flip=(quotient&1)!=0;
        if (remainder<0) {remainder+=period;flip=!flip;}
        const auto remaining=period-phase.legElapsedMs;
        if (remainder>=remaining) {phase.legElapsedMs=remainder-remaining;flip=!flip;}
        else phase.legElapsedMs+=remainder;
        // Roundoff at an exact boundary belongs to the following leg. Folding
        // every observation keeps stored time bounded by a single period.
        if (phase.legElapsedMs>=period) {phase.legElapsedMs=0;flip=!flip;}
        if (alternate && flip) phase.reverse=!phase.reverse;
        if (!alternate) phase.reverse=false;
    }
};

} // namespace hud
