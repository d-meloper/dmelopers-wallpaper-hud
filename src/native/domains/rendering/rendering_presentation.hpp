#pragma once
#include "rendering_system.hpp"
#include "native/domains/animation/animation_system.hpp"
#include "slot_hover_layout.hpp"
#include "native/domains/animation/hover_follow_x_effect.hpp"
#include "native/domains/animation/object_animation_effect.hpp"
#include "native/domains/scene/object_group_geometry.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include "native/domains/scene/slot_group_scene.hpp"
#include "core/object_sorting.hpp"
#include <chrono>
#include <cmath>
#include <utility>

namespace hud {
// The controller retains visual resources/content; this engine retains only
// numeric poses, clip state and the presentation/input lifetime of a subtree.
class RenderingSystem::Presentation {
public:
    using Clock=std::chrono::steady_clock;
    enum class PointerRelease { Click,Outside,Drag,Cancel };
    struct Changes {
        bool opacity{},transform{},lifetime{},appearance{},inputGeometry{};
        explicit operator bool() const { return opacity || transform || lifetime || appearance || inputGeometry; }
    };
    struct Counters {
        std::uint64_t trackVisits{},composedVisits{},lifetimeVisits{},hierarchyRebuilds{},storageGrowths{};
    };
    struct Pose {
        double x{},y{},scale{1},rotation{},width{},height{};
        bool operator==(const Pose&) const = default;
    };
    void clear() { *this=Presentation{}; }
    void invalidate() { dirty_=true;hoverLayout_.invalidate(); }
    bool animating() const { return !running_.empty(); }
    bool hasTransforms() const { return transformedCount_!=0; }
    bool usesTransforms() const { return animating() || hasTransforms(); }
    bool hasRetainedPresentation() const { return retainedCount_!=0; }
    std::span<const std::size_t> ordered() const { return order_; }
    bool present(std::size_t index) const { return index<states_.size() && states_[index].present; }
    bool inputEnabled(std::size_t index) const { return index<states_.size() && states_[index].inputEnabled; }
    bool held(std::size_t index) const { return index<states_.size() && states_[index].held; }
    std::optional<bool> outlineOverride(std::size_t index) const {
        if (!objectAnimationsEnabled_ || index>=states_.size() || !states_[index].feedbackOutline ||
            hoveredOutline_!=index || !states_[index].inputEnabled) return {};
        return true;
    }
    bool releaseCapable(std::size_t index) const { return index<states_.size() && states_[index].releaseCapable; }
    bool releasing(std::size_t index) const { return index<states_.size() && states_[index].releasing; }
    float opacity(std::size_t index) const { return states_[index].composedOpacity; }
    float localOpacity(std::size_t index) const { return static_cast<float>(states_[index].opacity*objectAnimations_.opacity(index)); }
    double localScale(std::size_t index) const { return states_[index].localScale; }
    const Pose& pose(std::size_t index) const { return states_[index].pose; }
    const Changes& changes() const { return changes_; }
    std::span<const std::size_t> changedIndices() const { return changed_; }
    std::span<const std::size_t> newlyHeldIndices() const { return newlyHeld_; }
    void clearChanges() {
        for (const auto index:changed_) states_[index].changedQueued=false;
        for (const auto index:newlyHeld_) states_[index].heldQueued=false;
        changed_.clear();newlyHeld_.clear();changes_={};
    }
    Changes takeChanges() { const auto result=changes_;clearChanges();return result; }
    const Counters& counters() const { return counters_; }
    void resetCounters() { counters_={}; }
    std::span<const ObjectId> finishedReleases() const { return finished_; }
    void clearFinishedReleases() {
        for (const auto index:finishedIndices_) {
            states_[index].finishedQueued=false;states_[index].finishedSlot=SceneHierarchy::none;
        }
        finished_.clear();finishedIndices_.clear();
    }
    std::span<const ObjectId> retiredPresentations() const { return retired_; }
    void clearRetiredPresentations() { retired_.clear(); }

    Object transform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].matrix.apply(std::move(world));
    }
    // Alias sources consume only their own presentation delta.
    Object localTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].localMatrix.apply(std::move(world));
    }
    Object localTargetTransform(std::size_t index,Object world) const {
        if (states_[index].held) return localTransform(index,std::move(world));
        return states_[index].localTargetMatrix.apply(std::move(world));
    }
    Object targetTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].targetMatrix.apply(std::move(world));
    }
    Object controlTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].controlMatrix.apply(std::move(world));
    }
    // Decorative mouse feedback never changes the input surface. Ancestor
    // deltas use the same policy, including aliases that consume local poses.
    Object inputTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].inputMatrix.apply(std::move(world));
    }
    Object inputLocalTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].inputLocalMatrix.apply(std::move(world));
    }
    Object inputTargetTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].inputTargetMatrix.apply(std::move(world));
    }
    Object inputControlTransform(std::size_t index,Object world) const {
        if (states_[index].held) applyPose(states_[index].pose,world);
        return states_[index].inputControlMatrix.apply(std::move(world));
    }
    bool usesBaseInput(std::size_t index) const {
        return index<states_.size() && !states_[index].held && states_[index].inputMatrix==ObjectAnimationTransform{};
    }
    bool transformed(std::size_t index) const {
        const auto& s=states_[index];return s.held || s.pendingTransform || s.matrix!=ObjectAnimationTransform{};
    }
    bool localTransformed(std::size_t index) const {
        const auto& s=states_[index];
        // Grid centering can move a cell without running any of its own tracks.
        if (s.held || s.localMatrix!=ObjectAnimationTransform{} || s.localTargetMatrix!=ObjectAnimationTransform{} ||
            s.localScale!=1 || objectAnimations_.transformed(index) || hoverX_.running(index)) return true;
        const auto parent=hierarchy_.parents[index];
        return s.controlMatrix!=(parent==SceneHierarchy::none?ObjectAnimationTransform{}:states_[parent].controlMatrix);
    }
    // A conservative circle includes all pivots, rotation arcs, loop endpoints
    // and Back excursions. It reserves native visual coverage, never hit areas.
    ObjectAnimationEffect::Circle animationCoverage(std::size_t index,Object base,bool input=false) const {
        ObjectAnimationEffect::Circle circle{{base.x,base.y},std::hypot(base.width,base.height)*base.scale/2};
        for (auto node=index;node!=SceneHierarchy::none;node=hierarchy_.parents[node]) {
            const auto& state=states_[node];
            const auto legacy=[&](ObjectAnimationEffect::SampleMode mode) {
                const auto show=mode==ObjectAnimationEffect::SampleMode::Current?state.localScale:
                    mode==ObjectAnimationEffect::SampleMode::Target?state.scaleTrack.target():std::max(0.0,state.scaleTrack.controlPoint());
                const auto row=hoverLayoutSample(node,mode);
                const auto offset=localOffset(state,show,row.x,row.y);
                return ObjectAnimationTransform{show*row.scale,0,offset.x,offset.y};
            };
            const auto current=legacy(ObjectAnimationEffect::SampleMode::Current);
            const auto target=legacy(ObjectAnimationEffect::SampleMode::Target);
            const auto control=legacy(ObjectAnimationEffect::SampleMode::Control);
            const auto a=current.point(circle.center),b=target.point(circle.center),c=control.point(circle.center);
            const auto left=std::min({a.x,b.x,c.x}),right=std::max({a.x,b.x,c.x});
            const auto bottom=std::min({a.y,b.y,c.y}),top=std::max({a.y,b.y,c.y});
            circle.center={(left+right)/2,(bottom+top)/2};
            circle.radius=circle.radius*std::max({current.scale,target.scale,control.scale})+std::hypot(right-left,top-bottom)/2;
            circle=objectAnimations_.bound(node,animationBase(node),circle,input);
            const auto& follow=hoverX_.current(node);
            const auto x=std::max({std::abs(follow.x),std::abs(follow.target),std::abs(follow.control)});
            const auto y=std::max({std::abs(follow.y),std::abs(follow.targetY),std::abs(follow.controlY)});
            circle.radius+=std::hypot(x,y);
        }
        return circle;
    }
    void setAnimationAdmission(bool sceneEnabled,bool hostClipsEnabled,Clock::time_point now) {
        const bool clipsEnabled=sceneEnabled && hostClipsEnabled;
        const bool sceneChanged=sceneAnimationsEnabled_!=sceneEnabled;
        const bool clipsChanged=objectAnimationsEnabled_!=clipsEnabled;
        if (!sceneChanged && !clipsChanged) return;
        const bool settleSceneAnimations=sceneChanged && !sceneEnabled;
        if (sceneChanged) setLoopBlocker(LoopBlocker::Mode,!sceneEnabled,now);
        sceneAnimationsEnabled_=sceneEnabled;
        objectAnimationsEnabled_=clipsEnabled;
        dirty_=true;
        if (settleSceneAnimations) cancelAllReleases();
        if (clipsEnabled || (!clipsChanged && !settleSceneAnimations)) return;

        if (hoveredOutline_) {changes_.appearance=true;changedIndex(*hoveredOutline_);hoveredOutline_.reset();}
        hoveredAnimation_.reset();pressedAnimation_.reset();
        if (clipsChanged) hoverLayout_.reset();
        for (std::size_t i=0;i<states_.size();++i) {
            if (clipsChanged) objectAnimations_.close(i,true,now);
            auto& state=states_[i];
            if (settleSceneAnimations && (state.opacityTrack.running() || state.scaleTrack.running())) {
                state.automaticEntrance=false;
                state.opacity=state.localScale=1;
                state.opacityTrack.snap(1);state.scaleTrack.snap(1);
            }
            refreshRunning(i);mark(i);
        }
        changes_.transform=changes_.opacity=true;composeDirty();
    }
    void finishAutomaticEntrances() {
        for (auto position=running_.size();position>0;) {
            const auto index=running_[--position];
            auto& state=states_[index];
            if (!state.automaticEntrance) continue;
            state.automaticEntrance=false;
            state.opacity=state.localScale=1;
            state.opacityTrack.snap(1);state.scaleTrack.snap(1);
            refreshRunning(index);mark(index);
        }
        composeDirty();
    }
    void setLoopSceneIdentity(std::string_view sceneId,std::uint64_t epoch,Clock::time_point now) {
        if (!objectAnimations_.setLoopSceneIdentity(sceneId,epoch,now)) return;
        pressedAnimation_.reset();
        dirty_=true;
        for (std::size_t index=0;index<states_.size();++index) animationChanged(index);
        composeDirty();
    }
    std::optional<LoopSnapshot> loopStatus(ObjectId id,Clock::time_point now) const {
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?std::nullopt:objectAnimations_.loopStatus(found->second,now);
    }
    std::shared_ptr<const AnimationClip> loopClip(ObjectId id) const {
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?nullptr:objectAnimations_.loopClip(found->second);
    }
    std::shared_ptr<const AnimationLoopClip> loopCompiledOpacity(ObjectId id) const {
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?nullptr:objectAnimations_.loopCompiledOpacity(found->second);
    }
    LoopBlockerMask loopLocalBlockers(ObjectId id) const {
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?0:objectAnimations_.loopLocalBlockers(found->second);
    }
    double loopOpacity(ObjectId id,Clock::time_point now) const {
        const auto found=hierarchy_.indices.find(id);
        return found==hierarchy_.indices.end()?1:objectAnimations_.loopOpacity(found->second,now);
    }
    float loopBaseOpacity(std::size_t index) const {
        if (index>=states_.size()) return 1;
        const auto parent=hierarchy_.parents[index];
        const auto ancestor=parent==SceneHierarchy::none?1.0:static_cast<double>(states_[parent].composedOpacity);
        return static_cast<float>(std::clamp(ancestor*states_[index].opacity*objectAnimations_.opacity(index,false),0.0,1.0));
    }
    bool loopControlWouldChange(const LoopOwnerKey& expected,LoopCommand command,std::uint64_t generation) const {
        const auto found=hierarchy_.indices.find(expected.objectId);
        return found!=hierarchy_.indices.end() && objectAnimations_.loopControlWouldChange(found->second,expected,command,generation);
    }
    bool loopControl(const LoopOwnerKey& expected,LoopCommand command,std::uint64_t generation,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(expected.objectId);
        if (found==hierarchy_.indices.end() || !objectAnimations_.loopControl(found->second,expected,command,generation,now)) return false;
        animationChanged(found->second);composeDirty();return true;
    }
    bool setLoopBlocker(LoopBlocker reason,bool blocked,Clock::time_point now) {
        if (!objectAnimations_.setLoopBlocker(reason,blocked,now)) return false;
        for (std::size_t index=0;index<states_.size();++index) animationChanged(index);
        composeDirty();return true;
    }
    bool setLoopBlocker(ObjectId id,LoopBlocker reason,bool blocked,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(id);
        if (found==hierarchy_.indices.end() || !objectAnimations_.setLoopBlocker(found->second,reason,blocked,now)) return false;
        animationChanged(found->second);composeDirty();return true;
    }
    void setDisplayPaused(std::size_t index,bool paused,Clock::time_point now) {
        if (index>=states_.size()) return;
        auto& state=states_[index];
        if (paused && !state.displayPausedAt) state.displayPausedAt=now;
        if (!paused && state.displayPausedAt) {
            state.opacityTrack.shiftDisplayPause(*state.displayPausedAt,now);
            state.scaleTrack.shiftDisplayPause(*state.displayPausedAt,now);
            objectAnimations_.shiftDisplayPause(index,*state.displayPausedAt,now);
            hoverX_.shiftDisplayPause(index,*state.displayPausedAt,now);
            state.displayPausedAt.reset();
        }
        if (objectAnimations_.setLoopBlocker(index,LoopBlocker::DisplayPolicy,paused,now)) animationChanged(index);
        refreshRunning(index);
    }
    void publishDisplayPause() { composeDirty(); }
    bool displayPaused(std::size_t index) const { return index<states_.size() && states_[index].displayPausedAt.has_value(); }
    std::optional<LoopNativeToken> prepareLoopNative(const LoopOwnerKey& expected,std::uint64_t rendererGeneration,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(expected.objectId);
        return found==hierarchy_.indices.end()?std::nullopt:objectAnimations_.prepareLoopNative(found->second,expected,rendererGeneration,now);
    }
    bool publishLoopNative(const LoopNativeToken& token,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(token.owner.objectId);
        if (found==hierarchy_.indices.end() || !objectAnimations_.publishLoopNative(found->second,token,now)) return false;
        animationChanged(found->second);composeDirty();return true;
    }
    bool returnLoopCpu(const LoopNativeToken& token,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(token.owner.objectId);
        if (found==hierarchy_.indices.end() || !objectAnimations_.returnLoopCpu(found->second,token,now)) return false;
        animationChanged(found->second);composeDirty();return true;
    }
    bool rejectLoopNative(const LoopNativeToken& token,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(token.owner.objectId);
        if (found==hierarchy_.indices.end() || !objectAnimations_.returnLoopCpu(found->second,token,now,true)) return false;
        animationChanged(found->second);composeDirty();return true;
    }
    bool pointerHoverNeedsSync(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const SceneCache& cache,std::optional<ObjectId> hovered) const {
        if (!initialized_ || dirty_ || changes_ || states_.size()!=objects.size() || graphRevision_!=graph.revision() ||
            activityRevision_!=cache.activityRevision() || layoutRevision_!=cache.layoutRevision() ||
            animating() || hasRetainedPresentation() || !finished_.empty() || !retired_.empty() ||
            pressedAnimation_ || !animationConfigurationsChanged_.empty() ||
            hoveredOutline_ || hoveredAnimation_ || hoverLayout_.hasFocus()) return true;
        if (!hovered) return false;
        const auto target=hierarchy_.indices.find(*hovered);
        if (target==hierarchy_.indices.end()) return true;
        const auto index=target->second;
        return outlineInputOwner(hovered) ||
            animationInputOwner(hovered,AnimationTrigger::HoverEnter,AnimationTrigger::HoverLeave) ||
            hoverLayoutGroupForCell(objects,index,hierarchy_.parents[index]);
    }
    void synchronizeObjectAnimations(std::optional<ObjectId> hovered,Clock::time_point now) {
        const auto outline=objectAnimationsEnabled_?outlineInputOwner(hovered):std::nullopt;
        if (outline!=hoveredOutline_) {
            if (hoveredOutline_) {changes_.appearance=true;changedIndex(*hoveredOutline_);}
            hoveredOutline_=outline;
            if (outline) {changes_.appearance=true;changedIndex(*outline);}
        }
        const auto owner=objectAnimationsEnabled_?animationInputOwner(hovered,AnimationTrigger::HoverEnter,AnimationTrigger::HoverLeave):std::nullopt;
        if (owner!=hoveredAnimation_) {
            if (hoveredAnimation_) {
                objectAnimations_.leave(*hoveredAnimation_,AnimationTrigger::HoverLeave,now);
                animationChanged(*hoveredAnimation_);
            }
            hoveredAnimation_=owner;
            if (owner) { objectAnimations_.start(*owner,AnimationTrigger::HoverEnter,now);animationChanged(*owner); }
        } else if (owner && objectAnimations_.configurationChanged(*owner)) {
            objectAnimations_.start(*owner,AnimationTrigger::HoverEnter,now);animationChanged(*owner);
        }
        if (pressedAnimation_ && (!states_[*pressedAnimation_].inputEnabled || !states_[*pressedAnimation_].present))
            pointerUp(now,true);
        for (const auto index:animationConfigurationsChanged_) objectAnimations_.acknowledgeConfiguration(index);
        animationConfigurationsChanged_.clear();
        composeDirty();
    }
    bool pointerDown(ObjectId id,Clock::time_point now) {
        pointerUp(now,true);
        if (!objectAnimationsEnabled_) return false;
        pressedAnimation_=animationInputOwner(id,AnimationTrigger::PointerDown,AnimationTrigger::PointerUp);
        if (!pressedAnimation_) return false;
        objectAnimations_.pointerDown(*pressedAnimation_,now);
        animationChanged(*pressedAnimation_);composeDirty();return true;
    }
    bool pointerUp(Clock::time_point now,PointerRelease release) {
        if (!pressedAnimation_) return false;
        const auto index=*pressedAnimation_;pressedAnimation_.reset();
        objectAnimations_.pointerUp(index,now,release==PointerRelease::Click,
            release==PointerRelease::Click || release==PointerRelease::Outside);
        animationChanged(index);composeDirty();return true;
    }
    bool pointerUp(Clock::time_point now,bool cancel=false) {
        return pointerUp(now,cancel?PointerRelease::Cancel:PointerRelease::Outside);
    }

    // Effects own their policy, dependency and numeric track state; this
    // owner supplies the one frame clock, lifetime and composition callbacks.
    void synchronizeHoverX(std::span<const SceneObject> objects,SceneCache& cache,const TransformMap& world,
        const Screen& screen,Clock::time_point now) {
        if (!initialized_) return;
        hoverX_.synchronize(objects,hierarchy_,cache,world,screen,now,EffectAccess{*this});
        // Re-entry can resume a retained receiver before its new binding is
        // installed. Semantic synchronization resolves any paused old sample.
        for (const auto index:dirtyRoots_) {
            hoverX_.resolveDisabled(index,!states_[index].held);
            refreshRunning(index);
        }
        composeDirty();
    }
    bool synchronizeSlotHoverLayout(std::span<const SceneObject> objects,const ObjectGraph& graph,SceneCache& cache,
        const TransformMap& world,std::optional<ObjectId> hovered,bool enabled,Clock::time_point now) {
        const auto changed=hoverLayout_.synchronize(objects,graph,cache,hierarchy_,world,hovered,
            enabled && objectAnimationsEnabled_,now,EffectAccess{*this});
        composeDirty();
        hoverLayout_.discardSettledGrids(EffectAccess{*this});
        return changed;
    }
    // Returns whether presentation remains visible. Request ancestors first
    // when a single semantic event closes several related hover receivers.
    bool beginRelease(ObjectId id,TransitionProfile style,Clock::time_point now) {
        const auto found=hierarchy_.indices.find(id);
        if (found==hierarchy_.indices.end() || !states_[found->second].present) return false;
        const auto index=found->second;
        if (states_[index].releasing) return true;
        states_[index].exitRequested=true;
        startRelease(index,style,now);composeDirty();
        return states_[index].present;
    }
    bool cancelRelease(ObjectId id,Clock::time_point now,bool immediateOpaque=true) {
        const auto found=hierarchy_.indices.find(id);
        if (found==hierarchy_.indices.end()) return false;
        auto& state=states_[found->second];
        const bool changed=state.exitRequested || state.releasing || state.held || !state.present ||
            (immediateOpaque && (state.opacity!=1 || state.localScale!=1));
        state.exitRequested=false;state.releasing=false;
        const bool continueScale=immediateOpaque && state.present && hoverX_.hasTrack(found->second);
        startShow(found->second,immediateOpaque && !continueScale?TransitionProfile{}:state.show,now,
            immediateOpaque && !continueScale);
        if (continueScale) {
            state.opacity=1;state.opacityTrack.snap(1);refreshRunning(found->second);
        }
        dirty_=true;composeDirty();
        return changed;
    }
    bool finishRelease(ObjectId id,bool suppressReopen=true) {
        const auto found=hierarchy_.indices.find(id);
        if (found==hierarchy_.indices.end()) return false;
        states_[found->second].exitRequested=suppressReopen;
        closeSubtree(found->second);composeDirty();
        return true;
    }
    void cancelAllReleases() {
        while (!held_.empty()) {
            auto index=held_.back();
            for (auto parent=hierarchy_.parents[index];parent!=SceneHierarchy::none && states_[parent].held;
                parent=hierarchy_.parents[index]) index=parent;
            closeSubtree(index);
        }
        composeDirty();
    }

    void synchronize(std::span<const SceneObject> objects,const ObjectGraph& graph,SceneCache& cache,
        const TransformMap& world,const std::map<ObjectId,std::size_t>& pendingRoots,Clock::time_point now,
        std::span<const TransitionProfile> entrance={},bool detailTransition=false) {
        advance(now);
        const bool structure=!initialized_ || graphRevision_!=graph.revision() || states_.size()!=objects.size();
        if (structure) rebuild(objects,graph,cache,now);
        const auto& hierarchy=cache.hierarchy(objects,graph);
        hierarchy_.detailRoot=hierarchy.detailRoot;
        hierarchy_.detailBackdrop=hierarchy.detailBackdrop;
        const bool hasEntrance=!entrance.empty() && entrance.size()==objects.size();
        const bool activity=dirty_ || activityRevision_!=cache.activityRevision() || hasEntrance || detailTransition;
        const bool layout=structure || layoutRevision_!=cache.layoutRevision();
        if (activity || layout) {
            std::vector<bool> gridHoverMembers;
            const auto detailDepartures=keepDetailDepartures(cache,now,detailTransition);
            for (const auto index:hierarchy_.traversal) {
                auto& state=states_[index];
                const auto parent=hierarchy_.parents[index];
                if (cache.detailSceneSuppressed(index)) {
                    if (!detailDepartures.empty() && detailDepartures[index]) {
                        state.desired=false;
                        state.inputEnabled=false;
                        continue;
                    }
                    // Only an interrupted automatic entrance can hand off to
                    // its authored release when a detail scene changes.
                    if (state.present) closeSubtree(index);
                    state.desired=false;
                    continue;
                }
                const auto* group=objects[index].slotGroup();
                if (objectAnimationsEnabled_ && group && group->usesGridHoverLayout() &&
                    objectGroupHoverLayoutEnabled(*group) &&
                    objects[index].componentEnabled(ComponentType::ObjectGroup)) {
                    if (gridHoverMembers.empty()) gridHoverMembers.resize(objects.size());
                    for (const auto& [_,id]:group->cells) {
                        const auto member=hierarchy_.indices.find(id);
                        if (member!=hierarchy_.indices.end() && hierarchy_.parents[member->second]==index)
                            gridHoverMembers[member->second]=true;
                    }
                }
                const bool parentHeld=parent!=SceneHierarchy::none && states_[parent].held;
                const bool parentPresent=parent==SceneHierarchy::none || states_[parent].present;
                const bool oldDesired=state.desired,oldLocal=state.logicalActive,wasHeld=state.held;
                state.desired=cache.active(index) && !pendingRoots.contains(ids_[hierarchy_.roots[index]]);
                state.logicalActive=objects[index].object.active;
                const auto animation=objects[index].basic.animation && objects[index].componentEnabled(ComponentType::Animation)?
                    &*objects[index].basic.animation:nullptr;
                const auto* feedback=objects[index].basic.hoverFeedback?&*objects[index].basic.hoverFeedback:nullptr;
                const bool feedbackEnabled=feedback && objects[index].componentEnabled(ComponentType::HoverFeedback);
                const bool feedbackOutline=feedbackEnabled && feedback->outlineEnabled;
                if (state.feedbackOutline!=feedbackOutline) {
                    state.feedbackOutline=feedbackOutline;changes_.appearance=true;changedIndex(index);
                }
                const auto* parentGroup=parent==SceneHierarchy::none?nullptr:objects[parent].slotGroup();
                const auto* hoverGroup=parentGroup && parentGroup->usesGridHoverLayout()?
                    (!gridHoverMembers.empty() && gridHoverMembers[index]?parentGroup:nullptr):
                    hoverLayoutGroupForCell(objects,index,parent);
                const bool useGroupFeedback=hoverGroup && hoverGroup->usesGridHoverLayout() && !feedback;
                if (useGroupFeedback) {
                    static const auto groupFeedback=[] {
                        HoverFeedbackComponent value;
                        value.outlineEnabled=value.pressEnabled=value.clickEnabled=false;
                        return value;
                    }();
                    feedback=&groupFeedback;
                }
                const bool clipsChanged=objectAnimations_.configure(index,animation,objects[index].id,now,feedback,
                    objectAnimationsEnabled_ && (feedbackEnabled || useGroupFeedback),!hoverGroup,
                    objectAnimationsEnabled_);
                if (clipsChanged) animationConfigurationsChanged_.push_back(index);
                if (!state.held) updatePose(index,objects[index],world);
                objectAnimations_.setBase(index,animationBase(index));
                const bool commonLifecycle=objectAnimationsEnabled_ && animation && !animation->clips.empty();
                if (state.present && commonLifecycle && !state.commonLifecycle) {
                    objectAnimations_.adoptVisibility(index,state.localScale,state.opacity);
                    state.opacity=state.localScale=1;state.opacityTrack.snap(1);state.scaleTrack.snap(1);
                    if (!state.releasing) objectAnimations_.show(index,now,false);
                }
                state.commonLifecycle=commonLifecycle;
                state.clipRelease=commonLifecycle;
                const auto* legacy=sceneAnimationsEnabled_ && !commonLifecycle?animation:nullptr;
                const auto show=legacy && !legacy->clip(AnimationTrigger::Show)?legacy->show:TransitionProfile{};
                const bool showChanged=state.show!=show;
                state.showStartScale=animation?animation->showStartScale:defaultShowStartScale;
                const auto release=legacy && !legacy->clip(AnimationTrigger::Release)?legacy->release:TransitionProfile{};
                const auto releaseEndScale=animation?animation->releaseEndScale:defaultReleaseEndScale;
                const bool releaseChanged=clipsChanged || state.release!=release || state.releaseEndScale!=releaseEndScale;
                state.releaseEndScale=releaseEndScale;
                state.show=show;state.release=release;
                const bool localRelease=state.clipRelease?objectAnimations_.releaseAnimated(index):state.release.animated();
                const bool capable=localRelease || (parent!=SceneHierarchy::none && states_[parent].releaseCapable);
                if (state.releaseCapable!=capable) {
                    state.releaseCapable=capable;changes_.lifetime=true;changedIndex(index);
                }
                if (state.present && state.releasing && releaseChanged) {
                    if (!localRelease) {
                        if (!parentHeld) closeSubtree(index);
                        else {
                            // Disabling the local clip leaves the parent's
                            // envelope and display lifetime as the sole owner.
                            state.releasing=false;state.opacity=state.localScale=1;
                            state.opacityTrack.snap(1);state.scaleTrack.snap(1);removeRunning(index);
                            changes_.lifetime=true;changedIndex(index);
                        }
                    } else if (state.opacity<=0) closeSubtree(index);
                    else {
                        startReleaseTracks(index,state.release,now);refreshRunning(index);
                        changes_.lifetime=true;changedIndex(index);
                    }
                }
                if (activity) {
                    if (!parentPresent) {
                        if (state.present) closeSubtree(index);
                    } else if (state.desired && !state.exitRequested) {
                        const auto automatic=hasEntrance?entrance[index]:TransitionProfile{};
                        if (automatic.animated() || !state.present || (state.releasing && !oldDesired) ||
                            (wasHeld && !parentHeld && !state.releasing) ||
                            (!state.releasing && state.opacityTrack.running() && showChanged)) {
                            state.releasing=false;startShow(index,state.show,now,false,automatic);
                        }
                    } else if (state.present && !state.releasing) {
                        if (!parentHeld || ((oldDesired || oldLocal) && !state.desired && localRelease))
                            startRelease(index,state.release,now);
                    }
                }
                setHeld(index,state.present && (state.releasing || parentHeld));
                if (!state.held) {
                    updatePose(index,objects[index],world);
                    if (state.present && objectAnimationsEnabled_) objectAnimations_.ensureIdle(index,now);
                }
                refreshRunning(index);
                mark(index);
            }
            activityRevision_=cache.activityRevision();dirty_=false;
        }
        layoutRevision_=cache.layoutRevision();composeDirty();
    }
    bool advance(Clock::time_point now) {
        bool changed=false;
        // Retained scratch indices let a completed parent cancel arbitrary
        // child tracks without invalidating the active iteration.
        runningSnapshot_.assign(running_.begin(),running_.end());
        for (const auto index:runningSnapshot_) {
            auto& state=states_[index];
            if (state.runningSlot==SceneHierarchy::none) continue;
            ++counters_.trackVisits;
            const auto opacity=std::clamp(state.opacityTrack.advance(now),0.0,1.0);
            const auto scale=std::max(0.0,state.scaleTrack.advance(now));
            if (opacity!=state.opacity || scale!=state.localScale) {
                state.opacity=opacity;state.localScale=scale;mark(index);changed=true;
            }
            if (state.automaticEntrance && !state.opacityTrack.running() && !state.scaleTrack.running())
                state.automaticEntrance=false;
            const auto hoverBefore=objectAnimations_.hoverLayoutSample(index);
            if (objectAnimations_.advance(index,now)) {
                mark(index);changed=true;changes_.transform=changes_.opacity=true;changedIndex(index);
                const auto hoverAfter=objectAnimations_.hoverLayoutSample(index);
                if (hoverBefore.scale!=hoverAfter.scale || hoverBefore.x!=hoverAfter.x || hoverBefore.y!=hoverAfter.y)
                    hoverLayout_.invalidateSampleDependents(index,hierarchy_.parents[index],EffectAccess{*this});
            }
            if (hoverX_.advance(index,now)) { mark(index);changed=true; }
            if (state.releasing && (state.clipRelease?objectAnimations_.releaseFinished(index):!state.opacityTrack.running() && state.opacity==0)) {
                closeSubtree(index);changed=true;
            } else refreshRunning(index);
        }
        composeDirty();
        hoverLayout_.discardSettledGrids(EffectAccess{*this});
        return changed;
    }
    const std::vector<std::size_t>& order(std::span<const SceneObject> objects,const TransformMap& world,
        std::uint64_t orderRevision) {
        if (!orderDirty_ && orderRevision_==orderRevision) return order_;
        order_.clear();
        for (std::size_t pos=0;pos<hierarchy_.traversal.size();) {
            const auto index=hierarchy_.traversal[pos];
            if (!states_[index].present) { pos=hierarchy_.end[index];continue; }
            order_.push_back(index);++pos;
        }
        std::sort(order_.begin(),order_.end(),[&](auto a,auto b) {
            return scenePaintOrderKey(objects,hierarchy_,world,a)<scenePaintOrderKey(objects,hierarchy_,world,b);
        });
        orderRevision_=orderRevision;orderDirty_=false;return order_;
    }
private:
    struct State {
        bool present{},inputEnabled{},held{},releasing{},exitRequested{},desired{},logicalActive{},releaseCapable{},clipRelease{},commonLifecycle{},feedbackOutline{};
        bool finishedQueued{},marked{},changedQueued{},heldQueued{},composedTransformed{},pendingTransform{};
        bool automaticEntrance{},detailDeparture{};
        double opacity{},localScale{1},scale{1};
        double showStartScale{defaultShowStartScale};
        double releaseEndScale{defaultReleaseEndScale};
        double targetScale{1};
        double animationWidth{},animationHeight{};
        ObjectAnimationTransform matrix,localMatrix,localTargetMatrix,targetMatrix,controlMatrix;
        ObjectAnimationTransform inputMatrix,inputLocalMatrix,inputTargetMatrix,inputControlMatrix;
        float composedOpacity{};
        Point center;
        Pose pose;
        TransitionProfile show,release;
        ScalarTransition opacityTrack,scaleTrack;
        std::optional<Clock::time_point> displayPausedAt;
        std::size_t runningSlot{SceneHierarchy::none};
        std::size_t heldSlot{SceneHierarchy::none};
        std::size_t finishedSlot{SceneHierarchy::none};
    };
    // Numeric effects never receive writable logical objects or lifetime
    // flags. Their changes join the existing dirty roots and active list.
    struct EffectAccess {
        Presentation& owner;
        bool inputEnabled(std::size_t index) const { return owner.states_[index].inputEnabled; }
        bool held(std::size_t index) const { return owner.states_[index].held; }
        bool live(std::size_t index) const { return owner.states_[index].present && !owner.states_[index].held; }
        Object current(std::size_t index) const { return owner.transform(index,owner.poseObject(index)); }
        Object target(std::size_t index) const { return owner.targetTransform(index,owner.poseObject(index)); }
        Object control(std::size_t index) const { return owner.controlTransform(index,owner.poseObject(index)); }
        double scale(std::size_t index) const { return owner.states_[index].scale; }
        double targetScale(std::size_t index) const { return owner.states_[index].targetScale; }
        double controlScale(std::size_t index) const { return owner.controlTransform(index,Object{}).scale; }
        std::uint64_t hoverRevision() const { return owner.objectAnimations_.hoverConfigurationRevision(); }
        ObjectAnimationEffect::HoverLayoutSample hoverSample(std::size_t index,bool target) const {
            return owner.objectAnimations_.hoverLayoutSample(index,target?ObjectAnimationEffect::SampleMode::Target:
                ObjectAnimationEffect::SampleMode::Current);
        }
        bool hoverScaleEnabled(std::size_t index) const { return owner.objectAnimations_.hoverLayoutScaleEnabled(index); }
        double hoverScale(std::size_t index,double weight) const { return owner.objectAnimations_.hoverLayoutScale(index,weight); }
        TransitionProfile hoverProfile(std::size_t index,bool entering) const { return owner.objectAnimations_.hoverLayoutProfile(index,entering); }
        bool hoverEntering(std::size_t index) const { return owner.objectAnimations_.hoverLayoutEntering(index); }
        bool hoverProfileMatches(std::size_t index,TransitionProfile profile) const {
            return owner.objectAnimations_.hoverLayoutProfileMatches(index,profile);
        }
        bool hoverRunning(std::size_t index) const { return owner.objectAnimations_.hoverLayoutRunning(index); }
        double hoverContinuity(std::size_t index,double scale,Point offset,TransitionProfile profile,Clock::time_point now) const {
            return owner.objectAnimations_.hoverLayoutContinuity(index,{scale,offset.x,offset.y},profile,now);
        }
        bool moveHover(std::size_t index,double scale,Point offset,TransitionProfile profile,Clock::time_point now,
            double velocityScale,bool reconnect,bool entering) const {
            return owner.objectAnimations_.moveHoverLayout(index,{scale,offset.x,offset.y},profile,now,velocityScale,reconnect,entering);
        }
        bool pending(std::size_t index) const { return owner.states_[index].pendingTransform; }
        void mark(std::size_t index) const { owner.mark(index); }
        void refresh(std::size_t index) const { owner.refreshRunning(index); }
        void changed(std::size_t index) const {
            owner.changes_.transform=true;owner.changedIndex(index);owner.mark(index);
        }
        void composed(std::size_t index) const {
            owner.changes_.transform=true;owner.changedIndex(index);owner.composeSubtree(index);
        }
    };
    static Point localOffset(const State& state,double show,double x,double y) {
        return {(1-show)*state.center.x+show*x,(1-show)*state.center.y+show*y};
    }
    void updateTransformed(State& state,bool transformed) {
        if (state.composedTransformed==transformed) return;
        if (transformed) ++transformedCount_;else --transformedCount_;
        state.composedTransformed=transformed;
    }
    static void applyPose(const Pose& pose,Object& object) {
        object.x=pose.x;object.y=pose.y;object.scale=pose.scale;object.rotation=pose.rotation;
        object.width=pose.width;object.height=pose.height;
    }
    template<class T> void reserve(std::vector<T>& vector,std::size_t count) {
        if (vector.capacity()<count) { vector.reserve(count);++counters_.storageGrowths; }
    }
    void rebuild(std::span<const SceneObject> objects,const ObjectGraph& graph,SceneCache& cache,Clock::time_point now) {
        ++counters_.hierarchyRebuilds;
        std::map<ObjectId,State> previous;
        retired_.insert(retired_.end(),finished_.begin(),finished_.end());
        for (std::size_t i=0;i<ids_.size();++i) {
            if (states_[i].held) retired_.push_back(ids_[i]);
            previous.emplace(ids_[i],std::move(states_[i]));
        }
        hierarchy_=cache.hierarchy(objects,graph);
        ids_.clear();states_.clear();running_.clear();held_.clear();dirtyRoots_.clear();
        finished_.clear();finishedIndices_.clear();changed_.clear();newlyHeld_.clear();
        const auto count=objects.size();
        reserve(ids_,count);reserve(states_,count);reserve(running_,count);reserve(runningSnapshot_,count);
        reserve(dirtyRoots_,count);reserve(order_,count);reserve(finished_,count);reserve(finishedIndices_,count);
        reserve(changed_,count);reserve(newlyHeld_,count);reserve(retired_,count);reserve(held_,count);
        retainedCount_=transformedCount_=detailDepartureCount_=0;
        hoverLayout_.reset();
        counters_.storageGrowths+=hoverX_.reset(count)+objectAnimations_.reset(objects,now);
        hoveredAnimation_.reset();pressedAnimation_.reset();hoveredOutline_.reset();animationConfigurationsChanged_.clear();
        for (const auto& object:objects) {
            ids_.push_back(object.id);
            const auto found=previous.find(object.id);
            auto state=found==previous.end()?State{}:std::move(found->second);
            if (state.held) {
                state.present=false;state.opacity=state.composedOpacity=0;
                state.opacityTrack.snap(0);state.scaleTrack.snap(1);state.localScale=1;
            }
            state.held=state.releasing=state.exitRequested=state.finishedQueued=state.marked=false;
            state.changedQueued=state.heldQueued=false;
            state.composedTransformed=false;
            state.pendingTransform=false;
            state.detailDeparture=false;
            state.runningSlot=state.heldSlot=state.finishedSlot=SceneHierarchy::none;
            states_.push_back(std::move(state));
        }
        for (std::size_t i=0;i<states_.size();++i)
            if (states_[i].opacityTrack.running() || states_[i].scaleTrack.running()) addRunning(i);
        graphRevision_=graph.revision();dirty_=orderDirty_=initialized_=true;changes_.lifetime=true;
    }
    void changedIndex(std::size_t index) {
        auto& state=states_[index];if (state.changedQueued) return;
        state.changedQueued=true;changed_.push_back(index);
    }
    void updatePose(std::size_t index,const SceneObject& object,const TransformMap& world) {
        const auto found=world.find(ids_[index]);if (found==world.end()) return;
        const auto& base=found->second;auto& state=states_[index];
        const Pose pose{base.x,base.y,base.scale,base.rotation,base.width,base.height};
        Point center{base.x,base.y};
        state.animationWidth=base.width;state.animationHeight=base.height;
        if (const auto grid=object.componentEnabled(ComponentType::ObjectGroup)?object.slotGroup():nullptr)
        if (const auto bounds=objectGroupCellBounds(*grid)) {
            const auto offset=rotateScenePoint({(bounds->left+bounds->right)*base.scale/2,
                (bounds->top+bounds->bottom)*base.scale/2},base.rotation);
            center.x+=offset.x;center.y+=offset.y;
            state.animationWidth=bounds->width();
            state.animationHeight=bounds->height();
        }
        if (state.pose!=pose || state.center.x!=center.x || state.center.y!=center.y) {
            state.pose=pose;state.center=center;changes_.transform=true;changedIndex(index);
        }
    }
    void addRunning(std::size_t index) {
        auto& state=states_[index];if (state.runningSlot!=SceneHierarchy::none) return;
        state.runningSlot=running_.size();running_.push_back(index);
    }
    void removeRunning(std::size_t index) {
        auto& state=states_[index];if (state.runningSlot==SceneHierarchy::none) return;
        const auto last=running_.back();running_[state.runningSlot]=last;states_[last].runningSlot=state.runningSlot;
        running_.pop_back();state.runningSlot=SceneHierarchy::none;
    }
    void refreshRunning(std::size_t index) {
        const auto& state=states_[index];
        if (!state.displayPausedAt && (state.opacityTrack.running() || state.scaleTrack.running() ||
            hoverX_.running(index) || objectAnimations_.running(index))) addRunning(index);
        else removeRunning(index);
    }
    std::vector<bool> keepDetailDepartures(SceneCache& cache,Clock::time_point now,bool detailTransition) {
        if (detailTransition && sceneAnimationsEnabled_) {
            runningSnapshot_.assign(running_.begin(),running_.end());
            for (const auto index:runningSnapshot_) {
                auto& state=states_[index];
                if (!state.automaticEntrance || state.opacity<=0 || !cache.detailSceneSuppressed(index)) continue;
                const bool authored=state.clipRelease?objectAnimations_.releaseAnimated(index):state.release.animated();
                if (!authored) continue;
                startRelease(index,state.release,now);
                if (state.releasing) {state.detailDeparture=true;++detailDepartureCount_;}
            }
        }
        if (!detailDepartureCount_) return {};
        std::vector<bool> keep(states_.size());
        for (const auto index:running_) if (states_[index].detailDeparture) {
            if (!cache.detailSceneSuppressed(index)) {
                states_[index].detailDeparture=false;
                --detailDepartureCount_;
                continue;
            }
            for (auto parent=hierarchy_.parents[index];parent!=SceneHierarchy::none;parent=hierarchy_.parents[parent])
                keep[parent]=true;
            for (auto pos=hierarchy_.start[index];pos<hierarchy_.end[index];++pos)
                keep[hierarchy_.traversal[pos]]=true;
        }
        return keep;
    }
    void setHeld(std::size_t index,bool held) {
        auto& state=states_[index];if (state.held==held) return;
        state.held=held;
        if (held) {
            ++retainedCount_;
            state.heldSlot=held_.size();held_.push_back(index);
            if (!state.heldQueued) { state.heldQueued=true;newlyHeld_.push_back(index); }
        } else {
            --retainedCount_;
            const auto last=held_.back();held_[state.heldSlot]=last;states_[last].heldSlot=state.heldSlot;
            held_.pop_back();state.heldSlot=SceneHierarchy::none;
        }
        changes_.lifetime=true;changedIndex(index);
    }
    void startShow(std::size_t index,TransitionProfile style,Clock::time_point now,bool immediate,
        TransitionProfile automatic={}) {
        auto& state=states_[index];
        if (state.finishedQueued) {
            const auto last=finishedIndices_.back();
            finished_[state.finishedSlot]=finished_.back();finishedIndices_[state.finishedSlot]=last;
            states_[last].finishedSlot=state.finishedSlot;
            finished_.pop_back();finishedIndices_.pop_back();
            state.finishedQueued=false;state.finishedSlot=SceneHierarchy::none;
        }
        const bool wasPresent=state.present;
        if (!state.present) {
            state.present=true;state.opacity=0;state.localScale=state.showStartScale;
            orderDirty_=true;changes_.lifetime=true;changedIndex(index);
        }
        state.releasing=false;
        state.automaticEntrance=!immediate && automatic.animated();
        if (state.automaticEntrance) {
            state.opacity=0;
            state.localScale=0.20;
            style=automatic;
        }
        state.opacityTrack.snap(state.opacity);state.scaleTrack.snap(state.localScale);
        if (immediate || (!sceneAnimationsEnabled_ && !state.automaticEntrance)) { state.opacityTrack.snap(1);state.scaleTrack.snap(1); }
        else { state.opacityTrack.moveTo(1,style,now);state.scaleTrack.moveTo(1,style,now); }
        state.opacity=state.opacityTrack.value();state.localScale=state.scaleTrack.value();
        if (objectAnimationsEnabled_) objectAnimations_.show(index,now,!wasPresent);
        refreshRunning(index);mark(index);
    }
    void startReleaseTracks(std::size_t index,TransitionProfile style,Clock::time_point now) {
        auto& state=states_[index];
        state.automaticEntrance=false;
        if (state.clipRelease) {
            state.opacityTrack.snap(state.opacity);state.scaleTrack.snap(state.localScale);
            objectAnimations_.start(index,AnimationTrigger::Release,now);return;
        }
        state.opacityTrack.snap(state.opacity);state.opacityTrack.moveTo(0,style,now);
        state.scaleTrack.snap(state.localScale);
        // Exit only shrinks; the default 1 retains an interrupted show's pose.
        state.scaleTrack.moveTo(std::min(state.localScale,state.releaseEndScale),style,now);
    }
    void startRelease(std::size_t index,TransitionProfile style,Clock::time_point now) {
        auto& state=states_[index];const auto parent=hierarchy_.parents[index];
        if (state.opacity<=0) { closeSubtree(index);return; }
        if (!sceneAnimationsEnabled_ || !(state.clipRelease?objectAnimations_.releaseAnimated(index):style.animated())) {
            // An inherited exit owns this receiver's remaining display lifetime.
            if (parent!=SceneHierarchy::none && states_[parent].held) { freezeSubtree(index,now);mark(index);return; }
            closeSubtree(index);return;
        }
        state.releasing=true;changes_.lifetime=true;changedIndex(index);
        startReleaseTracks(index,style,now);
        freezeSubtree(index,now);refreshRunning(index);mark(index);
    }
    void freezeSubtree(std::size_t index,Clock::time_point now) {
        for (auto pos=hierarchy_.start[index];pos<hierarchy_.end[index];) {
            const auto child=hierarchy_.traversal[pos];auto& state=states_[child];
            ++counters_.lifetimeVisits;
            if (!state.present) { pos=hierarchy_.end[child];continue; }
            hoverX_.pause(child);
            state.automaticEntrance=false;
            setHeld(child,true);
            if (state.inputEnabled) { state.inputEnabled=false;changes_.lifetime=true;changedIndex(child); }
            if (child!=index && !state.releasing && (state.clipRelease?objectAnimations_.releaseAnimated(child):state.release.animated()) && state.opacity>0) {
                state.releasing=true;startReleaseTracks(child,state.release,now);
                changes_.lifetime=true;changedIndex(child);refreshRunning(child);mark(child);
            }
            objectAnimations_.freeze(child,state.releasing && state.clipRelease,now);
            if (!state.releasing) {
                state.opacityTrack.snap(state.opacity);state.scaleTrack.snap(state.localScale);removeRunning(child);
            }
            ++pos;
        }
    }
    void closeSubtree(std::size_t index) {
        for (auto pos=hierarchy_.start[index];pos<hierarchy_.end[index];++pos) {
            const auto child=hierarchy_.traversal[pos];auto& state=states_[child];
            ++counters_.lifetimeVisits;
            if (state.present) {
                orderDirty_=true;changes_.lifetime=true;changes_.opacity=changes_.opacity || state.composedOpacity!=0;
                changedIndex(child);
                if (!state.finishedQueued) {
                    state.finishedQueued=true;state.finishedSlot=finished_.size();
                    finished_.push_back(ids_[child]);finishedIndices_.push_back(child);
                }
            }
            state.present=state.inputEnabled=state.releasing=false;setHeld(child,false);
            state.automaticEntrance=false;
            if (state.detailDeparture) {state.detailDeparture=false;--detailDepartureCount_;dirty_=true;}
            state.opacity=state.composedOpacity=0;state.opacityTrack.snap(0);
            state.localScale=1;state.scaleTrack.snap(1);
            hoverX_.resetTrack(child);objectAnimations_.close(child);
            if (hoveredAnimation_==child) hoveredAnimation_.reset();
            if (pressedAnimation_==child) pressedAnimation_.reset();
            if (hoveredOutline_==child) {hoveredOutline_.reset();changes_.appearance=true;}
            state.pendingTransform=false;
            updateTransformed(state,false);removeRunning(child);
        }
        mark(index);
    }
    void mark(std::size_t index) {
        auto& state=states_[index];if (state.marked) return;
        state.marked=true;dirtyRoots_.push_back(index);
    }
    void composeSubtree(std::size_t root) {
        for (auto pos=hierarchy_.start[root];pos<hierarchy_.end[root];) {
            const auto index=hierarchy_.traversal[pos];auto& state=states_[index];
            ++counters_.composedVisits;
            if (!state.present) { pos=hierarchy_.end[index];continue; }
            const auto parent=hierarchy_.parents[index];
            const auto* ancestor=parent==SceneHierarchy::none?nullptr:&states_[parent];
            setHeld(index,state.releasing || (ancestor && ancestor->held));
            if (hoverX_.resetInactive(index,state.held)) refreshRunning(index);
            const auto& hoverX=hoverX_.current(index);
            state.pendingTransform=objectAnimations_.running(index) || hoverX_.running(index) || hoverX.pending ||
                (ancestor && ancestor->pendingTransform);
            const bool input=state.desired && !state.held && !state.exitRequested &&
                (!state.automaticEntrance || state.opacity>0) && (!ancestor || ancestor->inputEnabled);
            if (state.inputEnabled!=input) { state.inputEnabled=input;changes_.lifetime=true;changedIndex(index); }
            const auto currentLocal=animationLocal(index,ObjectAnimationEffect::SampleMode::Current);
            const auto targetLocal=animationLocal(index,ObjectAnimationEffect::SampleMode::Target);
            const auto controlLocal=animationLocal(index,ObjectAnimationEffect::SampleMode::Control);
            auto current=ObjectAnimationTransform::compose(ancestor?ancestor->matrix:ObjectAnimationTransform{},currentLocal);
            auto target=ObjectAnimationTransform::compose(ancestor?ancestor->targetMatrix:ObjectAnimationTransform{},targetLocal);
            auto control=ObjectAnimationTransform::compose(ancestor?ancestor->controlMatrix:ObjectAnimationTransform{},controlLocal);
            const bool mouseFeedback=objectAnimations_.mouseFeedbackActive(index);
            auto inputLocal=mouseFeedback?animationLocal(index,ObjectAnimationEffect::SampleMode::Current,true):currentLocal;
            const auto inputTargetLocal=mouseFeedback?animationLocal(index,ObjectAnimationEffect::SampleMode::Target,true):targetLocal;
            const auto inputControlLocal=mouseFeedback?animationLocal(index,ObjectAnimationEffect::SampleMode::Control,true):controlLocal;
            auto inputCurrent=ObjectAnimationTransform::compose(ancestor?ancestor->inputMatrix:ObjectAnimationTransform{},inputLocal);
            auto inputTarget=ObjectAnimationTransform::compose(ancestor?ancestor->inputTargetMatrix:ObjectAnimationTransform{},inputTargetLocal);
            auto inputControl=ObjectAnimationTransform::compose(ancestor?ancestor->inputControlMatrix:ObjectAnimationTransform{},inputControlLocal);
            // Following adjusts world-space axes even when a parent rotates.
            current.x+=(ancestor?ancestor->matrix.scale:1)*hoverX.x;
            target.x+=(ancestor?ancestor->targetMatrix.scale:1)*hoverX.target;
            control.x+=(ancestor?ancestor->controlMatrix.scale:1)*hoverX.control;
            current.y+=(ancestor?ancestor->matrix.scale:1)*hoverX.y;
            target.y+=(ancestor?ancestor->targetMatrix.scale:1)*hoverX.targetY;
            control.y+=(ancestor?ancestor->controlMatrix.scale:1)*hoverX.controlY;
            inputCurrent.x+=(ancestor?ancestor->inputMatrix.scale:1)*hoverX.x;
            inputCurrent.y+=(ancestor?ancestor->inputMatrix.scale:1)*hoverX.y;
            inputTarget.x+=(ancestor?ancestor->inputTargetMatrix.scale:1)*hoverX.target;
            inputTarget.y+=(ancestor?ancestor->inputTargetMatrix.scale:1)*hoverX.targetY;
            inputControl.x+=(ancestor?ancestor->inputControlMatrix.scale:1)*hoverX.control;
            inputControl.y+=(ancestor?ancestor->inputControlMatrix.scale:1)*hoverX.controlY;
            state.localMatrix=currentLocal;state.localMatrix.x+=hoverX.x;
            state.localMatrix.y+=hoverX.y;
            state.localTargetMatrix=targetLocal;state.localTargetMatrix.x+=hoverX.target;
            state.localTargetMatrix.y+=hoverX.targetY;
            inputLocal.x+=hoverX.x;inputLocal.y+=hoverX.y;
            if (input && (state.inputMatrix!=inputCurrent || state.inputLocalMatrix!=inputLocal))
                changes_.inputGeometry=true;
            state.inputLocalMatrix=inputLocal;
            if (state.inputMatrix!=inputCurrent || state.inputTargetMatrix!=inputTarget || state.inputControlMatrix!=inputControl) {
                state.inputMatrix=inputCurrent;state.inputTargetMatrix=inputTarget;state.inputControlMatrix=inputControl;
                changes_.transform=true;changedIndex(index);
            }
            const float opacity=(ancestor?ancestor->composedOpacity:1)*static_cast<float>(state.opacity*objectAnimations_.opacity(index));
            if (state.matrix!=current || state.targetMatrix!=target || state.controlMatrix!=control) {
                state.matrix=current;state.targetMatrix=target;state.controlMatrix=control;
                state.scale=current.scale;
                state.targetScale=target.scale;
                changes_.transform=true;changedIndex(index);
            }
            updateTransformed(state,state.held || current!=ObjectAnimationTransform{});
            if (state.composedOpacity!=opacity) { state.composedOpacity=opacity;changes_.opacity=true;changedIndex(index); }
            ++pos;
        }
    }
    Object animationBase(std::size_t index) const {
        auto base=poseObject(index);const auto& state=states_[index];
        base.x=state.center.x;base.y=state.center.y;
        base.width=state.animationWidth;base.height=state.animationHeight;return base;
    }
    ObjectAnimationEffect::HoverLayoutSample hoverLayoutSample(std::size_t index,ObjectAnimationEffect::SampleMode mode) const {
        const auto get=[&](std::size_t member) { return objectAnimations_.hoverLayoutSample(member,mode); };
        return hoverLayout_.centeredSample(index,hierarchy_.parents[index],static_cast<std::size_t>(mode),get(index),get);
    }
    ObjectAnimationTransform animationLocal(std::size_t index,ObjectAnimationEffect::SampleMode mode,bool input=false) const {
        const auto& state=states_[index];
        const auto row=hoverLayoutSample(index,mode);
        const auto show=mode==ObjectAnimationEffect::SampleMode::Current?state.localScale:
            mode==ObjectAnimationEffect::SampleMode::Target?state.scaleTrack.target():std::max(0.0,state.scaleTrack.controlPoint());
        const auto offset=localOffset(state,show,row.x,row.y);
        const ObjectAnimationTransform legacy{show*row.scale,0,offset.x,offset.y};
        return ObjectAnimationTransform::compose(objectAnimations_.transform(index,animationBase(index),mode,input),legacy);
    }
    std::optional<std::size_t> animationInputOwner(std::optional<ObjectId> id,AnimationTrigger enter,AnimationTrigger leave) const {
        if (!id) return {};
        const auto found=hierarchy_.indices.find(*id);if (found==hierarchy_.indices.end()) return {};
        const auto index=found->second;
        if (!states_[index].inputEnabled || !states_[index].present || states_[index].held) return {};
        return objectAnimations_.interactive(index,enter,leave)?std::optional(index):std::nullopt;
    }
    std::optional<std::size_t> outlineInputOwner(std::optional<ObjectId> id) const {
        if (!id) return {};
        const auto found=hierarchy_.indices.find(*id);if (found==hierarchy_.indices.end()) return {};
        const auto index=found->second;
        if (!states_[index].inputEnabled || !states_[index].present || states_[index].held) return {};
        return states_[index].feedbackOutline?std::optional(index):std::nullopt;
    }
    void animationChanged(std::size_t index) {
        changes_.transform=changes_.opacity=true;changedIndex(index);mark(index);refreshRunning(index);
    }
    Object poseObject(std::size_t index) const {
        Object object;applyPose(states_[index].pose,object);return object;
    }
    void composeDirty() {
        if (dirtyRoots_.empty()) return;
        std::sort(dirtyRoots_.begin(),dirtyRoots_.end(),[&](auto a,auto b) { return hierarchy_.start[a]<hierarchy_.start[b]; });
        std::size_t end=0;
        for (const auto root:dirtyRoots_) {
            states_[root].marked=false;
            const auto start=hierarchy_.start[root];if (start<end) continue;
            end=hierarchy_.end[root];composeSubtree(root);
        }
        dirtyRoots_.clear();
        hoverX_.compose(changes_.transform,hierarchy_,EffectAccess{*this});
    }
    SceneHierarchy hierarchy_;
    std::vector<ObjectId> ids_,finished_,retired_;
    std::vector<State> states_;
    SlotHoverLayout hoverLayout_;
    HoverFollowXEffect hoverX_;
    ObjectAnimationEffect objectAnimations_;
    std::optional<std::size_t> hoveredAnimation_,pressedAnimation_,hoveredOutline_;
    std::vector<std::size_t> animationConfigurationsChanged_;
    bool sceneAnimationsEnabled_{true},objectAnimationsEnabled_{true};
    std::vector<std::size_t> running_,runningSnapshot_,order_,dirtyRoots_,finishedIndices_,changed_,newlyHeld_,held_;
    Changes changes_;
    Counters counters_;
    std::size_t retainedCount_{},transformedCount_{},detailDepartureCount_{};
    std::uint64_t graphRevision_{},activityRevision_{},layoutRevision_{},orderRevision_{};
    bool dirty_{true},orderDirty_{true},initialized_{};
};
using ScenePresentation=RenderingSystem::Presentation;
}
