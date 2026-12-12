#pragma once
#include "animation_system.hpp"
#include "core/bounds.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include <algorithm>

namespace hud {
// Following owns dependency order and continuous motion. Explicit placement
// bindings follow both axes and fit the source monitor's work area.
// Scale, opacity, hierarchy and display lifetime belong to Presentation.
class HoverFollowXEffect {
public:
    using Clock=ScalarTransition::Clock;
    struct Sample { double x{},target{},control{},y{},targetY{},controlY{};bool enabled{},pending{}; };
    std::uint64_t reset(std::size_t count) {
        const auto growth=channels_.capacity()<count?1u:0u;
        channels_.assign(count,Channel{});
        bindings_.clear();scratch_.clear();tracks_.clear();bindingsValid_=false;dirty_=false;
        return growth;
    }
    const Sample& current(std::size_t index) const { return channels_[index].value; }
    bool running(std::size_t index) const {
        const auto* value=track(channels_[index]);return value && (value->x.running() || value->y.running());
    }
    bool hasTrack(std::size_t index) const { return track(channels_[index])!=nullptr; }
    void shiftDisplayPause(std::size_t index,Clock::time_point pausedAt,Clock::time_point resumedAt) {
        if (auto* value=track(channels_[index])) {
            value->x.shiftDisplayPause(pausedAt,resumedAt);
            value->y.shiftDisplayPause(pausedAt,resumedAt);
        }
    }
    bool advance(std::size_t index,Clock::time_point now) {
        auto* value=track(channels_[index]);
        if (!value || (!value->x.running() && !value->y.running())) return false;
        const auto x=value->x.value(),y=value->y.value();
        value->x.advance(now);value->y.advance(now);
        return value->x.value()!=x || value->y.value()!=y || !running(index);
    }
    void pause(std::size_t index) {
        if (auto* value=track(channels_[index]);value && value->initialized && !value->x.paused()) {
            value->pausedRunning=value->x.running() || value->y.running();value->x.pause();value->y.pause();
        }
    }
    void resetTrack(std::size_t index) {
        if (auto* value=track(channels_[index])) {
            value->x.snap(value->x.value());value->y.snap(value->y.value());value->initialized=value->pausedRunning=false;
        }
    }
    // A paused exit sample survives until semantic binding synchronization.
    // Return whether the shared active list may need to remove this channel.
    bool resetInactive(std::size_t index,bool held) {
        auto& channel=channels_[index];const auto* value=track(channel);
        if (channel.value.enabled || held || (value && value->x.paused())) return false;
        channel.value.x=channel.value.target=channel.value.control=0;channel.value.pending=false;
        channel.value.y=channel.value.targetY=channel.value.controlY=0;
        if (!value || !value->initialized) return false;
        resetTrack(index);return true;
    }

    template<class Access> void synchronize(std::span<const SceneObject> objects,const SceneHierarchy& hierarchy,
        SceneCache& cache,const TransformMap& world,const Screen& screen,Clock::time_point now,Access access) {
        if (!bindingsValid_ || revision_!=cache.hoverBindingRevision()) {
            dirty_=true;
            for (const auto& link:bindings_) {
                channels_[link.receiver].value.enabled=false;access.mark(link.receiver);
            }
            bindings_.clear();scratch_.clear();
            const auto contains=[&](std::size_t root,std::size_t node) {
                return hierarchy.start[root]<=hierarchy.start[node] && hierarchy.start[node]<hierarchy.end[root];
            };
            for (const auto& binding:cache.hoverCallBindings()) {
                if (binding.mode!=HoverDisplayMode::FollowHoveredX || binding.frozenWorld) continue;
                const auto receiver=hierarchy.indices.find(binding.receiver),source=hierarchy.indices.find(binding.source);
                if (receiver==hierarchy.indices.end() || source==hierarchy.indices.end() ||
                    contains(receiver->second,source->second)) continue;
                Binding link;link.receiver=receiver->second;link.source=source->second;
                link.placement=binding.placement;
                scratch_.push_back(link);
            }
            while (!scratch_.empty()) {
                const auto ready=std::find_if(scratch_.begin(),scratch_.end(),[&](const auto& candidate) {
                    return std::none_of(scratch_.begin(),scratch_.end(),[&](const auto& dependency) {
                        return dependency.receiver!=candidate.receiver &&
                            (contains(dependency.receiver,candidate.source) || contains(dependency.receiver,candidate.receiver));
                    });
                });
                if (ready==scratch_.end()) break;
                bindings_.push_back(*ready);scratch_.erase(ready);
            }
            scratch_.clear();
            for (const auto& link:bindings_) {
                auto& channel=channels_[link.receiver];channel.value.enabled=true;access.mark(link.receiver);
                if (!track(channel)) { channel.track=tracks_.size();tracks_.emplace_back(); }
            }
            revision_=cache.hoverBindingRevision();bindingsValid_=true;
        }
        for (auto& link:bindings_) {
            const auto receiver=world.find(objects[link.receiver].id),source=world.find(objects[link.source].id);
            if (receiver==world.end() || source==world.end()) continue;
            const auto own=screen.forMonitor(receiver->second.monitorId),target=screen.forMonitor(source->second.monitorId);
            const auto factor=target.layoutFactor()/own.layoutFactor();
            // The vertical threshold uses the source monitor's Windows DIPs.
            constexpr double verticalFlipToleranceDip=12;
            // A logical-coordinate roundoff at the exact limit must retain the preferred side.
            constexpr double pixelRoundoff=1e-6;
            const auto verticalTolerance=(verticalFlipToleranceDip*target.factor()+pixelRoundoff)/own.layoutFactor();
            const auto origin=(target.pixels.left-own.pixels.left)/own.layoutFactor();
            const auto originY=(own.pixels.bottom-target.pixels.bottom)/own.layoutFactor();
            const auto area=screen.workArea(source->second.monitorId);
            const auto bottomLeft=own.toLogical({static_cast<double>(area.left),static_cast<double>(area.bottom)});
            const auto topRight=own.toLogical({static_cast<double>(area.right),static_cast<double>(area.top)});
            const auto local=cache.hoverDisplayLocalBounds(link.receiver);
            auto localBox=unionBounds(local.plain,local.outlined).value_or(BoundsRect{
                -receiver->second.width/2,-receiver->second.height/2,receiver->second.width/2,receiver->second.height/2});
            if (local.outlined) {
                localBox.left-=local.outlineWidth;localBox.right+=local.outlineWidth;
                localBox.top-=local.outlineWidth;localBox.bottom+=local.outlineWidth;
            }
            auto relative=receiver->second;relative.x=relative.y=0;
            const auto box=transformBounds(localBox,relative);
            const auto gap=link.placement?link.placement->offsetY*receiver->second.scale:0;
            const auto shiftX=link.placement?link.placement->offsetX*receiver->second.scale:0;
            const auto margin=link.placement?link.placement->margin:0;
            if (link.factor!=factor || link.origin!=origin || link.originY!=originY ||
                link.low.x!=bottomLeft.x || link.low.y!=bottomLeft.y ||
                link.high.x!=topRight.x || link.high.y!=topRight.y ||
                link.box!=box || link.localBox!=localBox || link.gap!=gap || link.shiftX!=shiftX || link.margin!=margin ||
                link.verticalTolerance!=verticalTolerance) {
                link.factor=factor;link.origin=origin;link.originY=originY;
                link.low=bottomLeft;link.high=topRight;link.box=box;link.localBox=localBox;
                link.gap=gap;link.shiftX=shiftX;link.margin=margin;link.verticalTolerance=verticalTolerance;
                dirty_=true;access.mark(link.receiver);
            }
            auto* value=track(channels_[link.receiver]);
            if (!value || !access.live(link.receiver)) continue;
            const auto& animation=objects[link.receiver].basic.animation;
            const auto profile=animation && objects[link.receiver].componentEnabled(ComponentType::Animation)?
                animation->value:TransitionProfile{};
            const auto sourceTarget=access.target(link.source);
            const bool newPlacement=link.placement && !link.placement->session->side.has_value();
            if (newPlacement) {
                // Slot layout and hover animation targets are available here,
                // before the tooltip's first visible sample.
                link.placement->session->side=chooseSide(link,sourceTarget);
            }
            const auto goal=position(link,sourceTarget);
            bool retarget=false;
            if (!value->initialized) {
                const auto initial=position(link,access.current(link.source));
                value->x.snap(initial.x);value->y.snap(initial.y);
                value->initialized=true;retarget=true;
            } else if (newPlacement || value->source!=link.source || value->goal.x!=goal.x || value->goal.y!=goal.y ||
                value->profile!=profile || value->x.paused()) {
                const auto reconnect=value->x.running() || value->y.running() || value->pausedRunning;
                if (newPlacement) value->y.snap(position(link,access.current(link.source)).y);
                const auto limitX=value->x.continuityLimit(goal.x,profile,now);
                const auto limitY=value->y.continuityLimit(goal.y,profile,now);
                value->x.moveToContinuous(goal.x,profile,now,limitX,reconnect);
                value->y.moveToContinuous(goal.y,profile,now,limitY,reconnect);
                value->pausedRunning=false;retarget=true;
            }
            value->source=link.source;value->goal=goal;value->profile=profile;
            if (retarget) { dirty_=true;access.mark(link.receiver);access.refresh(link.receiver); }
        }
        for (const auto& binding:cache.hoverCallBindings()) if (binding.frozenWorld) {
            const auto receiver=hierarchy.indices.find(binding.receiver);
            if (receiver!=hierarchy.indices.end()) {
                const auto index=receiver->second;
                if (!channels_[index].value.enabled && !access.held(index) && hasTrack(index)) access.mark(index);
            }
        }
    }
    // Binding synchronization owns the end of the paused re-entry interval.
    void resolveDisabled(std::size_t index,bool unheld) {
        auto& value=channels_[index].value;
        if (value.enabled || !unheld || !hasTrack(index)) return;
        resetTrack(index);value.x=value.target=value.control=0;value.pending=false;
        value.y=value.targetY=value.controlY=0;
    }

    template<class Access> void compose(bool transformChanged,const SceneHierarchy& hierarchy,Access access) {
        if (!transformChanged && !dirty_) return;
        dirty_=false;
        for (const auto& link:bindings_) {
            if (!access.live(link.receiver) || (link.placement && !link.placement->session->side.has_value())) continue;
            auto& sample=channels_[link.receiver].value;
            const auto parent=hierarchy.parents[link.receiver];
            const auto parentScale=parent==SceneHierarchy::none?1:access.scale(parent);
            const auto parentTarget=parent==SceneHierarchy::none?1:access.targetScale(parent);
            const auto parentControl=parent==SceneHierarchy::none?1:access.controlScale(parent);
            if (!(parentScale>0 && parentTarget>0 && parentControl>0)) continue;
            auto* value=track(channels_[link.receiver]);
            const bool interpolating=value && (value->x.running() || value->y.running() || value->x.paused());
            auto desired=interpolating?Point{value->x.value(),value->y.value()}:position(link,access.current(link.source));
            auto desiredTarget=interpolating?Point{value->x.target(),value->y.target()}:position(link,access.target(link.source));
            auto desiredControl=interpolating?Point{value->x.controlPoint(),value->y.controlPoint()}:position(link,access.control(link.source));
            if (interpolating && value->x.paused()) desiredTarget=desiredControl=desired;
            const auto own=access.current(link.receiver),ownTarget=access.target(link.receiver),ownControl=access.control(link.receiver);
            if (link.placement) {
                // Include show/Back scale excursions without moving the stable
                // source-to-bubble gap as the bubble appears and disappears.
                const auto fitSample=[&](Point point,const Object& object) {
                    auto pose=object;pose.x=pose.y=0;
                    const auto bounds=*unionBounds(std::optional(link.box),std::optional(transformBounds(link.localBox,pose)));
                    return fit(link,point,bounds);
                };
                desired=fitSample(desired,own);desiredTarget=fitSample(desiredTarget,ownTarget);
                desiredControl=fitSample(desiredControl,ownControl);
            }
            if (value && !interpolating) { value->x.snap(desired.x);value->y.snap(desired.y); }
            const auto x=sample.x+(desired.x-own.x)/parentScale;
            const auto target=sample.target+(desiredTarget.x-ownTarget.x)/parentTarget;
            const auto control=sample.control+(desiredControl.x-ownControl.x)/parentControl;
            const auto y=link.placement?sample.y+(desired.y-own.y)/parentScale:0;
            const auto targetY=link.placement?sample.targetY+(desiredTarget.y-ownTarget.y)/parentTarget:0;
            const auto controlY=link.placement?sample.controlY+(desiredControl.y-ownControl.y)/parentControl:0;
            const auto pending=running(link.receiver) || (!interpolating && access.pending(link.source));
            if (sample.x!=x || sample.target!=target || sample.control!=control || sample.y!=y ||
                sample.targetY!=targetY || sample.controlY!=controlY || sample.pending!=pending) {
                sample.x=x;sample.target=target;sample.control=control;sample.pending=pending;
                sample.y=y;sample.targetY=targetY;sample.controlY=controlY;
                access.composed(link.receiver);
            }
        }
    }
private:
    struct Channel { Sample value;std::size_t track{SceneHierarchy::none}; };
    struct Binding {
        std::size_t receiver{},source{};double factor{1},origin{},originY{},gap{},shiftX{},margin{};
        double verticalTolerance{};
        Point low,high;BoundsRect box,localBox;
        std::optional<HoverCallPlacement> placement;
    };
    static Point halfSize(const Object& object) {
        const auto radians=std::remainder(object.rotation,360.0)*3.14159265358979323846/180.0;
        const auto cosine=std::abs(std::cos(radians)),sine=std::abs(std::sin(radians));
        return {(object.width*cosine+object.height*sine)*object.scale/2,
            (object.width*sine+object.height*cosine)*object.scale/2};
    }
    static double verticalPosition(const Binding& link,const Object& source,HoverCallSide side) {
        const auto y=link.originY+link.factor*source.y;
        const auto offset=link.factor*halfSize(source).y+std::abs(link.gap);
        return side==HoverCallSide::Above?y+offset-link.box.top:y-offset-link.box.bottom;
    }
    static HoverCallSide chooseSide(const Binding& link,const Object& source) {
        const auto preferred=link.gap<0?HoverCallSide::Below:HoverCallSide::Above;
        const auto y=verticalPosition(link,source,preferred);
        const bool overflow=y+link.box.bottom>link.high.y+link.verticalTolerance ||
            y+link.box.top<link.low.y-link.verticalTolerance;
        if (!overflow) return preferred;
        return preferred==HoverCallSide::Above?HoverCallSide::Below:HoverCallSide::Above;
    }
    static Point position(const Binding& link,const Object& source) {
        Point result{link.origin+link.factor*source.x,0};
        if (!link.placement) return result;
        result.x+=link.shiftX-(link.box.left+link.box.right)/2;
        result.y=verticalPosition(link,source,*link.placement->session->side);
        if (result.x+link.box.right+link.margin>link.high.x || result.x+link.box.left-link.margin<link.low.x)
            result.x-=2*link.shiftX;
        return fit(link,result,link.box);
    }
    static Point fit(const Binding& link,Point origin,BoundsRect bounds) {
        return fitDisplayBounds(origin,bounds,{link.low.x,link.low.y,link.high.x,link.high.y},link.margin);
    }
    struct Track {
        ScalarTransition x,y;TransitionProfile profile;
        std::size_t source{SceneHierarchy::none};Point goal;
        bool initialized{},pausedRunning{};
    };
    const Track* track(const Channel& channel) const {
        return channel.track<tracks_.size()?&tracks_[channel.track]:nullptr;
    }
    Track* track(Channel& channel) { return channel.track<tracks_.size()?&tracks_[channel.track]:nullptr; }
    std::vector<Channel> channels_;
    std::vector<Binding> bindings_,scratch_;
    std::vector<Track> tracks_;
    std::uint64_t revision_{};
    bool bindingsValid_{},dirty_{};
};
}
