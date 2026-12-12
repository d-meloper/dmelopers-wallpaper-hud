#pragma once

#include "../playback_driver.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace hud {

// Owns the shared deadline driver and visible GIF/clock deadlines.
// AnimationState remains with each SceneObject; presentation animation remains
// with ScenePresentation.
class ClockManager {
public:
    ClockManager();
    ~ClockManager();
    ClockManager(const ClockManager&)=delete;
    ClockManager& operator=(const ClockManager&)=delete;

    void bind(HWND window,UINT message) { driver_.bind(window,message); }
    void beginPresentation();
    void refreshWallMinute(ObjectId target,std::int32_t updateMs);
    void markPresented(ObjectId target);
    void endPresentation(bool discardInactive=false);
    void invalidateWallClock();
    bool refreshObject(SceneObject& object,std::chrono::steady_clock::time_point now);
    bool sampleDueWallClocks(std::chrono::steady_clock::time_point now);
    std::shared_ptr<const DecodedImage> displayRaster(std::shared_ptr<const DecodedImage> source,bool rotating,unsigned gridSize);
    std::shared_ptr<const PreparedText> clockTextLayout(ObjectId target,const TextComponent& base,
        bool use24Hour,bool showAmPm,double width,double height,bool fixedSize=false);
    unsigned fps() const { return driver_.fps(); }
    std::uint64_t playbackSetRebuilds() const { return playbackSetRebuilds_; }
    std::optional<std::chrono::steady_clock::time_point> presentationDue() const { return nextPresentationDue_; }
    std::optional<std::chrono::steady_clock::time_point> scheduledDue() const { return driver_.scheduledDue(); }
    std::chrono::steady_clock::duration objectInterval(std::int32_t updateMs) const {
        return driver_.objectInterval(updateMs);
    }
    bool ready(WPARAM generation) const { return driver_.ready(generation); }
    void timerFired(WPARAM generation,std::chrono::steady_clock::time_point now);
    void configure(unsigned fps,bool active);
    void invalidateSet() { setDirty_=true; textLayouts_.clear(); wallClocks_.clear(); }

    template<class OnInactive,class IsPresented>
    bool updatePlaybackSet(std::span<SceneObject> objects,const ObjectGraph& graph,
        SceneCache& cache,const Screen& screen,
        const std::map<ObjectId,std::size_t>& restorePendingRoots,OnInactive&& onInactive,
        IsPresented&& isPresented) {
        const auto& visible=cache.animatedVisible(objects,graph,screen);
        const auto& hierarchy=cache.hierarchy(objects,graph);
        const auto now=std::chrono::steady_clock::now();
        bool changed=false;
        for (auto id:cache.takeActivityChecks()) {
            const auto found=hierarchy.indices.find(id); if (found==hierarchy.indices.end()) continue;
            const auto index=found->second; auto& object=objects[index];
            if (!cache.active(index)) onInactive(id);
            if (!object.basic.image || !object.basic.image->animation) continue;
            auto& animation=*object.basic.image->animation;
            const bool enabled=object.componentEnabled(ComponentType::Image) && object.object.updateMs>=0 &&
                cache.active(index) && cache.hoverOutputVisible(id) &&
                !restorePendingRoots.contains(objects[hierarchy.roots[index]].id) &&
                object.image() && object.image()->animated();
            if (animation.clockActive==enabled) continue;
            // Settle the old active interval once; dormant GIFs do not poll.
            if (animation.clockActive && object.image())
                changed=animation.advanceTo(now,*object.image()) || changed;
            animation.updated=now; animation.clockActive=enabled; setDirty_=true;
        }
        // A zero-opacity presentation can change without a scene-list revision.
        // Keep the GIF's clock active so it catches up once when it reappears.
        const auto presented=[&](std::size_t index) {
            if (restorePendingRoots.contains(objects[hierarchy.roots[index]].id) || !isPresented(index)) return false;
            const auto& object=objects[index];
            return object.componentEnabled(ComponentType::Image) && object.object.updateMs>=0 &&
                object.basic.image->animation->clockActive && !object.basic.image->animation->displayPaused &&
                object.basic.image->playing();
        };
        std::size_t presentedCount=0;
        for (auto index:visible) if (presented(index)) {
            if (presentedCount>=running_.size() || running_[presentedCount]!=index) setDirty_=true;
            ++presentedCount;
        }
        if (presentedCount!=running_.size()) setDirty_=true;
        if (!setDirty_ && listRevision_==cache.listRevision()) return changed;
        ++playbackSetRebuilds_;
        running_.clear();nextGifDue_.reset();
        for (auto index:visible) {
            if (!presented(index)) continue;
            auto& object=objects[index];
            auto& visual=*object.basic.image;
            // Offscreen GIFs catch up only on re-entry or explicit inspection.
            const auto step=driver_.objectInterval(object.object.updateMs);
            auto due=visual.animation->updated+step;
            if (now>=due) {
                changed=visual.animation->advanceTo(now,*visual.image) || changed;
                due=visual.animation->updated+step;
            }
            if (visual.playing()) {
                running_.push_back(index);
                if (!nextGifDue_ || due<*nextGifDue_) nextGifDue_=due;
            }
        }
        listRevision_=cache.listRevision(); setDirty_=false;
        return changed;
    }

    template<class OnInactive>
    bool updatePlaybackSet(std::span<SceneObject> objects,const ObjectGraph& graph,
        SceneCache& cache,const Screen& screen,
        const std::map<ObjectId,std::size_t>& restorePendingRoots,OnInactive&& onInactive) {
        return updatePlaybackSet(objects,graph,cache,screen,restorePendingRoots,
            std::forward<OnInactive>(onInactive),[](std::size_t) { return true; });
    }

    bool advanceAnimations(std::span<SceneObject> objects,const ObjectGraph& graph,
        SceneCache& cache,const Screen& screen,bool includeOffscreen,bool changed);
    void synchronizeDriver(bool closing,bool presentationAnimating,
        std::optional<std::chrono::steady_clock::time_point> externalDue={},
        std::optional<std::chrono::steady_clock::time_point> presentationStartedAt={});

private:
    struct ClockRaster {
        std::weak_ptr<const DecodedImage> source;
        std::weak_ptr<const DecodedImage> image;
        unsigned minute{};
    };
    std::map<std::tuple<const DecodedImage*,bool,unsigned,unsigned>,ClockRaster> clockRasters_;
    struct ClockTextLayout {
        TextComponent base;
        bool use24Hour{},showAmPm{},fixedSize{};
        unsigned minute{};
        double width{},height{};
        std::shared_ptr<const PreparedText> prepared;
    };
    std::map<ObjectId,ClockTextLayout> textLayouts_;
    struct WallClockEntry {
        unsigned minute{};
        std::int32_t updateMs{};
        std::chrono::steady_clock::time_point nextDue{};
        bool sampled{},presented{},sampledThisPresentation{};
    };
    std::map<ObjectId,WallClockEntry> wallClocks_;
    unsigned wallMinute_{};
    PlaybackDriver driver_;
    std::vector<std::size_t> running_;
    std::optional<std::chrono::steady_clock::time_point> nextGifDue_;
    std::optional<std::chrono::steady_clock::time_point> nextPresentationDue_;
    std::optional<std::chrono::steady_clock::time_point> lastTimerWake_;
    std::uint64_t listRevision_{};
    std::uint64_t playbackSetRebuilds_{};
    bool setDirty_{true};
};

}
