#pragma once
#include "object_graph.hpp"
#include "object.hpp"
#include <utility>

namespace hud {
enum class HoverClearReason { Cancel, SurfaceChange };
enum class HoverResume { Recheck, Rearm };

// One pointer hover session owns identity and its native-menu interruption.
// Rendering and hover receivers consume transitions; neither owns another hit ID.
class HoverSession {
public:
    std::optional<ObjectId> current() const { return tracker_.current(); }
    template<class Sink> void update(std::optional<ObjectId> target,Sink&& sink) {
        tracker_.update(target,std::forward<Sink>(sink));
    }
    void forget(ObjectId id) { tracker_.forget(id); }
    template<class Sink> bool forget(ObjectId id,Sink&& sink) {
        if (current()!=id) { tracker_.forget(id);return false; }
        point_.reset();
        tracker_.update(std::nullopt,std::forward<Sink>(sink));
        return true;
    }
    // Scene replacement already releases receivers before resetting identity.
    // Keep the sampled point for the caller's normal scene re-evaluation.
    void reset() {
        tracker_=HoverTracker{};cancelContextMenuHover();
    }
    const std::optional<Point>& point() const { return point_; }
    void setPoint(Point point) { point_=point; }
    void clearPoint() { point_.reset(); }
    bool contextMenuOpen() const { return menuOpen_; }
    bool contextMenuPreservesHover() const { return menuOpen_ && preserveHover_; }
    void setContextMenuOpen(bool open,bool preserveHover=false) {
        menuOpen_=open;preserveHover_=open && preserveHover;
    }
    void cancelContextMenuHover() { preserveHover_=false;resumePending_.reset(); }
    void requestResume(bool withoutPreservedHover=false) {
        if (withoutPreservedHover || contextMenuPreservesHover()) resumePending_=HoverResume::Rearm;
        else resumePending_.reset();
    }
    void requestRecheck() {
        if (!resumePending_) resumePending_=HoverResume::Recheck;
    }
    bool resumePending() const { return resumePending_.has_value(); }
    std::optional<HoverResume> beginResume() {
        if (!resumePending_ || menuOpen_) return {};
        point_.reset();
        return std::exchange(resumePending_,std::nullopt);
    }
    template<class Sink> bool clear(HoverClearReason reason,Sink&& sink) {
        point_.reset();
        if (reason==HoverClearReason::SurfaceChange &&
            (contextMenuPreservesHover() || resumePending_)) return false;
        cancelContextMenuHover();
        const bool changed=current().has_value();
        tracker_.update(std::nullopt,std::forward<Sink>(sink));
        return changed;
    }
private:
    HoverTracker tracker_;
    std::optional<Point> point_;
    std::optional<HoverResume> resumePending_;
    bool menuOpen_{},preserveHover_{};
};
}
