#pragma once

#include "scene_object.hpp"
#include "native/domains/editor/image_selection_geometry.hpp"
#include "object_action.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/editor/project_edit_api.hpp"
#include "native/domains/rendering/text_system.hpp"
#include "core/transforms.hpp"
#include "slot_manager.hpp"
#include "native/managers/clock_manager.hpp"
#include "native/managers/highlight_manager.hpp"
#include <algorithm>
#include <filesystem>
#include <map>
#include <tuple>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace hud {

// Session-owned logical scene. Runtime caches and presentation derive their
// frame views from these objects; only accepted edit candidates replace them.
class SceneManager {
public:
    enum class ManagedPolicyState { NeedsReconciliation,AlreadyNormalized };
    enum class DecodedImageIntent { Restore, Select, Fixture };
    void fillSnapshot(ProbeState& snapshot,std::span<const SceneObject> objects,const ObjectGraph& graph) const;
    void fillSnapshot(ProbeState& snapshot) const { fillSnapshot(snapshot,objects_,graph_); }

    std::span<const SceneObject> objects() const { return objects_; }
    const ObjectGraph& graph() const { return graph_; }
    std::size_t objectCount() const { return objects_.size(); }
    const SceneObject& objectAt(std::size_t index) const { return objects_.at(index); }
    void pauseDisplayAnimation(std::size_t index,bool paused,std::chrono::steady_clock::time_point now) {
        auto& image=objects_[index].basic.image;
        if (!image || !image->animation || image->animation->displayPaused==paused) return;
        if (image->image) image->animation->advanceTo(now,*image->image);
        image->animation->updated=now;
        image->animation->displayPaused=paused;
    }
    const SceneObject* find(ObjectId id) const {
        const auto found=std::find_if(objects_.begin(),objects_.end(),[=](const auto& object) { return object.id==id; });
        return found==objects_.end()?nullptr:&*found;
    }
    std::vector<SceneObject> copyObjects() const { return objects_; }
    ObjectGraph copyGraph() const { return graph_; }
    template<class OnInactive> bool updatePlaybackSet(ClockManager& clock,SceneCache& cache,const Screen& screen,
        const std::map<ObjectId,std::size_t>& restorePendingRoots,OnInactive&& onInactive) {
        return clock.updatePlaybackSet(objects_,graph_,cache,screen,restorePendingRoots,std::forward<OnInactive>(onInactive));
    }
    template<class OnInactive,class IsPresented> bool updatePlaybackSet(ClockManager& clock,SceneCache& cache,
        const Screen& screen,const std::map<ObjectId,std::size_t>& restorePendingRoots,
        OnInactive&& onInactive,IsPresented&& isPresented) {
        return clock.updatePlaybackSet(objects_,graph_,cache,screen,restorePendingRoots,
            std::forward<OnInactive>(onInactive),std::forward<IsPresented>(isPresented));
    }
    template<class OnInactive> bool advanceAnimations(ClockManager& clock,SceneCache& cache,const Screen& screen,
        const std::map<ObjectId,std::size_t>& restorePendingRoots,bool includeOffscreen,OnInactive&& onInactive) {
        const auto changed=updatePlaybackSet(clock,cache,screen,restorePendingRoots,std::forward<OnInactive>(onInactive));
        return clock.advanceAnimations(objects_,graph_,cache,screen,includeOffscreen,changed);
    }
    bool advanceAnimations(ClockManager& clock,SceneCache& cache,const Screen& screen,
        bool includeOffscreen,bool changed) {
        return clock.advanceAnimations(objects_,graph_,cache,screen,includeOffscreen,changed);
    }
    bool refreshRuntimeObject(ClockManager& clock,ObjectId id,std::chrono::steady_clock::time_point now) {
        const auto found=std::find_if(objects_.begin(),objects_.end(),[=](const SceneObject& object) { return object.id==id; });
        return found!=objects_.end() && clock.refreshObject(*found,now);
    }
    bool managedPolicyDirty() const { return managedPolicyDirty_; }
    void applyManagedPolicies(const ProbeState& candidate,std::set<ObjectId>& changed) {
        std::map<ObjectId,const SavedObject*> policies;
        for (const auto& object:candidate.objects) policies.emplace(object.id,&object);
        for (auto& object:objects_) {
            const auto found=policies.find(object.id);if (found==policies.end()) continue;
            const auto& saved=*found->second;
            const auto previous=policyStamp(object);
            object.object.sortingLayer=saved.transform.sortingLayer;object.object.loadOrder=saved.transform.loadOrder;
            object.object.leftClickAllowed=saved.transform.leftClickAllowed;object.object.dragAllowed=saved.transform.dragAllowed;
            object.basic.inputGroup=saved.basic.inputGroup;object.inputPolicyVersion=saved.inputPolicyVersion;
            if (saved.disabledComponents.contains(ComponentType::InputGroup)) object.disabledComponents.insert(ComponentType::InputGroup);
            else object.disabledComponents.erase(ComponentType::InputGroup);
            if (previous!=policyStamp(object)) changed.insert(object.id);
        }
        managedPolicyDirty_=managedPolicyNewEdit_=false;
    }
    HRESULT reconcileManagedPolicy(const ProbeState* before,std::set<ObjectId>& changed) {
        if (!managedPolicyDirty_) return S_OK;
        try {
            ProbeState candidate;fillSnapshot(candidate);
            const auto code=before && managedPolicyNewEdit_?finalizePointerPolicy(*before,candidate):normalizePointerPolicy(candidate);
            if (FAILED(code)) return code;
            for (std::size_t i=0;i<objects_.size();++i) {
                auto& object=objects_[i];const auto& saved=candidate.objects[i];
                if (object.object.sortingLayer!=saved.transform.sortingLayer || object.object.loadOrder!=saved.transform.loadOrder ||
                    object.object.leftClickAllowed!=saved.transform.leftClickAllowed || object.object.dragAllowed!=saved.transform.dragAllowed ||
                    object.basic.inputGroup!=saved.basic.inputGroup || object.inputPolicyVersion!=saved.inputPolicyVersion) changed.insert(object.id);
                object.object.sortingLayer=saved.transform.sortingLayer;object.object.loadOrder=saved.transform.loadOrder;
                object.object.leftClickAllowed=saved.transform.leftClickAllowed;object.object.dragAllowed=saved.transform.dragAllowed;
                object.basic.inputGroup=saved.basic.inputGroup;object.inputPolicyVersion=saved.inputPolicyVersion;
                if (saved.disabledComponents.contains(ComponentType::InputGroup)) object.disabledComponents.insert(ComponentType::InputGroup);
                else object.disabledComponents.erase(ComponentType::InputGroup);
            }
            managedPolicyDirty_=managedPolicyNewEdit_=false;return S_OK;
        } catch (HRESULT code) {return code;} catch (const std::bad_alloc&) {return E_OUTOFMEMORY;} catch (...) {return E_INVALIDARG;}
    }
    void replaceScene(std::vector<SceneObject> objects,ObjectGraph graph,
        ManagedPolicyState policy=ManagedPolicyState::NeedsReconciliation) {
        swapScene(objects,graph);
        if (policy==ManagedPolicyState::AlreadyNormalized) managedPolicyDirty_=false;
    }
    void swapScene(std::vector<SceneObject>& objects,ObjectGraph& graph) {
        managedPolicyDirty_=true;managedPolicyNewEdit_=false;
        for (auto& object:objects) {
            normalizeSceneObjectTransform(object);
            projectImageVisual(object);
        }
        objects_.swap(objects); std::swap(graph_,graph);
    }
    void replaceGraph(ObjectGraph graph) { graph_=std::move(graph); }
    void detachStaleSlotItemSizeLinks() {
        const auto find=[this](ObjectId id) {return this->find(id);};
        for (auto& object:objects_) detachStaleSlotItemSizeLink(object,graph_,find);
    }
    bool addGraphObject(ObjectId id) { return graph_.add(id); }
    bool connectObjects(ObjectId parent,ObjectId child) { return graph_.connect(parent,child); }
    bool replaceObject(ObjectId id,SceneObject object) {
        const auto found=std::find_if(objects_.begin(),objects_.end(),[=](const auto& current) { return current.id==id; });
        if (found==objects_.end() || object.id!=id) return false;
        if (policyStamp(*found)!=policyStamp(object)) managedPolicyDirty_=managedPolicyNewEdit_=true;
        normalizeSceneObjectTransform(object);
        projectImageVisual(object); std::swap(*found,object); return true;
    }
    bool replaceObjectAndGraph(ObjectId id,SceneObject object,ObjectGraph graph) {
        const auto found=std::find_if(objects_.begin(),objects_.end(),[=](const auto& current) { return current.id==id; });
        if (found==objects_.end() || object.id!=id || !graph.contains(id)) return false;
        if (policyStamp(*found)!=policyStamp(object)) managedPolicyDirty_=managedPolicyNewEdit_=true;
        normalizeSceneObjectTransform(object);
        projectImageVisual(object); std::swap(*found,object); std::swap(graph_,graph); return true;
    }
    bool swapObject(std::size_t index,SceneObject& object) {
        if (index>=objects_.size() || object.id!=objects_[index].id) return false;
        if (policyStamp(objects_[index])!=policyStamp(object)) managedPolicyDirty_=true;
        normalizeSceneObjectTransform(object);
        projectImageVisual(object); std::swap(objects_[index],object); return true;
    }
    bool appendObject(SceneObject object) {
        managedPolicyDirty_=managedPolicyNewEdit_=true;
        if (!graph_.add(object.id)) return false;
        try {
            synchronizeObjectSize(object);
            normalizeSceneObjectTransform(object);
            projectImageVisual(object);
            objects_.push_back(std::move(object));
        }
        catch (...) { graph_.remove(object.id); throw; }
        return true;
    }
    void removeObject(ObjectId id) {
        graph_.remove(id);
        std::erase_if(objects_,[=](const auto& object) { return object.id==id; });
        std::erase_if(audio_.events,[=](const auto& binding) { return binding.objectId==id; });
        std::erase_if(eventBindings_,[=](const auto& binding) { return binding.objectId==id; });
        for (auto& object:objects_) {
            if (object.custom.item && object.custom.item->tooltip) {
                auto& tooltip=*object.custom.item->tooltip;
                if (tooltip.displayObjectId==id) tooltip.displayObjectId=0;
                if (tooltip.textObjectId==id) tooltip.textObjectId=0;
            }
            if (auto& action=object.basic.clickAction;action && isObjectAction(*action)) {
                if (auto target=parseObjectAction(action->path);target && target->id==id) {
                    const auto confirm=action->confirmBeforeRun;
                    target->id=UINT64_MAX;
                    *action=makeObjectAction(*target);action->confirmBeforeRun=confirm;
                }
            }
            if (auto& group=object.custom.objectGroup) {
                if (group->templateId==id) group->templateId=0;
                std::erase_if(group->cells,[=](const auto& entry){return entry.second==id;});
            }
            if (auto& rule=object.custom.slotPresentation;rule && rule->sourceGroupId==id) {
                rule->sourceGroupId.reset();rule->sourceEnabled=false;
            }
            if (auto& bar=object.custom.indicatorBar)
                std::erase_if(bar->cells,[=](const auto& cell){return cell.cellId==id || cell.emptyImageId==id || cell.filledImageId==id;});
            if (object.basic.childSize && object.basic.childSize->childId==id) object.basic.childSize->childId=0;
            if (auto& slot=object.custom.slot;slot && slot->itemSizeLink && slot->itemSizeLink->itemId==id)
                slot->itemSizeLink.reset();
        }
        normalizeHighlightReferences();
    }
    std::vector<ObjectId> rebaseScene(const TransformMap& world,const ObjectGraph& previousGraph,const Screen& screen) {
        const auto convert=[&](Object pose,const std::wstring& monitor) {
            const auto from=screen.forMonitor(pose.monitorId),to=screen.forMonitor(monitor);
            const auto centre=to.toLogical(from.toPixels({pose.x,pose.y}));
            pose.x=centre.x; pose.y=centre.y; pose.scale*=from.layoutFactor()/to.layoutFactor(); pose.monitorId=monitor;
            return pose;
        };
        std::vector<ObjectId> changed;
        for (auto& object:objects_) if (world.contains(object.id) &&
            previousGraph.parent(object.id)!=graph_.parent(object.id)) {
            auto root=object.id;
            while (const auto parent=graph_.parent(root)) root=*parent;
            if (!world.contains(root)) continue;
            const auto& rootPose=world.at(root);
            auto pose=convert(world.at(object.id),rootPose.monitorId);
            if (const auto parent=graph_.parent(object.id);parent && world.contains(*parent))
                pose=relativeTransform(pose,convert(world.at(*parent),rootPose.monitorId));
            const auto value=pose;
            object.object.x=wholeObjectUnit(value.x); object.object.y=wholeObjectUnit(value.y); object.object.scale=value.scale;
            object.object.rotation=wholeObjectUnit(value.rotation);
            if (!graph_.parent(object.id)) {
                if (const auto* monitor=screen.monitor(rootPose.monitorId)) object.object.monitorId=monitor->id;
            }
            changed.push_back(object.id);
        }
        return changed;
    }
    void clearObjectsAndGraph() { objects_.clear(); graph_={}; }
    bool setTransform(ObjectId id,Object value) {
        return changeObject(id,[&](SceneObject& object) {
            object.object=std::move(value);
            normalizeSceneObjectTransform(object);
        });
    }
    bool setTransformAt(std::size_t index,ObjectId id,Object value) {
        if (index>=objects_.size() || objects_[index].id!=id) return false;
        const auto previous=policyStamp(objects_[index]);
        objects_[index].object=std::move(value);
        normalizeSceneObjectTransform(objects_[index]);
        if (previous!=policyStamp(objects_[index])) managedPolicyDirty_=managedPolicyNewEdit_=true;
        return true;
    }
    bool setSlotItemSizeLink(ObjectId id,std::optional<SlotItemSizeLink> value) {
        if (const auto* slot=find(id);!slot || !slot->custom.slot || (value && !value->valid())) return false;
        return changeObject(id,[&](SceneObject& object) { object.custom.slot->itemSizeLink=std::move(value); });
    }
    bool setClickAction(ObjectId id,std::optional<LaunchAction> value) {
        return changeObject(id,[&](SceneObject& object) {
            object.basic.clickAction=std::move(value);
        });
    }
    bool setVisualPath(ObjectId id,std::wstring path) {
        if (const auto* object=find(id);!object || !object->basic.image) return false;
        return changeObject(id,[&](SceneObject& object) { if (object.basic.image) object.basic.image->path=std::move(path); });
    }
    bool setVisual(ObjectId id,std::optional<ImageComponent> visual) {
        return changeObject(id,[&](SceneObject& object) { object.basic.image=std::move(visual); });
    }
    bool setVisualImage(ObjectId id,std::shared_ptr<const DecodedImage> image) {
        if (const auto* object=find(id);!object || !object->basic.image) return false;
        return changeObject(id,[&](SceneObject& object) { object.basic.image->image=std::move(image); });
    }
    bool setAnimationState(ObjectId id,std::optional<AnimationState> animation) {
        if (const auto* object=find(id);!object || !object->basic.image) return false;
        return changeObject(id,[&](SceneObject& object) { object.basic.image->animation=std::move(animation); });
    }
    bool installDecodedImage(ObjectId id,std::shared_ptr<const DecodedImage> image,std::wstring path,
        std::wstring originalName,DecodedImageIntent intent=DecodedImageIntent::Restore) try {
        const auto* current=find(id);
        if (!current || !current->basic.image || !image) return false;
        const auto lookup=[this](ObjectId target) { return find(target); };
        auto next=*current;
        auto& visual=*next.basic.image;
        const auto previous=next.object;
        auto width=previous.width,height=previous.height;
        bool explicitSize=false;
        if (intent==DecodedImageIntent::Select) {
            if (const auto size=imageSelectionSize(graph_,next,previous,lookup,path,image->originalWidth(),image->originalHeight())) {
                width=size->first;height=size->second;explicitSize=true;
            }
        } else if (intent==DecodedImageIntent::Fixture && !previous.sizeExplicit) {
            if (visual.width==0) width=image->width;
            if (visual.height==0) height=image->height;
        }
        if (!objectGroupOwnsChild(graph_,id,lookup) &&
            !adjustCentreForResize(next.object,previous.width,previous.height,width,height)) return false;
        setObjectSize(next,width,height,explicitSize,explicitSize);
        if (next.basic.text!=current->basic.text) {
            std::wstring error;
            if (FAILED(TextSystem::prepareObjectText(next,error))) return false;
        }
        visual.image=std::move(image);
        if (visual.animation) { visual.animation->playback.restart(); visual.animation->clockActive=false; }
        visual.label=originalName.empty()?std::filesystem::path(path).filename().wstring():std::move(originalName);
        visual.path=std::move(path);
        return replaceObject(id,std::move(next));
    } catch (...) {
        return false;
    }
    bool markAnimationUpdated(ObjectId id,std::chrono::steady_clock::time_point now) {
        if (const auto* object=find(id);!object || !object->basic.image || !object->basic.image->animation) return false;
        return changeObject(id,[&](SceneObject& object) { object.basic.image->animation->updated=now; });
    }
    bool restorePlayback(ObjectId id,const std::wstring& asset,double position,std::uint64_t loops,bool finished,
        std::chrono::steady_clock::time_point now) {
        if (const auto* object=find(id);!object || !object->basic.image || !object->basic.image->animation ||
            !object->image() || object->basic.image->path!=asset) return false;
        return changeObject(id,[&](SceneObject& object) {
            auto& animation=*object.basic.image->animation;
            animation.playback.positionMs=std::min(position,object.image()->durationMs);
            animation.playback.completedLoops=loops; animation.playback.finished=finished;
            animation.updated=now;
        });
    }
    bool setName(ObjectId id,std::wstring name) {
        return changeObject(id,[&](SceneObject& object) { object.name=std::move(name); });
    }
    bool setOutlineEnabled(ObjectId id,bool enabled) {
        return changeObject(id,[&](SceneObject& object) {
            if (!object.basic.outline) object.basic.outline.emplace();
            object.basic.outline->enabled=enabled;
        });
    }
    bool setActive(ObjectId id,bool active) {
        return changeObject(id,[&](SceneObject& object) { object.object.active=active; });
    }
    bool setUpdateMs(ObjectId id,std::int32_t interval) {
        if (!validObjectUpdateMs(interval)) return false;
        const auto* current=find(id);
        if (!current) return false;
        auto candidate=*current;
        candidate.object.updateMs=interval;
        if (!validUpdateMsCombination(candidate)) return false;
        return changeObject(id,[&](SceneObject& object) { object.object.updateMs=interval; });
    }
    bool setBehindDesktopIcons(ObjectId id,bool enabled) {
        return changeObject(id,[&](SceneObject& object) { object.object.behindDesktopIcons=enabled; });
    }
    bool setDragEnabled(ObjectId id,bool enabled) {
        return changeObject(id,[&](SceneObject& object) { object.object.dragEnabled=enabled; });
    }
    bool setDragSnapAlways(ObjectId id,bool enabled) {
        return changeObject(id,[&](SceneObject& object) { object.object.dragSnapAlways=enabled; });
    }
    bool setLoadOrder(ObjectId id,std::int64_t order) {
        return changeObject(id,[&](SceneObject& object) { object.object.loadOrder=order; });
    }
    // Apply or reverse a prepared batch of unique per-layer order labels. The
    // caller validates the full batch and every index before changing any label.
    void swapPreparedLoadOrder(std::size_t index,std::int64_t& order) noexcept {
        std::swap(objects_[index].object.loadOrder,order);
    }
    bool setSortingLayer(ObjectId id,SortingLayer layer) {
        return changeObject(id,[&](SceneObject& object) { object.object.sortingLayer=layer; });
    }
    bool applyParentDisplay(ObjectId id,ParentDisplay display) {
        return changeObject(id,[&](SceneObject& object) { hud::applyParentDisplay(object.object,display); });
    }
    bool setSlotGroup(ObjectId id,SlotGroupComponent group) {
        if (!group.valid()) return false;
        const auto* object=find(id);
        if (!object || !object->slotGroup()) return false;
        return changeObject(id,[&](SceneObject& changed) {
            if (auto* current=changed.slotGroup()) *current=std::move(group);
        });
    }

    ObjectId nextObjectId() const { return nextObjectId_; }
    ObjectId reserveId() { return hud::reserveObjectId(nextObjectId_); }
    void requireIdCapacity(std::size_t count) const { hud::requireObjectIdCapacity(nextObjectId_,count); }
    void observeNextObjectId(ObjectId next) { nextObjectId_=std::max(nextObjectId_,next); }
    bool normalizeSlotGroups(std::vector<SceneObject>& objects,ObjectGraph& graph,
        const std::wstring& backgroundPath,std::set<ObjectId>& moved) {
        return SlotManager::normalizeSlotGroups(objects,graph,nextObjectId_,backgroundPath,moved);
    }
    bool normalizeSlotGroups(const std::wstring& backgroundPath,std::set<ObjectId>& moved) {
        return SlotManager::normalizeSlotGroups(objects_,graph_,nextObjectId_,backgroundPath,moved);
    }
    struct SlotMaintenance {
        bool groupsChanged{},highlightsChanged{};
        std::set<ObjectId> moved;
        HRESULT error{S_OK};
        bool statusRequired{};
        bool changed() const { return groupsChanged || highlightsChanged; }
    };
    SlotMaintenance maintainSlots(const std::wstring& backgroundPath) {
        SlotMaintenance result;
        auto previousObjects=objects_; auto previousGraph=graph_;
        for (auto& object:objects_) {
            synchronizeObjectSize(object);
            normalizeSceneObjectTransform(object);
        }
        try {
            result.groupsChanged=SlotManager::normalizeSlotGroups(objects_,graph_,nextObjectId_,backgroundPath,result.moved);
            for (auto& object:objects_) {
                synchronizeObjectSize(object);
                normalizeSceneObjectTransform(object);
            }
        } catch (HRESULT code) {
            objects_=std::move(previousObjects); graph_=std::move(previousGraph);
            result.error=code; result.statusRequired=true; return result;
        } catch (...) {
            objects_=std::move(previousObjects); graph_=std::move(previousGraph); result.error=E_FAIL; return result;
        }
        result.highlightsChanged=HighlightManager::normalizeHoverCallReferences(objects_);
        return result;
    }
    // Reuse decoded images already held by another object with the same path.
    // The caller invalidates geometry only for returned IDs before drawing.
    std::vector<ObjectId> reuseLoadedImages() {
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> loaded;
        for (const auto& object:objects_) if (object.basic.image && object.image())
            loaded[object.basic.image->path]=object.image();
        std::vector<ObjectId> changed;
        for (auto& object:objects_) if (object.basic.image && !object.image()) {
            if (const auto image=loaded.find(object.basic.image->path);image!=loaded.end()) {
                object.basic.image->image=image->second; changed.push_back(object.id);
            }
        }
        return changed;
    }
    bool normalizeHighlightReferences() {
        return HighlightManager::normalizeHoverCallReferences(objects_);
    }

    const ImageVisualMap& imageVisuals() const { return imageVisuals_; }
    const std::vector<AssetParticleDefinition>& particleDefinitions() const { return particleDefinitions_; }
    const std::vector<ParticleEventBinding>& eventBindings() const { return eventBindings_; }
    void setParticleState(std::vector<AssetParticleDefinition> definitions,std::vector<ParticleEventBinding> bindings) {
        particleDefinitions_=std::move(definitions);eventBindings_=std::move(bindings);
    }
    const AudioSceneState& audioState() const { return audio_; }
    void setAudioState(AudioSceneState value) { audio_=std::move(value); }
    void cloneParticleEventBindings(const std::map<ObjectId,ObjectId>& copiedIds) {
        const auto clone=[&](auto& bindings) {
            const auto original=bindings.size();
            for (std::size_t index=0;index<original;++index) {
                auto binding=bindings[index];
                const auto copied=copiedIds.find(binding.objectId);
                if (copied==copiedIds.end()) continue;
                binding.objectId=copied->second;
                if (std::ranges::find(bindings,binding)==bindings.end()) bindings.push_back(binding);
            }
        };
        clone(audio_.events);
        clone(eventBindings_);
    }
    bool setImageVisual(const std::wstring& path,ImageVisualTransform value) {
        if (path.empty() || !value.valid()) return false;
        const auto key=imageVisualIdentity(path);
        std::vector<ImageComponent*> affected;
        for (auto& object:objects_) if (object.basic.image && imageVisualIdentity(object.basic.image->path)==key)
            affected.push_back(&*object.basic.image);
        if (value.isDefault()) imageVisuals_.erase(key);
        else imageVisuals_[key]=value;
        for (auto* image:affected) {
            image->offsetX=value.offsetX;image->offsetY=value.offsetY;image->scale=value.scale;
        }
        return true;
    }
    void setImageVisuals(ImageVisualMap value) { swapImageVisuals(value); }
    std::vector<ObjectId> swapImageVisuals(ImageVisualMap& value) {
        std::vector<std::pair<SceneObject*,ImageVisualTransform>> projection;
        for (auto& object:objects_) if (object.basic.image) {
            const auto& image=*object.basic.image;
            const auto visual=imageVisualFor(value,image.path);
            if (visual!=ImageVisualTransform{image.offsetX,image.offsetY,image.scale})
                projection.emplace_back(&object,visual);
        }
        std::vector<ObjectId> affected;
        affected.reserve(projection.size());
        imageVisuals_.swap(value);
        for (const auto& [object,visual]:projection) {
            auto& image=*object->basic.image;
            image.offsetX=visual.offsetX;image.offsetY=visual.offsetY;image.scale=visual.scale;
            affected.push_back(object->id);
        }
        return affected;
    }

private:
    static std::tuple<SortingLayer,std::int64_t,bool,bool,bool,bool,std::uint32_t,bool,bool> policyStamp(const SceneObject& object) {
        return std::tuple{object.object.sortingLayer,object.object.loadOrder,object.object.leftClickAllowed,object.object.dragAllowed,
            object.basic.inputGroup.has_value(),object.componentEnabled(ComponentType::InputGroup),object.inputPolicyVersion,
            object.custom.slot.has_value(),object.custom.indicatorBar && object.custom.indicatorBar->kind==IndicatorBarKind::Air};
    }
    template<class Change> bool changeObject(ObjectId id,Change&& change) {
        const auto found=std::find_if(objects_.begin(),objects_.end(),[=](const auto& object) { return object.id==id; });
        if (found==objects_.end()) return false;
        const auto previous=policyStamp(*found);
        change(*found);if (previous!=policyStamp(*found)) managedPolicyDirty_=managedPolicyNewEdit_=true;
        projectImageVisual(*found); return true;
    }
    void projectImageVisual(SceneObject& object) const {
        if (!object.basic.image) return;
        const auto value=imageVisualFor(imageVisuals_,object.basic.image->path);
        object.basic.image->offsetX=value.offsetX;
        object.basic.image->offsetY=value.offsetY;
        object.basic.image->scale=value.scale;
    }
    std::vector<SceneObject> objects_{SceneObject::createItem()};
    ObjectGraph graph_;
    bool managedPolicyDirty_{true},managedPolicyNewEdit_{};
    ObjectId nextObjectId_{1};
    ImageVisualMap imageVisuals_;
    std::vector<AssetParticleDefinition> particleDefinitions_;
    std::vector<ParticleEventBinding> eventBindings_;
    AudioSceneState audio_;
};

}
