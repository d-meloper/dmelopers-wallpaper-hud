#pragma once
#include "animation_system.hpp"
#include "animation_loop_state.hpp"
#include "animation_loop_clip.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <limits>
#include <span>

namespace hud {
// A uniform two-dimensional transform in scene coordinates. Keeping the same
// transform for a rendered object and its descendants also keeps hit testing,
// aliases and retained presentation on the same pose.
struct ObjectAnimationTransform {
    double scale{1},rotation{},x{},y{};
    Point point(Point value) const {
        const auto rotated=rotateScenePoint({value.x*scale,value.y*scale},rotation);
        return {rotated.x+x,rotated.y+y};
    }
    Object apply(Object value) const {
        const auto position=point({value.x,value.y});
        value.x=position.x;value.y=position.y;value.scale*=scale;value.rotation+=rotation;
        return value;
    }
    static ObjectAnimationTransform compose(const ObjectAnimationTransform& outer,const ObjectAnimationTransform& inner) {
        const auto offset=outer.point({inner.x,inner.y});
        return {outer.scale*inner.scale,outer.rotation+inner.rotation,offset.x,offset.y};
    }
    static ObjectAnimationTransform around(Point pivot,double scale,double rotation,Point movement={}) {
        const auto transformed=rotateScenePoint({pivot.x*scale,pivot.y*scale},rotation);
        return {scale,rotation,pivot.x-transformed.x+movement.x,pivot.y-transformed.y+movement.y};
    }
    bool operator==(const ObjectAnimationTransform&) const = default;
};

// This effect owns only configured clips and their numeric channels. It never
// owns scene objects, input sessions, a timer, or retained visual resources.
// Objects without clip declarations allocate no channel owner.
class ObjectAnimationEffect {
public:
    using Clock=ScalarTransition::Clock;
    enum class LayerKind : unsigned { Visibility,Hover,Press,Feedback,MouseFeedback,Idle,Count };
    enum class SampleMode { Current,Target,Control };
    struct Circle { Point center;double radius{}; };
    struct HoverLayoutSample { double scale{1},x{},y{}; };
    std::uint64_t hoverConfigurationRevision() const { return hoverConfigurationRevision_; }

    std::uint64_t reset(std::size_t count) {
        const auto growth=objects_.capacity()<count?1u:0u;
        objects_.clear();objects_.resize(count);return growth;
    }
    std::uint64_t reset(std::span<const SceneObject> objects,Clock::time_point now) {
        std::map<ObjectId,std::unique_ptr<LoopSession>> retained;
        for (auto& owner:objects_) if (owner && owner->loop)
            retained.emplace(owner->loop->objectId,std::move(owner->loop));
        const auto growth=reset(objects.size());
        for (std::size_t index=0;index<objects.size();++index) {
            const auto found=retained.find(objects[index].id);
            const auto& animation=objects[index].basic.animation;
            const auto* clip=animation?animation->clip(AnimationTrigger::Idle):nullptr;
            if (found==retained.end() || !clip || !objects[index].componentEnabled(ComponentType::Animation) ||
                !found->second->definition) continue;
            // A graph rebuild may coincide with an Idle edit. Keep this live
            // object's intent/blockers and let configureIdle replace a changed
            // definition with a fresh config generation and phase.
            objects_[index]=std::make_unique<ObjectState>();
            objects_[index]->loop=std::move(found->second);
            auto& loop=*objects_[index]->loop;
            const auto status=loop.state.snapshot(now);
            if (status.backend!=LoopBackend::Cpu)
                loop.state.returnToCpu({status.owner,status.rendererGeneration,status.preparationGeneration},now);
        }
        retained.clear();
        pruneLoopDefinitions();
        return growth;
    }
    bool setLoopSceneIdentity(std::string_view sceneId,std::uint64_t epoch,Clock::time_point now) {
        if (loopSceneId_==sceneId && loopSceneEpoch_==epoch) return false;
        std::string next(sceneId);
        for (auto& owner:objects_) if (owner) {
            owner->layers[mouseLayer]=Layer{};owner->mousePhase=MousePhase::None;
            owner->layers[static_cast<unsigned>(LayerKind::Press)]=Layer{};
        }
        for (auto& owner:objects_) if (owner && owner->loop) {
            owner->loop->state.terminate(now);owner->loop.reset();
            owner->layers[idleLayer]=Layer{};
        }
        for (auto& entry:loopDefinitions_) entry.reset();
        loopSceneId_=std::move(next);loopSceneEpoch_=epoch;
        return true;
    }
    bool configure(std::size_t index,const AnimationComponent* animation,ObjectId id=0,Clock::time_point now=Clock::now(),
        const HoverFeedbackComponent* feedback=nullptr,bool feedbackEnabled=true,bool standaloneHover=true,
        bool mouseFeedbackEnabled=true) {
        const bool layoutHover=!standaloneHover;
        const bool feedbackScale=feedback && feedbackEnabled && feedback->scaleEnabled;
        const bool mouseFeedback=feedback && feedbackEnabled && mouseFeedbackEnabled &&
            (feedback->pressEnabled || feedback->clickEnabled);
        if ((!animation || animation->clips.empty()) && !feedbackScale && !mouseFeedback && !layoutHover) {
            const auto changed=objects_[index]!=nullptr;objects_[index].reset();pruneLoopDefinitions();return changed;
        }
        auto& owner=objects_[index];
        const auto show=animation?animation->show:TransitionProfile{},release=animation?animation->release:TransitionProfile{};
        const auto showScale=animation?animation->showStartScale:defaultShowStartScale;
        const auto releaseScale=animation?animation->releaseEndScale:defaultReleaseEndScale;
        const auto* source=owner?&(owner->sourceClips?*owner->sourceClips:owner->clips):nullptr;
        const bool sameClips=source && (animation?*source==animation->clips:source->empty());
        const bool sameMouse=owner && (feedback?owner->feedback &&
            owner->feedback->pivotX==feedback->pivotX && owner->feedback->pivotY==feedback->pivotY &&
            owner->feedback->pressEnabled==feedback->pressEnabled && owner->feedback->pressScale==feedback->pressScale &&
            owner->feedback->press==feedback->press && owner->feedback->clickEnabled==feedback->clickEnabled &&
            owner->feedback->clickScale==feedback->clickScale && owner->feedback->clickExpand==feedback->clickExpand &&
            owner->feedback->clickReturn==feedback->clickReturn:!owner->feedback);
        const bool sameFeedback=sameMouse && (feedback?owner->feedback &&
            owner->feedback->scaleEnabled==feedback->scaleEnabled && owner->feedback->scale==feedback->scale &&
            owner->feedback->enter==feedback->enter && owner->feedback->exit==feedback->exit &&
            owner->feedback->pivotX==feedback->pivotX && owner->feedback->pivotY==feedback->pivotY:!owner->feedback);
        if (sameClips && sameFeedback && owner->feedbackEnabled==feedbackScale && owner->layoutHover==layoutHover && owner->mouseEnabled==mouseFeedback && owner->legacyShow==show &&
            owner->legacyRelease==release && owner->legacyShowStartScale==showScale && owner->legacyReleaseEndScale==releaseScale) {
            return configureIdle(*owner,id?id:static_cast<ObjectId>(index+1),animation?animation->clip(AnimationTrigger::Idle):nullptr,now);
        }
        if (!owner) owner=std::make_unique<ObjectState>();
        ++hoverConfigurationRevision_;
        const bool hoverDisabled=owner->feedbackEnabled && !feedbackScale;
        if (owner->layoutHover!=layoutHover) owner->layers[feedbackLayer]=Layer{};
        owner->layoutHover=layoutHover;
        auto clips=animation?animation->clips:std::map<AnimationTrigger,AnimationClip>{};
        if (feedback) for (const auto trigger:{AnimationTrigger::HoverEnter,AnimationTrigger::HoverLeave}) {
            if (auto found=clips.find(trigger);found!=clips.end())
                std::erase_if(found->second.effects,[](const auto& effect){return effect.kind==AnimationEffectKind::Scale;});
        }
        if (mouseFeedback) for (const auto trigger:{AnimationTrigger::PointerDown,AnimationTrigger::PointerUp}) {
            if (auto found=clips.find(trigger);found!=clips.end())
                std::erase_if(found->second.effects,[](const auto& effect){return effect.kind==AnimationEffectKind::Scale;});
        }
        for (unsigned i=0;i<owner->layers.size();++i) if (i!=feedbackLayer && i!=mouseLayer && owner->layers[i].active) {
            auto& layer=owner->layers[i];const auto next=clips.find(layer.trigger);
            if ((owner->clips.contains(layer.trigger) && next==clips.end()) ||
                (next!=clips.end() && !next->second.enabled)) layer=Layer{};
            if ((feedback && i==static_cast<unsigned>(LayerKind::Hover)) ||
                (mouseFeedback && i==static_cast<unsigned>(LayerKind::Press))) {
                layer.values[0]=1;layer.tracks[0].snap(1);
                std::erase_if(layer.clip.effects,[](const auto& effect){return effect.kind==AnimationEffectKind::Scale;});
            }
        }
        owner->sourceClips=feedback && animation?std::optional(animation->clips):std::nullopt;
        owner->clips=std::move(clips);owner->legacyShow=show;owner->legacyRelease=release;
        owner->legacyShowStartScale=showScale;owner->legacyReleaseEndScale=releaseScale;
        owner->feedback=feedback?std::optional(*feedback):std::nullopt;owner->feedbackEnabled=feedbackScale;
        owner->mouseEnabled=mouseFeedback;
        if ((!feedbackScale && !layoutHover) || hoverDisabled) owner->layers[feedbackLayer]=Layer{};
        if (!mouseFeedback) {owner->layers[mouseLayer]=Layer{};owner->mousePhase=MousePhase::None;}
        else if (!sameMouse) {
            switch (owner->mousePhase) {
            case MousePhase::Held:
                startMouse(*owner,feedback->pressEnabled?feedback->pressScale:1,feedback->press,now,MousePhase::Held);break;
            case MousePhase::Expand:
                if (feedback->clickEnabled)
                    startMouse(*owner,feedback->clickScale,feedback->clickExpand,now,MousePhase::Expand);
                else startMouse(*owner,1,mouseRestoreProfile(*feedback),now,MousePhase::Restore);
                break;
            case MousePhase::ClickReturn:
                startMouse(*owner,1,feedback->clickReturn,now,MousePhase::ClickReturn);break;
            case MousePhase::Restore:
                startMouse(*owner,1,mouseRestoreProfile(*feedback),now,MousePhase::Restore);break;
            default:break;
            }
        }
        configureIdle(*owner,id?id:static_cast<ObjectId>(index+1),animation?animation->clip(AnimationTrigger::Idle):nullptr,now);
        // Rebind only when the declarative settings change. Existing samples
        // remain the starting points when the owner restarts an active event.
        owner->configurationChanged=true;
        return true;
    }
    bool configured(std::size_t index,AnimationTrigger trigger) const {
        const auto* value=object(index);
        return value && value->clips.contains(trigger);
    }
    bool interactive(std::size_t index,AnimationTrigger enter,AnimationTrigger leave) const {
        const auto* value=object(index);
        if (!value) return false;
        if (enter==AnimationTrigger::HoverEnter && value->feedbackEnabled) return true;
        if (enter==AnimationTrigger::PointerDown && value->mouseEnabled) return true;
        const auto enabled=[&](AnimationTrigger trigger) {
            const auto found=value->clips.find(trigger);
            return found!=value->clips.end() && found->second.enabled && !found->second.effects.empty();
        };
        return enabled(enter) || enabled(leave);
    }
    bool configurationChanged(std::size_t index) const {
        const auto* value=object(index);return value && value->configurationChanged;
    }
    void acknowledgeConfiguration(std::size_t index) {
        if (auto* value=object(index)) value->configurationChanged=false;
    }
    bool releaseAnimated(std::size_t index) const {
        const auto* value=object(index);
        if (!value) return false;
        const auto found=value->clips.find(AnimationTrigger::Release);
        return found!=value->clips.end()?duration(found->second)>0:value->legacyRelease.animated();
    }
    void setBase(std::size_t index,const Object& base) {
        if (auto* value=object(index)) {
            value->base.x=base.x;value->base.y=base.y;value->base.scale=base.scale;
            value->base.rotation=base.rotation;value->base.width=base.width;value->base.height=base.height;
        }
    }
    void adoptVisibility(std::size_t index,double scale,double opacity) {
        auto* value=object(index);if (!value) return;
        auto& layer=value->layers[0];layer=Layer{};layer.active=true;
        AnimationEffect size;size.kind=AnimationEffectKind::Scale;size.from=size.to=scale;
        AnimationEffect fade;fade.kind=AnimationEffectKind::Opacity;fade.from=fade.to=opacity;
        layer.clip.effects={size,fade};layer.values[0]=scale;layer.values[4]=opacity;
        for (unsigned i=0;i<layer.tracks.size();++i) layer.tracks[i].snap(layer.values[i]);
    }
    HoverLayoutSample hoverLayoutSample(std::size_t index,SampleMode mode=SampleMode::Current) const {
        const auto* value=object(index);
        if (!value || !value->layoutHover || !value->layers[feedbackLayer].active) return {};
        const auto sample=sampled(value->layers[feedbackLayer],mode);
        return {sample[0],sample[1],sample[2]};
    }
    double hoverLayoutScale(std::size_t index,double weight) const {
        const auto* value=object(index);
        return value && value->feedbackEnabled && value->feedback?1+(value->feedback->scale-1)*weight:1;
    }
    bool hoverLayoutScaleEnabled(std::size_t index) const {
        const auto* value=object(index);return value && value->feedbackEnabled;
    }
    TransitionProfile hoverLayoutProfile(std::size_t index,bool entering) const {
        const auto* value=object(index);
        return value && value->feedback?(entering?value->feedback->enter:value->feedback->exit):TransitionProfile{};
    }
    bool hoverLayoutEntering(std::size_t index) const {
        const auto* value=object(index);return !value || value->layoutEntering;
    }
    bool hoverLayoutProfileMatches(std::size_t index,TransitionProfile profile) const {
        const auto* value=object(index);return value && value->layoutProfile==profile;
    }
    bool hoverLayoutRunning(std::size_t index) const {
        const auto* value=object(index);return value && value->layoutHover && value->layers[feedbackLayer].running();
    }
    double hoverLayoutContinuity(std::size_t index,HoverLayoutSample target,TransitionProfile profile,Clock::time_point now) {
        auto* value=object(index);if (!value || !value->layoutHover) return 1;
        auto& tracks=value->layers[feedbackLayer].tracks;
        return std::min({tracks[0].continuityLimit(target.scale,profile,now),
            tracks[1].continuityLimit(target.x,profile,now),tracks[2].continuityLimit(target.y,profile,now)});
    }
    bool moveHoverLayout(std::size_t index,HoverLayoutSample target,TransitionProfile profile,Clock::time_point now,
        double velocityScale,bool reconnect,bool entering) {
        auto* value=object(index);if (!value || !value->layoutHover) return false;
        auto& layer=value->layers[feedbackLayer];
        const auto before=layer.values;
        const bool changed=layer.tracks[0].target()!=target.scale || layer.tracks[1].target()!=target.x ||
            layer.tracks[2].target()!=target.y;
        if (!layer.active && target.scale==1 && target.x==0 && target.y==0) return false;
        value->layoutProfile=profile;value->layoutEntering=entering;
        layer.active=true;layer.waiting=layer.looping=false;
        layer.tracks[0].moveToContinuous(target.scale,profile,now,velocityScale,reconnect);
        layer.tracks[1].moveToContinuous(target.x,profile,now,velocityScale,reconnect);
        layer.tracks[2].moveToContinuous(target.y,profile,now,velocityScale,reconnect);
        for (unsigned channel=0;channel<3;++channel) layer.values[channel]=layer.tracks[channel].value();
        return changed || before!=layer.values;
    }
    bool running(std::size_t index) const {
        const auto* value=object(index);if (!value) return false;
        for (unsigned i=0;i<value->layers.size();++i)
            if (i==idleLayer?(value->loop && value->loop->visible && value->loop->state.needsCpuFrames()):value->layers[i].running()) return true;
        return false;
    }
    bool releaseFinished(std::size_t index) const {
        const auto* value=object(index);return !value || !value->layers[0].running();
    }
    bool transformed(std::size_t index) const {
        const auto* value=object(index);if (!value) return false;
        for (const auto& layer:value->layers)
            if (layer.values[0]!=1 || layer.values[1]!=0 || layer.values[2]!=0 || layer.values[3]!=0 || layer.running()) return true;
        return false;
    }
    bool mouseFeedbackActive(std::size_t index) const {
        const auto* value=object(index);return value && value->layers[mouseLayer].active;
    }
    void shiftDisplayPause(std::size_t index,Clock::time_point pausedAt,Clock::time_point resumedAt) {
        auto* value=object(index);if (!value) return;
        for (unsigned i=0;i<idleLayer;++i) {
            auto& layer=value->layers[i];
            for (auto& track:layer.tracks) track.shiftDisplayPause(pausedAt,resumedAt);
            if (layer.waiting) layer.deadline+=resumedAt-(std::max)(pausedAt,layer.started);
        }
    }
    bool advance(std::size_t index,Clock::time_point now) {
        auto* value=object(index);if (!value) return false;
        bool changed=false;
        for (unsigned i=0;i<value->layers.size();++i) {
            auto& layer=value->layers[i];
            if (i==idleLayer) {
                if (!value->loop || !value->loop->visible || !value->loop->state.needsCpuFrames()) continue;
                const auto before=layer.values;refreshIdle(*value,now);
                changed=changed || before!=layer.values;
                continue;
            }
            if (!layer.running()) continue;
            const auto before=layer.values;const auto wasRunning=layer.running();
            for (unsigned channel=0;channel<layer.tracks.size();++channel)
                layer.values[channel]=layer.tracks[channel].advance(now);
            if (layer.waiting && now>=layer.deadline) layer.waiting=false;
            clamp(layer.values);
            if (i==mouseLayer && value->mousePhase==MousePhase::Expand && !layer.running()) {
                const auto end=layer.deadline;
                startMouse(*value,1,value->feedback->clickReturn,end,MousePhase::ClickReturn);
                for (unsigned channel=0;channel<layer.tracks.size();++channel)
                    layer.values[channel]=layer.tracks[channel].advance(now);
                clamp(layer.values);
            }
            if (i==mouseLayer && (value->mousePhase==MousePhase::Restore || value->mousePhase==MousePhase::ClickReturn) && !layer.running()) {
                layer=Layer{};value->mousePhase=MousePhase::None;
            }
            changed=changed || before!=layer.values || wasRunning!=layer.running();
        }
        return changed;
    }
    void show(std::size_t index,Clock::time_point now,bool restart) {
        auto* value=object(index);if (!value) return;
        if (restart) {
            for (unsigned i=0;i<idleLayer;++i) value->layers[i]=Layer{};
            value->mousePhase=MousePhase::None;
        }
        if (value->clips.contains(AnimationTrigger::Show)) start(index,AnimationTrigger::Show,now,restart);
        else {
            AnimationClip clip;
            AnimationEffect size;size.kind=AnimationEffectKind::Scale;size.from=value->legacyShowStartScale;size.to=1;size.transition=value->legacyShow;
            AnimationEffect fade;fade.kind=AnimationEffectKind::Opacity;fade.from=0;fade.to=1;fade.transition=value->legacyShow;
            clip.effects={size,fade};appendReturns(clip,value->layers[0].clip);
            startLayer(value->layers[0],std::move(clip),AnimationTrigger::Show,now,restart,value->base);
        }
        ensureIdle(index,now);
        value->configurationChanged=false;
    }
    void ensureIdle(std::size_t index,Clock::time_point now) {
        auto* value=object(index);if (!value) return;
        if (!value->loop || !value->loop->definition || !value->loop->definition->clip.enabled || value->loop->definition->clip.effects.empty()) {
            value->layers[idleLayer]=Layer{};return;
        }
        auto& loop=*value->loop;loop.visible=true;
        if (!loop.state.available()) configureLoopState(loop,now);
        refreshIdle(*value,now);
    }
    void start(std::size_t index,AnimationTrigger trigger,Clock::time_point now,bool restart=false) {
        auto* value=object(index);if (!value) return;
        if (trigger==AnimationTrigger::HoverEnter) startFeedback(*value,true,now);
        if (trigger==AnimationTrigger::Idle) {
            ensureIdle(index,now);
            if (restart && value->loop) {
                value->loop->state.command(LoopCommand::Restart,now);refreshIdle(*value,now);
            }
            return;
        }
        advance(index,now);
        auto& layer=value->layers[static_cast<unsigned>(layerKind(trigger))];
        const auto found=value->clips.find(trigger);
        if (found==value->clips.end()) {
            if (trigger==AnimationTrigger::Release) {
                AnimationClip clip;
                AnimationEffect size;size.kind=AnimationEffectKind::Scale;size.from=layer.values[0];
                size.to=std::min(size.from,value->legacyReleaseEndScale);size.transition=value->legacyRelease;
                AnimationEffect fade;fade.kind=AnimationEffectKind::Opacity;fade.from=layer.values[4];fade.to=0;fade.transition=value->legacyRelease;
                clip.effects={size,fade};startLayer(layer,std::move(clip),trigger,now,false,value->base);
            }
            return;
        }
        AnimationClip clip=found->second;
        // Filtering the mouse-owned Scale can leave a scale-only Up empty.
        // Its paired movement/rotation/opacity still return as before.
        if (trigger==AnimationTrigger::PointerUp && value->mouseEnabled && clip.enabled && clip.effects.empty() &&
            value->sourceClips && value->sourceClips->contains(trigger) && !value->sourceClips->at(trigger).effects.empty()) {
            for (const auto& previous:layer.clip.effects) if (previous.enabled) {
                auto restore=previous;restore.to=identity(restore.kind);restore.toY=0;
                clip.effects.push_back(restore);
            }
        }
        // A paired transition returns channels omitted from the exit clip to
        // identity instead of leaving a stale movement/rotation behind.
        if (trigger==AnimationTrigger::HoverLeave || trigger==AnimationTrigger::PointerUp || trigger==AnimationTrigger::Show)
            appendReturns(clip,layer.clip);
        startLayer(layer,std::move(clip),trigger,now,restart,value->base);
    }
    void leave(std::size_t index,AnimationTrigger trigger,Clock::time_point now,bool immediate=false,bool explicitClip=true) {
        auto* value=object(index);if (!value) return;
        if (trigger==AnimationTrigger::HoverLeave && !value->layoutHover) {
            if (immediate) value->layers[feedbackLayer]=Layer{};
            else startFeedback(*value,false,now);
        }
        auto& layer=value->layers[static_cast<unsigned>(layerKind(trigger))];
        if (immediate) { layer=Layer{};return; }
        if (explicitClip && value->clips.contains(trigger)) { start(index,trigger,now);return; }
        if (!layer.active) return;
        auto restore=layer.clip;
        for (auto& effect:restore.effects) {
            effect.to=identity(effect.kind);effect.toY=0;
        }
        startLayer(layer,std::move(restore),trigger,now,false,value->base);
    }
    void pointerDown(std::size_t index,Clock::time_point now) {
        start(index,AnimationTrigger::PointerDown,now);
        auto* value=object(index);if (!value || !value->mouseEnabled) return;
        const auto& feedback=*value->feedback;
        startMouse(*value,feedback.pressEnabled?feedback.pressScale:1,feedback.press,now,MousePhase::Held);
    }
    void pointerUp(std::size_t index,Clock::time_point now,bool click,bool explicitClip=true) {
        advance(index,now);
        leave(index,AnimationTrigger::PointerUp,now,false,explicitClip);
        auto* value=object(index);if (!value || !value->mouseEnabled) return;
        const auto& feedback=*value->feedback;
        if (click && feedback.clickEnabled)
            startMouse(*value,feedback.clickScale,feedback.clickExpand,now,MousePhase::Expand);
        else startMouse(*value,1,mouseRestoreProfile(feedback),now,MousePhase::Restore);
    }
    void freeze(std::size_t index,bool keepVisibility,Clock::time_point now=Clock::now()) {
        auto* value=object(index);if (!value) return;
        value->layers[mouseLayer]=Layer{};value->mousePhase=MousePhase::None;
        if (value->loop && value->loop->visible) {
            refreshIdle(*value,now);value->loop->state.terminate(now);value->loop->visible=false;
        }
        for (unsigned i=0;i<value->layers.size();++i) {
            if (i==0 && keepVisibility) continue;
            auto& layer=value->layers[i];layer.looping=layer.waiting=false;
            for (unsigned channel=0;channel<layer.tracks.size();++channel) layer.tracks[channel].snap(layer.values[channel]);
        }
    }
    void close(std::size_t index,bool preserveLoop=false,Clock::time_point now=Clock::now()) {
        if (auto* value=object(index)) {
            value->mousePhase=MousePhase::None;
            for (unsigned i=0;i<value->layers.size();++i) if (!preserveLoop || i!=idleLayer) value->layers[i]=Layer{};
            if (value->loop) {
                if (preserveLoop) refreshIdle(*value,now);
                else {value->loop->state.terminate(now);value->loop->visible=false;}
            }
        }
        pruneLoopDefinitions();
    }
    double opacity(std::size_t index,bool includeIdle=true) const {
        const auto* value=object(index);if (!value) return 1;
        double opacity=1;for (unsigned i=0;i<value->layers.size();++i)
            if (includeIdle || i!=idleLayer) opacity*=value->layers[i].values[4];
        return std::clamp(opacity,0.0,1.0);
    }
    std::optional<LoopSnapshot> loopStatus(std::size_t index,Clock::time_point now) const {
        const auto* value=object(index);
        if (!value || !value->loop || !value->loop->state.owner().valid()) return {};
        return value->loop->state.snapshot(now);
    }
    std::shared_ptr<const AnimationClip> loopClip(std::size_t index) const {
        const auto* value=object(index);
        if (!value || !value->loop || !value->loop->definition) return {};
        const auto& definition=value->loop->definition;
        return {definition,&definition->clip};
    }
    std::shared_ptr<const AnimationLoopClip> loopCompiledOpacity(std::size_t index) const {
        const auto* value=object(index);
        return value && value->loop && value->loop->definition?value->loop->definition->opacity->compiled():nullptr;
    }
    LoopBlockerMask loopLocalBlockers(std::size_t index) const {
        const auto* value=object(index);return value && value->loop?value->loop->localBlockers:0;
    }
    double loopOpacity(std::size_t index,Clock::time_point now) const {
        const auto* value=object(index);
        if (!value || !value->loop) return 1;
        const auto& loop=*value->loop;
        if (!loop.visible || !loop.state.available()) return value->layers[idleLayer].values[4];
        if (loop.state.intent()==LoopIntent::Stopped || (loop.state.blockers()&loopBlockerBit(LoopBlocker::Mode))) return 1;
        return sampleLoopValues(loop.definition->clip,loop.state.phase(now).sampleTimeMs())[4];
    }
    bool loopControlWouldChange(std::size_t index,const LoopOwnerKey& expected,LoopCommand command,std::uint64_t generation) const {
        const auto* value=object(index);
        return value && value->loop && value->loop->state.owner()==expected && value->loop->state.commandWouldChange(command,generation);
    }
    bool loopControl(std::size_t index,const LoopOwnerKey& expected,LoopCommand command,std::uint64_t generation,Clock::time_point now) {
        auto* value=object(index);
        if (!value || !value->loop || value->loop->state.owner()!=expected) return false;
        const bool changed=value->loop->state.command(command,now,generation);
        if (changed) refreshIdle(*value,now);
        return changed;
    }
    bool setLoopBlocker(LoopBlocker reason,bool blocked,Clock::time_point now) {
        const auto bit=loopBlockerBit(reason);
        if (!bit || (bit&~allLoopBlockers) || (bit&(bit-1))) return false;
        const auto next=blocked?loopBlockers_|bit:loopBlockers_&~bit;
        if (next==loopBlockers_) return false;
        loopBlockers_=next;
        for (auto& value:objects_) if (value && value->loop) {
            value->loop->state.setBlocker(reason,((loopBlockers_|value->loop->localBlockers)&bit)!=0,now);
            refreshIdle(*value,now);
        }
        return true;
    }
    bool setLoopBlocker(std::size_t index,LoopBlocker reason,bool blocked,Clock::time_point now) {
        auto* value=object(index);if (!value || !value->loop) return false;
        const auto bit=loopBlockerBit(reason);
        if (!bit || (bit&~allLoopBlockers) || (bit&(bit-1))) return false;
        auto& loop=*value->loop;
        const auto next=blocked?loop.localBlockers|bit:loop.localBlockers&~bit;
        if (next==loop.localBlockers) return false;
        loop.localBlockers=next;
        const auto changed=loop.state.setBlocker(reason,((loopBlockers_|loop.localBlockers)&bit)!=0,now);
        refreshIdle(*value,now);return changed;
    }
    std::optional<LoopNativeToken> prepareLoopNative(std::size_t index,const LoopOwnerKey& expected,
        std::uint64_t rendererGeneration,Clock::time_point now) {
        auto* value=object(index);if (!value || !value->loop || !value->loop->visible) return {};
        return value->loop->state.prepareNative(expected,rendererGeneration,now);
    }
    bool publishLoopNative(std::size_t index,const LoopNativeToken& token,Clock::time_point now) {
        auto* value=object(index);if (!value || !value->loop) return false;
        const auto changed=value->loop->state.publishNative(token,now);
        if (changed) refreshIdle(*value,now);
        return changed;
    }
    bool returnLoopCpu(std::size_t index,const LoopNativeToken& token,Clock::time_point now,bool rejected=false) {
        auto* value=object(index);if (!value || !value->loop) return false;
        const auto changed=rejected?value->loop->state.rejectNative(token,now):value->loop->state.returnToCpu(token,now);
        if (changed) refreshIdle(*value,now);
        return changed;
    }
    ObjectAnimationTransform transform(std::size_t index,const Object& base,SampleMode mode,bool input=false) const {
        const auto* value=object(index);if (!value) return {};
        ObjectAnimationTransform result;
        // Lifecycle is the outer envelope. Interaction never restarts the
        // ambient clock and each layer has at most one value per property.
        constexpr std::array order{feedbackLayer,1u,2u,mouseLayer,0u};
        for (const auto slot:order) {
            if ((input && slot==mouseLayer) || (slot==feedbackLayer && value->layoutHover)) continue;
            const auto& layer=value->layers[slot];if (!layer.active) continue;
            const auto sample=sampled(layer,mode);
            const auto anchor=pivot(base,layer.clip);
            const auto movement=rotateScenePoint({sample[1]*base.scale,sample[2]*base.scale},base.rotation);
            result=ObjectAnimationTransform::compose(
                ObjectAnimationTransform::around(anchor,std::max(0.0,sample[0]),sample[3],movement),result);
        }
        return result;
    }
    Circle bound(std::size_t index,const Object& base,Circle circle,bool input=false) const {
        const auto* value=object(index);if (!value) return circle;
        constexpr std::array order{feedbackLayer,1u,2u,mouseLayer,0u};
        for (const auto slot:order) {
            if ((input && slot==mouseLayer) || (slot==feedbackLayer && value->layoutHover)) continue;
            const auto& layer=value->layers[slot];if (!layer.active) continue;
            if (!layer.running()) {
                const auto anchor=pivot(base,layer.clip);
                const auto& sample=layer.values;
                const auto movement=rotateScenePoint({sample[1]*base.scale,sample[2]*base.scale},base.rotation);
                const auto matrix=ObjectAnimationTransform::around(anchor,std::max(0.0,sample[0]),sample[3],movement);
                circle.center=matrix.point(circle.center);circle.radius*=matrix.scale;continue;
            }
            auto scale=std::max(1.0,layer.values[0]);double moveX=std::abs(layer.values[1]),moveY=std::abs(layer.values[2]);
            for (const auto& effect:layer.clip.effects) if (effect.enabled) {
                const auto excursion=[](double from,double to) {
                    return std::max(std::abs(from),std::abs(to))+std::abs(to-from)*AnimationSystem::backOvershoot;
                };
                if (effect.kind==AnimationEffectKind::Scale) scale=std::max(scale,excursion(effect.from,effect.to));
                if (effect.kind==AnimationEffectKind::Move) {
                    moveX=std::max(moveX,excursion(effect.from,effect.to));
                    moveY=std::max(moveY,excursion(effect.fromY,effect.toY));
                }
            }
            const auto anchor=pivot(base,layer.clip);
            circle.radius=scale*(std::hypot(circle.center.x-anchor.x,circle.center.y-anchor.y)+circle.radius)+
                std::hypot(moveX,moveY)*base.scale;
            circle.center=anchor;
        }
        return circle;
    }
private:
    std::uint64_t hoverConfigurationRevision_{};
    using Values=std::array<double,5>;
    static constexpr Values neutral{1,0,0,0,1};
    static constexpr unsigned feedbackLayer=static_cast<unsigned>(LayerKind::Feedback);
    static constexpr unsigned mouseLayer=static_cast<unsigned>(LayerKind::MouseFeedback);
    static constexpr unsigned idleLayer=static_cast<unsigned>(LayerKind::Idle);
    enum class MousePhase { None,Held,Expand,ClickReturn,Restore };
    struct Layer {
        AnimationClip clip;
        AnimationTrigger trigger{AnimationTrigger::Show};
        std::array<ScalarTransition,5> tracks;
        Values values=neutral;
        Clock::time_point deadline{};
        Clock::time_point started{};
        double period{};
        bool active{},looping{},waiting{};
        Layer() { for (unsigned i=0;i<tracks.size();++i) tracks[i].snap(neutral[i]); }
        bool running() const {
            if (looping || waiting) return true;
            for (const auto& track:tracks) if (track.running()) return true;
            return false;
        }
    };
    struct OpacityCompileKey {
        unsigned compilerVersion{AnimationLoopClip::compilerVersion};
        bool valid{},enabled{};
        AnimationRepeat repeat{AnimationRepeat::Restart};
        std::array<AnimationEffect,4> effects;
        unsigned count{};
        bool operator==(const OpacityCompileKey&) const = default;
    };
    static OpacityCompileKey opacityCompileKey(const AnimationClip& clip) {
        OpacityCompileKey key;key.valid=clip.valid();key.enabled=clip.enabled;key.repeat=clip.repeat;
        // Full declaration validation still gates reuse, including invalid
        // disabled rows or pivots. Valid inactive values are not curve math.
        if (!key.valid || !key.enabled) return key;
        for (const auto& effect:clip.effects) if (effect.enabled) key.effects[key.count++]=effect;
        std::sort(key.effects.begin(),key.effects.begin()+key.count,[](const auto& left,const auto& right) {
            return static_cast<unsigned>(left.kind)<static_cast<unsigned>(right.kind);
        });
        return key;
    }
    struct OpacityCompileMemo {
        const OpacityCompileKey key;
        // Lazy preparation runs on the Presentation thread. Renderer consumers
        // receive only the resulting immutable mathematical descriptor.
        mutable bool prepared{};
        mutable std::shared_ptr<const AnimationLoopClip> result;
        explicit OpacityCompileMemo(OpacityCompileKey value):key(std::move(value)) {}
        std::shared_ptr<const AnimationLoopClip> compiled() const {
            if (!prepared) {
                std::shared_ptr<const AnimationLoopClip> next;
                if (key.valid && key.enabled) {
                    AnimationClip declaration;declaration.repeat=key.repeat;
                    declaration.effects.assign(key.effects.begin(),key.effects.begin()+key.count);
                    next=prepareOpacityLoopClip(declaration);
                }
                // Only a normally returned mathematical result is memoized.
                // Allocation failure leaves this unprepared for a later event;
                // device/visual/admission failures never enter this owner.
                result=std::move(next);prepared=true;
            }
            return result;
        }
    };
    struct LoopDefinition {
        AnimationClip clip;
        std::shared_ptr<const OpacityCompileMemo> opacity;
        LoopDefinition(const AnimationClip& value,std::shared_ptr<const OpacityCompileMemo> memo)
            :clip(value),opacity(std::move(memo)) {}
    };
    struct LoopSession {
        AnimationLoopState state;
        std::shared_ptr<const LoopDefinition> definition;
        ObjectId objectId{};
        std::uint64_t configGeneration{},layerGeneration{};
        LoopBlockerMask localBlockers{};
        bool visible{};
    };
    struct ObjectState {
        std::map<AnimationTrigger,AnimationClip> clips;
        std::optional<std::map<AnimationTrigger,AnimationClip>> sourceClips;
        std::optional<HoverFeedbackComponent> feedback;
        bool feedbackEnabled{},mouseEnabled{},layoutHover{},layoutEntering{true};
        TransitionProfile layoutProfile;
        MousePhase mousePhase{MousePhase::None};
        std::array<Layer,static_cast<unsigned>(LayerKind::Count)> layers;
        Object base;
        TransitionProfile legacyShow,legacyRelease;
        double legacyShowStartScale{defaultShowStartScale},legacyReleaseEndScale{defaultReleaseEndScale};
        bool configurationChanged{};
        std::unique_ptr<LoopSession> loop;
    };
    ObjectState* object(std::size_t index) { return index<objects_.size()?objects_[index].get():nullptr; }
    const ObjectState* object(std::size_t index) const { return index<objects_.size()?objects_[index].get():nullptr; }
    static TransitionProfile mouseRestoreProfile(const HoverFeedbackComponent& feedback) {
        auto profile=feedback.press;profile.delayMs=0;return profile;
    }
    static void startMouse(ObjectState& owner,double target,TransitionProfile profile,Clock::time_point now,MousePhase phase) {
        AnimationClip clip;
        clip.pivotX=owner.feedback->pivotX;clip.pivotY=owner.feedback->pivotY;
        AnimationEffect effect;effect.kind=AnimationEffectKind::Scale;effect.from=1;effect.to=target;
        effect.transition=profile;clip.effects.push_back(effect);
        auto& layer=owner.layers[mouseLayer];
        startLayer(layer,std::move(clip),AnimationTrigger::PointerUp,now,false,owner.base);
        owner.mousePhase=phase;
        if (phase==MousePhase::Expand) {
            const auto maximum=std::chrono::duration<double,std::milli>(Clock::time_point::max()-now).count();
            layer.deadline=now+std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double,std::milli>(std::min(layer.period,maximum/2)));
            layer.waiting=true;
        } else if ((phase==MousePhase::Restore || phase==MousePhase::ClickReturn) && !layer.running()) {
            layer=Layer{};owner.mousePhase=MousePhase::None;
        }
    }
    static void startFeedback(ObjectState& owner,bool entered,Clock::time_point now) {
        if (!owner.feedbackEnabled || !owner.feedback || owner.layoutHover) return;
        const auto& feedback=*owner.feedback;
        const auto target=entered?feedback.scale:1;
        const auto profile=entered?feedback.enter:feedback.exit;
        const auto trigger=entered?AnimationTrigger::HoverEnter:AnimationTrigger::HoverLeave;
        auto& layer=owner.layers[feedbackLayer];
        auto& scale=layer.tracks[0];
        // Start a changed hover phase from the current pose with its authored easing.
        // Keeping the old phase's velocity can keep moving away from the new target.
        if (layer.trigger==trigger && scale.running() && profile.delayMs==0 && profile.durationMs>0 &&
            layer.clip.effects.size()==1 &&
            layer.clip.pivotX==feedback.pivotX && layer.clip.pivotY==feedback.pivotY) {
            const auto velocityScale=scale.continuityLimit(target,profile,now);
            layer.values[0]=scale.moveToContinuous(target,profile,now,velocityScale,scale.running());
            auto& effect=layer.clip.effects.front();
            effect.to=target;effect.transition=profile;
            return;
        }
        AnimationClip clip;clip.pivotX=feedback.pivotX;clip.pivotY=feedback.pivotY;
        AnimationEffect effect;effect.kind=AnimationEffectKind::Scale;
        effect.from=entered?1:feedback.scale;effect.to=target;
        effect.transition=profile;clip.effects.push_back(effect);
        startLayer(layer,std::move(clip),trigger,now,false,owner.base);
    }
    static double identity(AnimationEffectKind kind) {
        return kind==AnimationEffectKind::Scale || kind==AnimationEffectKind::Opacity?1.0:0.0;
    }
    static LayerKind layerKind(AnimationTrigger trigger) {
        switch (trigger) {
        case AnimationTrigger::HoverEnter:case AnimationTrigger::HoverLeave:return LayerKind::Hover;
        case AnimationTrigger::PointerDown:case AnimationTrigger::PointerUp:return LayerKind::Press;
        case AnimationTrigger::Idle:return LayerKind::Idle;
        default:return LayerKind::Visibility;
        }
    }
    static unsigned channel(AnimationEffectKind kind) {
        switch (kind) {
        case AnimationEffectKind::Move:return 1;
        case AnimationEffectKind::Rotate:return 3;
        case AnimationEffectKind::Opacity:return 4;
        default:return 0;
        }
    }
    static double duration(const AnimationClip& clip) {
        double result=0;if (!clip.enabled) return result;
        for (const auto& effect:clip.effects) if (effect.enabled && effect.transition.animated())
            result=std::max(result,effect.transition.delayMs+effect.transition.durationMs);
        return result;
    }
    static std::uint64_t mintLoopConfigGeneration() {
        // No newly allocated ObjectState or Presentation may reproduce an
        // earlier binding even if its scene/object/component values match.
        static std::atomic<std::uint64_t> serial{};
        auto current=serial.load(std::memory_order_relaxed);
        while (current!=std::numeric_limits<std::uint64_t>::max())
            if (serial.compare_exchange_weak(current,current+1,std::memory_order_relaxed)) return current+1;
        return 0;
    }
    void pruneLoopDefinitions() {
        for (auto& entry:loopDefinitions_) if (entry.expired()) entry.reset();
    }
    std::shared_ptr<const LoopDefinition> shareLoopDefinition(const AnimationClip& clip) {
        pruneLoopDefinitions();
        const auto key=opacityCompileKey(clip);
        std::shared_ptr<const OpacityCompileMemo> memo;
        for (const auto& entry:loopDefinitions_) if (auto existing=entry.lock()) {
            if (existing->clip==clip) return existing;
            if (!memo && existing->opacity->key==key) memo=existing->opacity;
        }
        if (!memo) memo=std::make_shared<const OpacityCompileMemo>(key);
        // Keep the declaration allocation separate from shared_ptr's control
        // block: a remaining weak bookkeeping entry cannot retain its payload
        // allocation after the final actual consumer releases it.
        std::shared_ptr<const LoopDefinition> definition(std::make_unique<const LoopDefinition>(clip,std::move(memo)));
        for (auto& entry:loopDefinitions_) if (entry.expired()) {entry=definition;break;}
        return definition;
    }
    static bool loopVaries(const AnimationClip& clip,double period) {
        if (!(period>0) || !std::isfinite(period)) return false;
        return std::any_of(clip.effects.begin(),clip.effects.end(),[&](const auto& effect) {
            if (!effect.enabled || !effect.transition.animated() ||
                (effect.from==effect.to && (effect.kind!=AnimationEffectKind::Move || effect.fromY==effect.toY))) return false;
            return clip.repeat!=AnimationRepeat::Restart || effect.transition.durationMs>0 || effect.transition.delayMs<period;
        });
    }
    void configureLoopState(LoopSession& loop,Clock::time_point now) {
        for (unsigned bit=1;bit<=loopBlockerBit(LoopBlocker::DisplayPolicy);bit<<=1)
            loop.state.setBlocker(static_cast<LoopBlocker>(bit),((loopBlockers_|loop.localBlockers)&bit)!=0,now);
        const auto period=duration(loop.definition->clip);
        loop.state.configure({loopSceneId_,loopSceneEpoch_,loop.objectId,loop.configGeneration,0},period,
            loop.definition->clip.repeat==AnimationRepeat::Alternate,loopVaries(loop.definition->clip,period),now);
    }
    bool configureIdle(ObjectState& owner,ObjectId id,const AnimationClip* clip,Clock::time_point now) {
        if (!clip) {
            if (!owner.loop) return false;
            owner.loop->state.terminate(now);owner.loop.reset();owner.layers[idleLayer]=Layer{};pruneLoopDefinitions();return true;
        }
        if (owner.loop && owner.loop->objectId==id && owner.loop->definition && owner.loop->definition->clip==*clip) return false;
        auto definition=shareLoopDefinition(*clip);
        const auto generation=mintLoopConfigGeneration();
        if (!owner.loop) owner.loop=std::make_unique<LoopSession>();
        auto& loop=*owner.loop;
        loop.definition=std::move(definition);loop.objectId=id;loop.configGeneration=generation;
        configureLoopState(loop,now);
        if (!loop.visible || !clip->enabled || clip->effects.empty() || !clip->valid()) loop.state.terminate(now);
        refreshIdle(owner,now);
        return true;
    }
    static Values sampleLoopValues(const AnimationClip& clip,double time) {
        Values values=neutral;
        if (!clip.enabled) return values;
        for (const auto& effect:clip.effects) if (effect.enabled) {
            const auto& style=effect.transition;
            const auto progress=!style.animated()?1.0:time<style.delayMs?0.0:
                AnimationSystem::progress(time-style.delayMs,style.durationMs);
            const auto eased=AnimationSystem::eased(style.ease,progress);
            const auto first=channel(effect.kind);
            values[first]=AnimationSystem::interpolate(effect.from,effect.to,eased);
            if (effect.kind==AnimationEffectKind::Move)
                values[2]=AnimationSystem::interpolate(effect.fromY,effect.toY,eased);
        }
        clamp(values);return values;
    }
    static void refreshIdle(ObjectState& owner,Clock::time_point now) {
        auto& layer=owner.layers[idleLayer];
        if (!owner.loop) {layer=Layer{};return;}
        auto& loop=*owner.loop;
        // Release owns its last visible pose after execution disposal.
        if (!loop.visible) return;
        if (!loop.definition || !loop.definition->clip.enabled || loop.definition->clip.effects.empty() || !loop.state.available()) {
            layer=Layer{};return;
        }
        if (loop.state.intent()==LoopIntent::Stopped || (loop.state.blockers()&loopBlockerBit(LoopBlocker::Mode))) {
            layer=Layer{};return;
        }
        const auto phase=loop.state.sampleClock(now);
        if (loop.layerGeneration!=loop.configGeneration || layer.clip.effects.empty()) {
            layer.clip=loop.definition->clip;loop.layerGeneration=loop.configGeneration;
        }
        layer.trigger=AnimationTrigger::Idle;layer.active=true;layer.waiting=false;
        layer.period=phase.periodMs;layer.looping=loop.state.needsCpuFrames();
        layer.values=sampleLoopValues(loop.definition->clip,phase.sampleTimeMs());
        for (unsigned i=0;i<layer.tracks.size();++i) layer.tracks[i].snap(layer.values[i]);
    }
    static void clamp(Values& values) {
        values[0]=std::max(0.0,values[0]);values[4]=std::clamp(values[4],0.0,1.0);
    }
    static Point pivot(const Object& base,const AnimationClip& clip) {
        const auto offset=rotateScenePoint({(double(clip.pivotX)-1)*base.width*base.scale/2,
            (1-double(clip.pivotY))*base.height*base.scale/2},base.rotation);
        return {base.x+offset.x,base.y+offset.y};
    }
    static void appendReturns(AnimationClip& clip,const AnimationClip& previous) {
        if (!clip.enabled || clip.effects.empty()) return;
        for (const auto& effect:previous.effects) if (effect.enabled &&
            std::none_of(clip.effects.begin(),clip.effects.end(),[&](const auto& next) { return next.kind==effect.kind; })) {
            auto restore=effect;restore.to=identity(effect.kind);restore.toY=0;clip.effects.push_back(restore);
        }
    }
    static void startLayer(Layer& layer,AnimationClip clip,AnimationTrigger trigger,Clock::time_point now,bool restart,const Object& base) {
        if (!clip.enabled || clip.effects.empty()) { layer=Layer{};return; }
        const auto wasActive=layer.active;
        if (wasActive && !restart && !layer.looping) {
            for (unsigned i=0;i<layer.tracks.size();++i) layer.values[i]=layer.tracks[i].advance(now);
            clamp(layer.values);
            // Changing a phase's pivot changes its coordinate basis. Adopt
            // the old matrix into that basis before retargeting any channel.
            const auto oldPivot=pivot(base,layer.clip),nextPivot=pivot(base,clip);
            const auto oldMove=rotateScenePoint({layer.values[1]*base.scale,layer.values[2]*base.scale},base.rotation);
            const auto before=ObjectAnimationTransform::around(oldPivot,layer.values[0],layer.values[3],oldMove);
            const auto after=ObjectAnimationTransform::around(nextPivot,layer.values[0],layer.values[3]);
            const auto movement=unrotateScenePoint({before.x-after.x,before.y-after.y},base.rotation);
            if (base.scale>0) { layer.values[1]=movement.x/base.scale;layer.values[2]=movement.y/base.scale; }
            if (trigger!=AnimationTrigger::Release && (layer.values[1]!=0 || layer.values[2]!=0) &&
                std::none_of(clip.effects.begin(),clip.effects.end(),[](const auto& effect) { return effect.kind==AnimationEffectKind::Move; })) {
                AnimationEffect move;move.kind=AnimationEffectKind::Move;move.from=layer.values[1];move.to=0;
                move.fromY=layer.values[2];move.toY=0;move.transition=clip.effects.front().transition;
                clip.effects.push_back(move);
            }
            for (unsigned i=0;i<layer.tracks.size();++i) layer.tracks[i].snap(layer.values[i]);
        }
        layer.clip=std::move(clip);layer.trigger=trigger;layer.looping=layer.waiting=false;layer.active=true;
        layer.period=duration(layer.clip);
        std::array<bool,5> used{};
        for (const auto& effect:layer.clip.effects) if (effect.enabled) {
            const auto first=channel(effect.kind);
            const auto begin=[&](unsigned target,double from,double to) {
                auto& track=layer.tracks[target];
                if (restart || !wasActive) track.snap(from);else track.advance(now);
                track.moveTo(to,effect.transition,now);layer.values[target]=track.value();used[target]=true;
            };
            begin(first,effect.from,effect.to);
            if (effect.kind==AnimationEffectKind::Move) begin(2,effect.fromY,effect.toY);
        }
        for (unsigned i=0;i<used.size();++i) if (!used[i]) {
            const auto held=wasActive && !restart && trigger==AnimationTrigger::Release?layer.values[i]:neutral[i];
            layer.tracks[i].snap(held);layer.values[i]=held;
        }
        clamp(layer.values);
        // A move-only exit still owns its complete declared display duration.
        if (trigger==AnimationTrigger::Release && layer.period>0) {
            layer.waiting=true;
            const auto maximum=std::chrono::duration<double,std::milli>(Clock::time_point::max()-now).count();
            layer.deadline=now+std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double,std::milli>(std::min(layer.period,maximum/2)));
        }
        layer.started=now;
    }
    static Values sampled(const Layer& layer,SampleMode mode) {
        if (mode==SampleMode::Current) return layer.values;
        Values result=neutral;
        if (!layer.looping) {
            for (unsigned i=0;i<result.size();++i)
                result[i]=mode==SampleMode::Target?layer.tracks[i].target():layer.tracks[i].controlPoint();
        } else {
            for (const auto& effect:layer.clip.effects) if (effect.enabled) {
                const auto first=channel(effect.kind);
                result[first]=effect.to;
                if (effect.kind==AnimationEffectKind::Move) result[2]=effect.toY;
            }
        }
        clamp(result);return result;
    }
    std::vector<std::unique_ptr<ObjectState>> objects_;
    // Exactly 32 weak entries plus their fixed control blocks. Only current
    // declaration owners pin clips and mathematical memos; weak bookkeeping
    // cannot retain clip/vector/compiled backing after their final consumer.
    std::array<std::weak_ptr<const LoopDefinition>,32> loopDefinitions_;
    std::string loopSceneId_{"presentation"};
    std::uint64_t loopSceneEpoch_{};
    LoopBlockerMask loopBlockers_{};
};
}
