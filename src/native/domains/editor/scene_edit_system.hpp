#pragma once
#include "native/domains/persistence/state_core.hpp"
#include "object_group_session.hpp"
#include "edit_save_timing.hpp"
#include "project_edit_api.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/scene_manager.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <tuple>
#include <deque>
#include <utility>
#include <vector>

namespace hud {
namespace scene_edit_detail {
using PreviewKey=std::tuple<ObjectId,unsigned,unsigned>;
// Compare persisted values without serializing the scene or copying runtime
// text/image owners. Animation clocks and prepared text are not saved values.
inline bool matchesPreviewBase(const SceneObject& current,const SavedObject& saved,const ImageVisualMap& visuals) {
    if (current.id!=saved.id || current.object!=saved.transform ||
        current.custom.slot!=saved.custom.slot || current.custom.item!=saved.custom.item ||
        current.custom.objectGroup!=saved.custom.objectGroup ||
        current.custom.slotPresentation!=saved.custom.slotPresentation ||
        current.basic.hoverSend!=saved.basic.hoverSend || current.basic.hoverReceive!=saved.basic.hoverReceive ||
        current.basic.animation!=saved.basic.animation ||
        current.basic.hoverFeedback!=saved.basic.hoverFeedback || current.basic.inputGroup!=saved.basic.inputGroup ||
        current.inputPolicyVersion!=saved.inputPolicyVersion ||
        current.basic.audioPlayback!=saved.basic.audioPlayback ||
        current.basic.particlePlayback!=saved.basic.particlePlayback ||
        current.custom.indicatorBar!=saved.custom.indicatorBar || current.custom.clock!=saved.custom.clock ||
        current.custom.clockText!=saved.custom.clockText || current.disabledComponents!=saved.disabledComponents ||
        current.name!=saved.name || current.basic.outline!=saved.basic.outline ||
        current.basic.rectangle!=saved.basic.rectangle || current.basic.text!=saved.basic.text || current.basic.childSize!=saved.basic.childSize ||
        current.basic.clickAction!=saved.basic.clickAction || current.basic.editExposure!=saved.basic.editExposure ||
        current.basic.image.has_value()!=saved.basic.image.has_value()) return false;
    if (!saved.basic.image) return true;
    const auto& image=*current.basic.image; const auto& base=*saved.basic.image;
    const auto visual=imageVisualFor(visuals,base.path);
    return image.path==base.path && image.width==base.width && image.height==base.height &&
        image.cropTop==base.cropTop && image.cropBottom==base.cropBottom &&
        image.cropLeft==base.cropLeft && image.cropRight==base.cropRight &&
        image.pixelGrid==base.pixelGrid && image.shadow==base.shadow && image.colorFill==base.colorFill &&
        image.filterMode==base.filterMode && image.nineSlice==base.nineSlice &&
        image.flipX==base.flipX && image.flipY==base.flipY &&
        image.offsetX==visual.offsetX && image.offsetY==visual.offsetY && image.scale==visual.scale &&
        (image.animation?std::optional(image.animation->playback.speed):std::nullopt)==base.animationSpeed;
}
inline HRESULT restorePreviewObject(const SavedObject& saved,const SceneObject* current,
    const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,const ImageVisualMap& visuals,SceneObject& restored) {
    restored=restoreObject(saved);
    if (restored.basic.image) {
        const auto visual=imageVisualFor(visuals,restored.basic.image->path);
        restored.basic.image->offsetX=visual.offsetX;restored.basic.image->offsetY=visual.offsetY;restored.basic.image->scale=visual.scale;
    }
    if (current) {
        restored.preparedText=current->preparedText;
        restored.textWidth=current->textWidth; restored.textHeight=current->textHeight;
    }
    if (restored.basic.image) {
        auto& image=*restored.basic.image;
        if (current && current->basic.image && current->basic.image->path==image.path) {
            image.image=current->basic.image->image; image.label=current->basic.image->label;
            if (image.animation && current->basic.image->animation) {
                const auto speed=image.animation->playback.speed;
                image.animation=current->basic.image->animation;
                if (image.image && speed!=image.animation->playback.speed)
                    image.animation->advanceTo(std::chrono::steady_clock::now(),*image.image);
                image.animation->playback.speed=speed;
            }
        } else {
            if (const auto found=images.find(image.path);found!=images.end()) image.image=found->second;
            image.label=image.image && !image.image->originalName.empty()?image.image->originalName:
                std::filesystem::path(image.path).filename().wstring();
        }
    }
    if (current && current->basic.text==restored.basic.text) return S_OK;
    std::wstring error;
    return prepareObjectText(restored,error,false,current!=nullptr);
}
// A property edit swaps only changed objects. Composition changes additionally
// swap the vector/graph; ScenePresentation remaps its existing states by ID.
// The swapped-out values remain here until display accepts the patch, so a
// failed synchronization can reverse it without reinstalling the scene.
struct PreviewObjectPatch {
    std::vector<std::pair<std::size_t,SceneObject>> changed;
    std::optional<std::vector<SceneObject>> composition;
    std::optional<ObjectGraph> graph;
    std::optional<ImageVisualMap> imageVisuals;
    bool structural() const { return composition.has_value(); }
    bool empty() const { return !composition && changed.empty() && !imageVisuals; }
    HRESULT prepare(const ProbeState& base,std::span<const SceneObject> current,const ObjectGraph& currentGraph,
        const std::map<std::wstring,std::shared_ptr<const DecodedImage>>& images,const ImageVisualMap& currentVisuals) {
        if (base.imageVisuals!=currentVisuals) imageVisuals=base.imageVisuals;
        bool structure=base.objects.size()!=current.size();
        if (!structure) for (std::size_t i=0;i<current.size();++i)
            if (current[i].id!=base.objects[i].id ||
                current[i].custom.slot.has_value()!=base.objects[i].custom.slot.has_value() ||
                current[i].custom.item.has_value()!=base.objects[i].custom.item.has_value() ||
                current[i].custom.objectGroup.has_value()!=base.objects[i].custom.objectGroup.has_value() ||
                current[i].custom.slotPresentation.has_value()!=base.objects[i].custom.slotPresentation.has_value() ||
                current[i].basic.hoverSend.has_value()!=base.objects[i].basic.hoverSend.has_value() ||
                current[i].basic.hoverReceive.has_value()!=base.objects[i].basic.hoverReceive.has_value() ||
                current[i].custom.indicatorBar.has_value()!=base.objects[i].custom.indicatorBar.has_value()) {
                structure=true; break;
            }
        structure=structure || base.links.size()!=currentGraph.links().size() ||
            std::any_of(base.links.begin(),base.links.end(),[&](const auto& link) { return !currentGraph.links().contains(link); });
        if (structure) {
            std::map<ObjectId,const SceneObject*> existing;
            for (const auto& object:current) existing.emplace(object.id,&object);
            composition.emplace(); composition->reserve(base.objects.size()); graph.emplace();
            for (const auto& saved:base.objects) {
                const auto found=existing.find(saved.id);
                const auto* previous=found==existing.end()?nullptr:found->second;
                if (previous && matchesPreviewBase(*previous,saved,base.imageVisuals)) composition->push_back(*previous);
                else {
                    SceneObject restored;
                    const auto code=restorePreviewObject(saved,previous,images,base.imageVisuals,restored);
                    if (FAILED(code)) return code;
                    composition->push_back(std::move(restored));
                }
                if (!graph->add(saved.id)) return E_INVALIDARG;
            }
            for (const auto& link:base.links) if (!graph->connect(link.parent,link.child)) return E_INVALIDARG;
            std::set<ObjectId> resized;
            if (!resolveChildSizes(*composition,*graph,ChildSizeLinkPolicy::RejectInvalid,&resized)) return E_INVALIDARG;
            for (auto& object:*composition) if (resized.contains(object.id) && object.basic.text) {
                std::wstring error;
                const auto code=prepareObjectText(object,error,false);
                if (FAILED(code)) return code;
            }
        } else for (std::size_t i=0;i<current.size();++i) {
            if (matchesPreviewBase(current[i],base.objects[i],base.imageVisuals)) continue;
            SceneObject restored;
            const auto code=restorePreviewObject(base.objects[i],&current[i],images,base.imageVisuals,restored);
            if (FAILED(code)) return code;
            changed.emplace_back(i,std::move(restored));
        }
        if (!structure && (std::any_of(base.objects.begin(),base.objects.end(),[](const auto& object){return object.basic.childSize.has_value();}) ||
            std::any_of(current.begin(),current.end(),[](const auto& object){return object.basic.childSize.has_value();}))) {
            std::vector<SceneObject> candidate(current.begin(),current.end());
            std::set<std::size_t> affectedIndices;
            for (auto& [index,object]:changed) {
                candidate[index]=std::move(object);
                affectedIndices.insert(index);
            }
            changed.clear();
            std::set<ObjectId> resized;
            if (!resolveChildSizes(candidate,currentGraph,ChildSizeLinkPolicy::RejectInvalid,&resized)) return E_INVALIDARG;
            for (std::size_t i=0;i<candidate.size();++i) if (resized.contains(candidate[i].id)) {
                affectedIndices.insert(i);
                if (candidate[i].basic.text) {
                    std::wstring error;
                    const auto code=prepareObjectText(candidate[i],error,false);
                    if (FAILED(code)) return code;
                }
            }
            for (const auto index:affectedIndices) changed.emplace_back(index,std::move(candidate[index]));
        }
        return S_OK;
    }
    void swapWith(std::vector<SceneObject>& objects,ObjectGraph& relationships) {
        if (composition) { objects.swap(*composition); std::swap(relationships,*graph); }
        else for (auto& [index,object]:changed) std::swap(objects[index],object);
    }
    void swapWith(SceneManager& scene) {
        if (composition) scene.swapScene(*composition,*graph);
        else for (auto& [index,object]:changed) scene.swapObject(index,object);
        if (imageVisuals) scene.swapImageVisuals(*imageVisuals);
    }
};
inline std::optional<PreviewKey> projectPreviewKey(const ProjectEditRequest& request) {
    const auto id=request.targets.size()==1?*request.targets.begin():0;
    if (const auto* field=std::get_if<ProjectPatchProperty>(&request.value)) {
        if (continuousProjectProperty(field->property)) return PreviewKey{id,0,static_cast<unsigned>(field->property)};
    }
    if (const auto* text=std::get_if<ProjectPatchText>(&request.value);text && std::holds_alternative<double>(text->value.value))
        return PreviewKey{id,1,static_cast<unsigned>(text->value.property)};
    if (const auto* image=std::get_if<ProjectPatchImageShadow>(&request.value);image && std::holds_alternative<double>(image->value.value))
        return PreviewKey{id,3,static_cast<unsigned>(image->value.property)};
    return {};
}
}

// Session-only owner. Both sides of at most 20 scene edits share immutable
// decoded resources; no history snapshots or cursor are written to disk.
class SceneEditSystem {
public:
    using GroupSession=std::shared_ptr<const PublicObjectGroupSession>;
    const PublicObjectGroupSession& objectGroupSession() const {
        static const PublicObjectGroupSession empty;
        return groupSession_?*groupSession_:empty;
    }
    void endObjectGroupSession() {
        groupSession_.reset();
        for (auto& entry:entries_) {
            entry.beforeGroupSession.reset();
            entry.afterGroupSession.reset();
        }
    }
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    // The CLI edits an isolated candidate using the same logical scene removal
    // and ownership validation as the native editor, before its normal journal.
    static HRESULT removeObjects(ProbeState& state,const std::set<ObjectId>& targets,
        std::set<ObjectId>& removed,std::wstring& message) {
        try {
            if (targets.empty() || targets.size()>stateLimits::objects) throw E_INVALIDARG;
            std::vector<SceneObject> objects;objects.reserve(state.objects.size());
            ObjectGraph graph;
            for (const auto& saved:state.objects) {
                if (!graph.add(saved.id)) throw E_INVALIDARG;
                auto object=restoreObject(saved);
                objects.push_back(std::move(object));
            }
            for (const auto& link:state.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
            std::set<ObjectId> subtree;
            for (const auto id:targets) {
                if (!graph.contains(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                const auto children=SlotManager::sceneSubtree(graph,id);
                subtree.insert(id);subtree.insert(children.begin(),children.end());
            }
            const auto workspace=asset_script::readWorkspace(state);
            const auto references=asset_script::objectDeletionBlockers(workspace,subtree);
            if (!references.empty()) {
                const auto& reference=references.front();
                message=L"스크립트 '"+asset_script::wide(reference.scriptId)+L"'의 "+
                    asset_script::objectRemovalReferenceLabel(reference)+
                    L"가 삭제 대상 #"+std::to_wstring(reference.objectId)+L"를 참조합니다. 해당 정의를 먼저 정리하세요.";
                return E_ACCESSDENIED;
            }
            const auto first=std::find_if(state.objects.begin(),state.objects.end(),
                [&](const auto& object){return object.id==*targets.begin();});
            const auto index=static_cast<std::size_t>(std::distance(state.objects.begin(),first));
            SceneManager scene;scene.observeNextObjectId(state.nextObjectId);
            scene.setImageVisuals(state.imageVisuals);
            scene.setParticleState(state.particleDefinitions,state.eventBindings);
            scene.setAudioState(state.audio);
            scene.replaceScene(std::move(objects),std::move(graph));
            for (const auto id:subtree) scene.removeObject(id);
            std::set<ObjectId> moved;
            scene.normalizeSlotGroups({},moved);
            auto next=state;scene.fillSnapshot(next);
            next.selectedId=next.objects.empty()?UINT64_MAX:next.objects[std::min(index,next.objects.size()-1)].id;
            const auto owner=targets.size()==1?asset_script::objectOwner(workspace,*targets.begin()):std::string{};
            asset_script::reconcileWorkspace(next,&state,owner,{},subtree);
            SceneEditTransaction edit;edit.before=state;
            if (const auto code=edit.prepare(std::move(next));FAILED(code)) return code;
            state=std::move(edit.candidate);removed=std::move(subtree);
            return S_OK;
        } catch (HRESULT code) { return code; }
          catch (...) { return E_INVALIDARG; }
    }
#endif
    using Images=std::map<std::wstring,std::shared_ptr<const DecodedImage>>;
    using PreviewKey=std::tuple<ObjectId,unsigned,unsigned>;
    struct SaveCandidate {
        SceneEditTransaction edit;
        Images images;
        std::uint64_t sequence{};
        bool historyRecorded{};
    };
    struct PreparedCandidate {
        HRESULT code{S_OK};
        SceneEditTransaction edit;
    };
    template<class Invalidate,class Present> static bool restorePreviewDisplay(
        scene_edit_detail::PreviewObjectPatch& patch,SceneManager& scene,
        std::string& metadata,std::string& beforeMetadata,
        Invalidate&& invalidate,Present&& present) {
        patch.swapWith(scene); metadata.swap(beforeMetadata);
        bool restored=false;
        try { invalidate(); restored=present(); } catch (...) {}
        if (!restored) {
            patch.swapWith(scene); metadata.swap(beforeMetadata);
            try { invalidate(); present(); } catch (...) {}
        }
        return restored;
    }
    PreparedCandidate prepareCandidate(const ProbeState& snapshot,HRESULT slotPreparationError=S_OK) const {
        PreparedCandidate result;
        result.edit.before=acceptedState()?*acceptedState():snapshot;
        // Native admission records resource leases from the accepted immutable snapshots.
        result.code=FAILED(slotPreparationError)?slotPreparationError:
            result.edit.prepare(snapshot,SceneEditTransaction::ResourceLeases::Skip);
        return result;
    }
    static PreparedCandidate prepareHistoryCandidate(const ProbeState& current,ProbeState next) {
        PreparedCandidate result; result.edit.before=current;
        result.code=result.edit.prepare(std::move(next)); return result;
    }
    // ProbeState is a lazy compatibility view. The immutable snapshot is the
    // sole accepted/durable owner; interactive input never materializes it.
    const ProbeState* acceptedState() const {
        if (!acceptedSnapshot_) return nullptr;
        if (!accepted_) accepted_=acceptedSnapshot_->materialize();
        return &*accepted_;
    }
    const ProbeState* durableState() const {
        if (!durableSnapshot_) return nullptr;
        if (!durable_) durable_=durableSnapshot_->materialize();
        return &*durable_;
    }
    const SceneSnapshot::Ref& acceptedSnapshot() const { return acceptedSnapshot_; }
    const SceneSnapshot::Ref& durableSnapshot() const { return durableSnapshot_; }
    std::uint64_t acceptedGeneration() const { return acceptedSnapshot_?acceptedSnapshot_->generation():0; }
    std::uint64_t durableGeneration() const { return durableSnapshot_?durableSnapshot_->generation():0; }
    const Images& acceptedImages() const { return acceptedImages_; }
    const Images& durableImages() const { return durableImages_; }
    void setAcceptedState(ProbeState state) {
        auto snapshot=SceneSnapshot::fromState(state);
        if (acceptedSnapshot_ && snapshot->header().sceneId!=acceptedSnapshot_->header().sceneId) endObjectGroupSession();
        acceptedSnapshot_=std::move(snapshot);
        accepted_=std::move(state);
    }
    void setAcceptedImages(Images images) { acceptedImages_=std::move(images); }
    void setAccepted(ProbeState state,Images images) {
        setAcceptedState(std::move(state)); acceptedImages_=std::move(images);
    }
    void setDurable(ProbeState state,Images images) {
        durableSnapshot_=SceneSnapshot::fromState(state); durable_=std::move(state); durableImages_=std::move(images);
        if (interactiveEnabled_ && !interactiveDirty()) interactivePending_=false;
    }
    void acceptDurableScene(const ProbeState& state,const Images& images,SceneSnapshot::Ref prepared={}) {
        if (prepared) {
            if (acceptedSnapshot_ && prepared->header().sceneId!=acceptedSnapshot_->header().sceneId) endObjectGroupSession();
            acceptedSnapshot_=std::move(prepared);
            durableSnapshot_=acceptedSnapshot_;
            accepted_.reset(); durable_.reset();
        } else {
            setAcceptedState(state); durableSnapshot_=acceptedSnapshot_; durable_=state;
        }
        durableImages_=images; acceptedImages_=images;
        resetInteractiveSave();
    }
    void restoreAcceptedFromDurable() {
        acceptedSnapshot_=durableSnapshot_; accepted_=durable_; acceptedImages_=durableImages_;
    }
    struct SnapshotSave {
        SceneSnapshot::Ref snapshot;
        std::uint64_t sequence{};
        Images images;
    };
    bool interactiveEnabled() const { return interactiveEnabled_; }
    bool interactiveSavePending() const { return interactivePending_; }
    bool interactiveSaveInFlight() const { return interactiveFlight_.has_value(); }
    bool interactiveDirty() const {
        return interactiveEnabled_ && acceptedSnapshot_ &&
            (!durableSnapshot_ || acceptedSnapshot_->header().sceneId!=durableSnapshot_->header().sceneId ||
                acceptedGeneration()>durableGeneration());
    }
    HRESULT interactiveSaveError() const { return interactiveError_; }
    bool interactiveConflict() const { return interactiveConflict_; }
    bool editBarrier() const { return editBarrier_; }
    void setEditBarrier(bool value) { editBarrier_=value; }
    void resetInteractiveSave() {
        interactiveEnabled_=interactivePending_=interactiveConflict_=false;
        interactiveFlight_.reset(); interactiveError_=S_OK;
        lastInputAt_=retryAt_=0; retryAttempt_=0; editBarrier_=false;
    }
    void acceptInteractive(SceneSnapshot::Ref next,std::string interaction,std::uint64_t now,bool recordEdit=true,
        GroupSession groupSession={}) {
        if (!next) return;
        const auto before=acceptedSnapshot_;
        if (recordEdit && before) recordSnapshot(before,next,std::move(interaction),true,{},groupSession);
        if (groupSession) groupSession_=std::move(groupSession);
        acceptedSnapshot_=std::move(next); accepted_.reset();
        // A gesture/native-field candidate already recorded at acceptance is
        // included in this cumulative snapshot. Keep only the newest pending
        // write; admitted atomic writes and history traversal owners stay put.
        if (latestSave_ && latestSave_->historyRecorded &&
            latestSave_->edit.candidate.sceneId==acceptedSnapshot_->header().sceneId &&
            latestSave_->edit.candidate.generation<=acceptedGeneration()) latestSave_.reset();
        interactiveEnabled_=interactivePending_=true;
        lastInputAt_=now;
    }
    struct EditSelection {
        std::set<ObjectId> ids;
        std::optional<ObjectId> primary;
    };
    struct SelectionChange { EditSelection before,after; };
    void acceptNative(SceneSnapshot::Ref next,Images images,std::uint64_t now,bool recordEdit,
        std::optional<SelectionChange> selection={},std::string interaction={},GroupSession groupSession={}) {
        if (!next) return;
        if (recordEdit && acceptedSnapshot_)
            recordSnapshot(acceptedSnapshot_,next,std::move(interaction),false,std::move(selection),groupSession);
        acceptInteractive(std::move(next),{},now,false);
        if (groupSession) groupSession_=std::move(groupSession);
        if (recordEdit) try { retainLatestHistoryImages(images); } catch (...) { clear(); }
        acceptedImages_=std::move(images);
    }
    SceneSnapshot::Ref nextInteractiveSave(std::uint64_t now,bool force=false) const {
        if (!interactivePending_ || interactiveFlight_ || interactiveConflict_ || !acceptedSnapshot_ ||
            (!force && now<retryAt_)) return {};
        if (!force && now-lastInputAt_<static_cast<std::uint64_t>(interactiveSaveQuietPeriod.count())) return {};
        return acceptedSnapshot_;
    }
    std::optional<std::uint64_t> interactiveSaveDue(std::uint64_t now) const {
        if (!interactivePending_ || interactiveFlight_ || interactiveConflict_ || !acceptedSnapshot_) return {};
        return std::max(now,std::max(retryAt_,lastInputAt_+static_cast<std::uint64_t>(interactiveSaveQuietPeriod.count())));
    }
    void admitInteractiveSave(SceneSnapshot::Ref snapshot,std::uint64_t sequence) {
        interactiveFlight_=SnapshotSave{std::move(snapshot),sequence,acceptedImages_}; interactivePending_=false;
    }
    void admitProvisionalNativeSave(SceneSnapshot::Ref snapshot,std::uint64_t sequence,Images images) noexcept {
        // Reserve the same single writer slot while the preceding accepted
        // scene and its pending autosave remain available for rollback.
        interactiveFlight_.emplace(SnapshotSave{std::move(snapshot),sequence,std::move(images)});
    }
    void bindProvisionalNativeSave(std::uint64_t sequence) noexcept {
        if (interactiveFlight_ && !interactiveFlight_->sequence) interactiveFlight_->sequence=sequence;
    }
    void discardProvisionalNativeSave(std::uint64_t sequence) noexcept {
        if (interactiveFlight_ && interactiveFlight_->sequence==sequence) interactiveFlight_.reset();
    }
    bool completeInteractiveSave(std::uint64_t sequence,HRESULT code,bool superseded,std::uint64_t now) {
        if (!interactiveFlight_ || interactiveFlight_->sequence!=sequence) return false;
        auto completed=std::move(*interactiveFlight_); interactiveFlight_.reset();
        const auto& saved=completed.snapshot;
        if (!acceptedSnapshot_ || saved->header().sceneId!=acceptedSnapshot_->header().sceneId) return true;
        if (SUCCEEDED(code) && !superseded) {
            if (!durableSnapshot_ || durableSnapshot_->header().sceneId!=saved->header().sceneId ||
                durableGeneration()<saved->generation()) {
                durableSnapshot_=saved; durable_.reset(); durableImages_=std::move(completed.images);
            }
            interactiveError_=S_OK; retryAttempt_=0; retryAt_=0;
            interactivePending_=interactiveDirty();
        } else {
            failInteractiveSave(FAILED(code)?code:E_ABORT,now);
        }
        return true;
    }
    void failInteractiveSave(HRESULT code,std::uint64_t now) {
        interactivePending_=true; interactiveError_=code;
        interactiveConflict_=code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) ||
            code==HRESULT_FROM_WIN32(ERROR_INVALID_DATA) || code==HRESULT_FROM_WIN32(ERROR_CRC) || code==E_ACCESSDENIED;
        constexpr std::uint64_t delays[]{1000,2000,4000,8000,30000};
        retryAt_=now+delays[std::min<std::size_t>(retryAttempt_,std::size(delays)-1)];
        if (retryAttempt_<std::size(delays)-1) ++retryAttempt_;
    }
    bool retryInteractiveSave(std::uint64_t now) {
        if (interactiveConflict_ || !interactiveDirty()) return false;
        interactivePending_=true; retryAt_=now; return true;
    }
    bool hasInFlightSave() const { return inFlightSave_.has_value(); }
    bool hasLatestSave() const { return latestSave_.has_value(); }
    bool hasAdmittedSaveAfter(std::string_view sceneId,std::uint64_t generation) const {
        if (interactiveEnabled_ && acceptedSnapshot_ && acceptedSnapshot_->header().sceneId==sceneId &&
            acceptedGeneration()>generation) return true;
        const auto admitted=[&](const auto& owner) {
            return owner && owner->edit.candidate.sceneId==sceneId &&
                owner->edit.candidate.generation>generation;
        };
        return admitted(inFlightSave_) || admitted(latestSave_);
    }
    std::optional<std::uint64_t> latestSaveGeneration() const {
        return latestSave_?std::optional(latestSave_->edit.candidate.generation):std::nullopt;
    }
    void queueLatestSave(SceneEditTransaction edit,Images images,bool historyRecorded=false) {
        latestSave_=SaveCandidate{std::move(edit),std::move(images),0,historyRecorded};
    }
    void discardLatestSave() { latestSave_.reset(); }
    void discardObsoleteLatest(const ProbeState& scene) {
        if (latestSave_ && latestSave_->edit.candidate.sceneId==scene.sceneId &&
            latestSave_->edit.candidate.generation<=scene.generation) latestSave_.reset();
    }
    const SaveCandidate* prepareLatestSave() {
        if (!latestSave_) return nullptr;
        auto& candidate=*latestSave_;
        if (durableState()) candidate.edit.before=*durableState();
        candidate.edit.leases=sceneResourcePaths(candidate.edit.before);
        const auto after=sceneResourcePaths(candidate.edit.candidate);
        candidate.edit.leases.insert(candidate.edit.leases.end(),after.begin(),after.end());
        return &candidate;
    }
    void admitLatestSave(std::uint64_t sequence) {
        if (!latestSave_) return;
        latestSave_->sequence=sequence;
        inFlightSave_=std::move(latestSave_); latestSave_.reset();
    }
    std::optional<SaveCandidate> completeInFlightSave(std::uint64_t sequence) {
        if (!inFlightSave_ || inFlightSave_->sequence!=sequence) return {};
        auto completed=std::move(*inFlightSave_); inFlightSave_.reset();
        return completed;
    }
    void appendSavePins(std::vector<std::wstring>& pins) const {
        std::set<const SceneSnapshot*> visited;
        for (const auto& snapshot:{acceptedSnapshot_,durableSnapshot_,interactiveFlight_?interactiveFlight_->snapshot:SceneSnapshot::Ref{}})
            if (snapshot && visited.insert(snapshot.get()).second) snapshot->appendResourcePaths(pins);
        for (const auto* candidate:{&inFlightSave_,&latestSave_}) if (*candidate)
            pins.insert(pins.end(),(*candidate)->edit.leases.begin(),(*candidate)->edit.leases.end());
        objectGroupSession().appendResourcePaths(pins);
    }
    struct Preview {
        ProbeState before;
        Images images;
        std::map<PreviewKey,ProjectEditRequest> fields;
    };
    static std::optional<ProjectEditResult> validateTargets(const ProjectEditRequest& request,
        std::span<const SceneObject> objects,const std::map<ObjectId,std::size_t>& indices,
        std::optional<ObjectId> parent) {
        (void)objects;
        const auto reject=[](HRESULT code,const wchar_t* message) {
            return ProjectEditResult{code,ProjectEditPhase::Rejected,false,message};
        };
        if (parent && !indices.contains(*parent))
            return reject(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"새 객체의 부모가 더 이상 없습니다.");
        for (const auto id:request.targets) {
            const auto found=indices.find(id);
            if (found==indices.end()) return reject(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"편집 대상 객체가 없습니다.");
        }
        return {};
    }

    bool hasPreview() const { return preview_.has_value(); }
    bool previewApplying() const { return previewApplying_; }
    bool previewRestoring() const { return previewRestoring_; }
    bool previewChanged() const { return previewChanged_; }
    void setPreviewApplying(bool value) { previewApplying_=value; }
    void setPreviewRestoring(bool value) { previewRestoring_=value; }
    void clearPreviewChanged() { previewChanged_=false; }
    void markPreviewChanged() { if (previewApplying_) previewChanged_=true; }
    const ProbeState* previewBase() const { return preview_?&preview_->before:nullptr; }
    const Images* previewImages() const { return preview_?&preview_->images:nullptr; }
    void beginPreview(ProbeState before,std::span<const SceneObject> objects) {
        preview_.emplace(); preview_->before=std::move(before);
        for (const auto& object:objects) if (object.basic.image && !object.basic.image->path.empty())
            preview_->images[object.basic.image->path]=object.image();
    }
    void advancePreviewBase(ProbeState before,Images images) {
        if (!preview_) return;
        preview_->before=std::move(before); preview_->images=std::move(images);
    }
    Preview takePreview() { auto value=std::move(*preview_); preview_.reset(); return value; }
    void restorePreview(Preview value) { preview_=std::move(value); }
    void clearPreview() { preview_.reset(); }
    bool previewEmpty() const { return preview_ && preview_->fields.empty(); }
    std::size_t previewFieldCount() const { return preview_?preview_->fields.size():0; }
    bool hasPreviewField(const PreviewKey& key) const { return preview_ && preview_->fields.contains(key); }
    const ProjectEditRequest* previewField(const PreviewKey& key) const {
        if (!preview_) return nullptr;
        const auto found=preview_->fields.find(key);
        return found==preview_->fields.end()?nullptr:&found->second;
    }
    std::vector<ProjectEditRequest> previewRequests() const {
        std::vector<ProjectEditRequest> result;
        if (preview_) { result.reserve(preview_->fields.size());
            for (const auto& [_,request]:preview_->fields) result.push_back(request); }
        return result;
    }
    void rememberPreviewField(const PreviewKey& key,ProjectEditRequest request) {
        preview_->fields.insert_or_assign(key,std::move(request));
    }
    void clearEmptyPreview() { if (previewEmpty()) clearPreview(); }

    // A traversal holds the history cursor until the scene writer reports a
    // durable result. A rejected or rolled-back write leaves it untouched.
    bool traversalPending() const { return traversal_.has_value(); }
    bool traversalMatches(std::uint64_t generation) const {
        return traversal_ && traversal_->generation==generation;
    }
    bool traversalRedo() const { return traversal_ && traversal_->redo; }
    void beginTraversal(bool redo,std::uint64_t generation) { traversal_=Traversal{redo,generation}; }
    void clearTraversal() { traversal_.reset(); }

    // A queued image, component or history edit owns a bounded receipt independently of
    // the window that displays its response. Durable is set only by the scene
    // writer's acknowledgement for the corresponding generation.
    bool prepareImageReceiptAdmission() {
        pruneConsumedReceipts();
        if (activeReceipt_ && !activeReceipt_->consumed)
            receipts_[activeReceipt_->receipt.operation]=*activeReceipt_;
        activeReceipt_.reset();
        return receipts_.size()<64 && receiptSequence_!=UINT64_MAX;
    }
    enum class ImageAdmissionCleanup { None, CancelLoad, RestoreComposition };
    struct ImageAdmission {
        ProjectEditResult result;
        ImageAdmissionCleanup cleanup{ImageAdmissionCleanup::None};
    };
    ImageAdmission admitImageEdit(const ProjectEditRequest& request,ProjectEditResult result,
        bool composition,bool loading,std::optional<ObjectId> loadingObject,
        std::size_t restoreSelection,std::span<const SceneObject> objects,
        FieldTarget receiptBase,std::uint64_t loaderGeneration) {
        const auto batchImagePath=[&] {
            const auto* batch=std::get_if<ProjectBatchComponentEdit>(&request.value);
            return batch && batchImagePathPatchCount(*batch)==1;
        }();
        const bool imageRequest=std::holds_alternative<ProjectSetImage>(request.value) ||
            (std::holds_alternative<ProjectPatchProperty>(request.value) &&
                std::get<ProjectPatchProperty>(request.value).property==ProjectProperty::ImagePath) || batchImagePath;
        if (FAILED(result.code) || (!composition && (!imageRequest || !loading || !loadingObject ||
            !request.targets.contains(*loadingObject)))) return {std::move(result)};
        if (!prepareImageReceiptAdmission())
            return {{HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA),ProjectEditPhase::Rejected,false,
                L"완료된 이미지 편집 응답을 소비한 뒤 다시 시도하세요."},
                composition?ImageAdmissionCleanup::RestoreComposition:ImageAdmissionCleanup::CancelLoad};
        const bool createsOwner=std::holds_alternative<ProjectCreateObject>(request.value) ||
            std::holds_alternative<ProjectCreateText>(request.value) ||
            std::holds_alternative<ProjectDuplicateObject>(request.value);
        const bool sceneScope=composition && !createsOwner &&
            (request.targets.empty() || std::holds_alternative<ProjectRemoveObjects>(request.value));
        ObjectId ownerId{};
        if (!composition) ownerId=*loadingObject;
        else if (createsOwner && restoreSelection<objects.size()) ownerId=objects[restoreSelection].id;
        else if (!createsOwner && !sceneScope && !request.targets.empty()) ownerId=*request.targets.begin();
        else if (!sceneScope)
            return {{E_FAIL,ProjectEditPhase::Rejected,false,
                L"준비 중인 생성 객체의 소유자를 찾지 못했습니다."},ImageAdmissionCleanup::RestoreComposition};
        receiptBase.objectId=ownerId;
        result.receipt=beginImageReceipt(std::move(receiptBase),loaderGeneration,composition,sceneScope);
        result.durable=false; result.phase=ProjectEditPhase::Queued;
        return {std::move(result)};
    }
    FieldTarget beginImageReceipt(FieldTarget receipt,std::uint64_t loaderGeneration,
        bool composition,bool sceneScope) {
        receipt.operation=++receiptSequence_;
        activeReceipt_=QueuedEdit{receipt,loaderGeneration};
        activeReceipt_->composition=composition; activeReceipt_->sceneScope=sceneScope;
        return receipt;
    }
    // Admission uses prepareImageReceiptAdmission's existing bounded owner.
    // Component resource preparation is not an image load or a scene replacement.
    FieldTarget beginComponentReceipt(FieldTarget receipt,std::uint64_t loaderGeneration) {
        auto result=beginImageReceipt(std::move(receipt),loaderGeneration,true,true);
        activeReceipt_->componentEdit=true;
        return result;
    }
    std::optional<FieldTarget> beginHistoryReceipt(FieldTarget receipt,std::uint64_t loaderGeneration) {
        pruneConsumedReceipts();
        if (receipts_.size()+unsigned(activeReceipt_ && !activeReceipt_->consumed)>=64 || receiptSequence_==UINT64_MAX)
            return {};
        receipt.operation=++receiptSequence_;
        QueuedEdit completion{receipt,loaderGeneration};
        completion.composition=true; completion.sceneScope=true; completion.terminal=true;
        completion.committedGeneration=receipt.generation;
        receipts_.emplace(receipt.operation,std::move(completion));
        return receipt;
    }
    void revokeReceipt(std::uint64_t operation) { receipts_.erase(operation); }
    void cancelActiveImage() {
        if (activeReceipt_ && !activeReceipt_->terminal && !activeReceipt_->composition) {
            activeReceipt_->terminal=true; activeReceipt_->code=HRESULT_FROM_WIN32(ERROR_CANCELLED);
        }
    }
    std::optional<ProjectEditResult> queuedCompletion(const FieldTarget& receipt,std::string_view sceneId,
        std::uint64_t epoch,std::span<const SceneObject> objects,bool closing,std::uint64_t loaderGeneration) const {
        if (!receipt.operation) return {};
        const auto rejected=[&](HRESULT code,const wchar_t* message) {
            return ProjectEditResult{code,ProjectEditPhase::Rejected,false,message,receipt};
        };
        const QueuedEdit* owner=nullptr;
        if (activeReceipt_ && activeReceipt_->receipt.operation==receipt.operation) owner=&*activeReceipt_;
        else if (const auto found=receipts_.find(receipt.operation);found!=receipts_.end()) owner=&found->second;
        if (!owner || !owner->receipt.sameOwner(receipt) || owner->receipt.generation!=receipt.generation)
            return rejected(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"편집 응답이 없거나 이미 소비되었습니다.");
        if (FAILED(owner->code)) return rejected(owner->code,owner->componentEdit?
            L"컴포넌트 변경을 완료하지 못했습니다. 마지막 유효 상태를 유지합니다.":
            L"이미지 편집을 완료하지 못했습니다. 마지막 유효 상태를 유지합니다.");
        if (receipt.sceneId!=sceneId || receipt.epoch!=epoch ||
            (!owner->sceneScope && std::none_of(objects.begin(),objects.end(),[&](const auto& object) { return object.id==receipt.objectId; })))
            return rejected(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),owner->componentEdit?
                L"컴포넌트 편집 대상이 변경되었습니다.":L"이미지 편집 대상이 변경되었습니다.");
        if (!owner->terminal) {
            if (closing || (!owner->composition && owner->loaderGeneration!=loaderGeneration))
                return rejected(HRESULT_FROM_WIN32(ERROR_CANCELLED),owner->componentEdit?
                    L"컴포넌트 변경을 취소했습니다.":L"이미지 편집을 취소했습니다.");
            return ProjectEditResult{S_OK,ProjectEditPhase::Queued,false,
                owner->componentEdit?L"컴포넌트 처리 중":L"이미지 처리 중",receipt};
        }
        if (owner->durable) return ProjectEditResult{S_OK,ProjectEditPhase::Applied,true,L"저장됨",receipt};
        return ProjectEditResult{S_OK,ProjectEditPhase::Queued,false,
            owner->componentEdit?L"컴포넌트 변경 저장 중":L"이미지 변경 저장 중",receipt};
    }
    ProjectEditResult completion(const FieldTarget& receipt,std::string_view sceneId,std::uint64_t epoch,
        std::span<const SceneObject> objects,bool closing,std::uint64_t loaderGeneration,HRESULT saveError) const {
        if (receipt.preview) return {S_OK,ProjectEditPhase::Preview,false,L"미리보기 · 저장 전",receipt};
        if (auto queued=queuedCompletion(receipt,sceneId,epoch,objects,closing,loaderGeneration)) return *queued;
        if (receipt.sceneId!=sceneId || receipt.epoch!=epoch)
            return {HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),ProjectEditPhase::Rejected,false,
                L"편집 대상 장면이 변경되었습니다.",receipt};
        if (durableSnapshot_ && durableSnapshot_->header().sceneId==receipt.sceneId && durableGeneration()>=receipt.generation)
            return {S_OK,ProjectEditPhase::Applied,true,L"저장됨",receipt};
        if (FAILED(saveError)) return {saveError,ProjectEditPhase::Rejected,false,L"장면 저장에 실패했습니다.",receipt};
        return {S_OK,ProjectEditPhase::Queued,false,L"저장 중",receipt};
    }
    struct ReceiptSettlement {
        std::uint64_t workspaceGeneration{},workspaceEpoch{};
        std::string_view workspaceSceneId;
        bool saveInFlight{};
        std::optional<std::uint64_t> latestSaveGeneration;
        HRESULT saveError{S_OK};
        const ProbeState* durableState{};
    };
    void completeQueuedImage(std::uint64_t loaderGeneration,HRESULT code,const ReceiptSettlement& state) {
        if (!activeReceipt_ || activeReceipt_->composition || activeReceipt_->loaderGeneration!=loaderGeneration) return;
        auto& owner=*activeReceipt_; owner.terminal=true; owner.code=code;
        owner.committedGeneration=state.workspaceGeneration;
        settleTerminal(owner,state);
    }
    void completeQueuedComposition(HRESULT code,const ReceiptSettlement& state) {
        if (!activeReceipt_ || !activeReceipt_->composition || activeReceipt_->componentEdit || activeReceipt_->terminal) return;
        auto& owner=*activeReceipt_; owner.terminal=true;
        owner.code=FAILED(code)?code:state.workspaceGeneration>owner.receipt.generation?S_OK:E_FAIL;
        owner.committedGeneration=state.workspaceGeneration;
        settleTerminal(owner,state);
    }
    void completeQueuedComponent(HRESULT code,const ReceiptSettlement& state,bool durable) {
        if (!activeReceipt_ || !activeReceipt_->componentEdit || activeReceipt_->terminal) return;
        auto& owner=*activeReceipt_; owner.terminal=true; owner.code=code;
        owner.committedGeneration=state.workspaceGeneration;
        if (SUCCEEDED(owner.code) && state.workspaceGeneration<owner.receipt.generation)
            owner.code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        settleTerminal(owner,state);
        // A successful no-op need not advance the scene generation. The caller
        // supplies true only for the actual library transaction's durable ack.
        // Otherwise only a matching durable snapshot/save ack can settle it.
        if (SUCCEEDED(code) && durable && owner.receipt.sceneId==state.workspaceSceneId &&
            owner.receipt.epoch==state.workspaceEpoch && state.workspaceGeneration>=owner.receipt.generation) {
            owner.code=S_OK;owner.durable=true;
        }
    }
    void completeQueuedSave(std::string_view sceneId,std::uint64_t generation,HRESULT code,std::uint64_t workspaceEpoch) {
        const auto settle=[&](QueuedEdit& owner) {
            if (owner.consumed || !owner.terminal || FAILED(owner.code) || owner.durable ||
                owner.receipt.sceneId!=sceneId || owner.receipt.epoch!=workspaceEpoch ||
                generation<owner.committedGeneration) return;
            if (FAILED(code)) owner.code=code;
            else owner.durable=true;
        };
        if (activeReceipt_) settle(*activeReceipt_);
        for (auto& [_,owner]:receipts_) settle(owner);
    }
    void completeQueuedSave(const ProbeState& scene,HRESULT code,std::uint64_t workspaceEpoch) {
        completeQueuedSave(scene.sceneId,scene.generation,code,workspaceEpoch);
    }
    void consumeReceipt(const FieldTarget& receipt) {
        if (!receipt.operation) return;
        if (activeReceipt_ && activeReceipt_->receipt.operation==receipt.operation &&
            activeReceipt_->receipt.sameOwner(receipt) && activeReceipt_->receipt.generation==receipt.generation)
            activeReceipt_->consumed=true;
        if (const auto found=receipts_.find(receipt.operation);found!=receipts_.end() &&
            found->second.receipt.sameOwner(receipt) && found->second.receipt.generation==receipt.generation)
            receipts_.erase(found);
    }
    static constexpr std::size_t limit=20;
    std::size_t undoCount() const { return cursor_; }
    std::size_t redoCount() const { return entries_.size()-cursor_; }
    void clear() { entries_.clear(); cursor_=0; }
    struct GalleryLayoutEdit {
        std::shared_ptr<const nlohmann::json> before,after;
    };
    void recordGalleryLayout(GalleryLayoutEdit edit) noexcept {
        try {
            entries_.erase(entries_.begin()+static_cast<std::ptrdiff_t>(cursor_),entries_.end());
            Entry entry;
            entry.galleryLayout=std::move(edit);
            entries_.push_back(std::move(entry));
            if (entries_.size()>limit) entries_.pop_front();
            cursor_=entries_.size();
        } catch (...) { clear(); }
    }
    const GalleryLayoutEdit* galleryLayoutHistory(bool redo) const {
        if (redo?!redoCount():!undoCount()) return nullptr;
        const auto& change=entries_[redo?cursor_:cursor_-1].galleryLayout;
        return change?&*change:nullptr;
    }
    void discardGalleryLayoutHistory() {
        const auto end=entries_.begin()+static_cast<std::ptrdiff_t>(cursor_);
        cursor_-=static_cast<std::size_t>(std::count_if(entries_.begin(),end,[](const Entry& entry) {return entry.galleryLayout.has_value();}));
        std::erase_if(entries_,[](const Entry& entry) {return entry.galleryLayout.has_value();});
    }
    void recordSnapshot(SceneSnapshot::Ref before,SceneSnapshot::Ref after,std::string interaction={},
        bool interactive=true,std::optional<SelectionChange> selection={},GroupSession groupSession={}) noexcept {
        try {
            if (!before || !after || before->header().sceneId!=after->header().sceneId) { clear(); return; }
            entries_.erase(entries_.begin()+static_cast<std::ptrdiff_t>(cursor_),entries_.end());
            if (!interaction.empty() && cursor_ && entries_.back().interaction==interaction) {
                auto& entry=entries_.back();
                if (!interactive && entry.interactive) entry.before->appendResourcePaths(entry.leases);
                entry.interactive=entry.interactive && interactive;
                if (!entry.interactive) {
                    after->appendResourcePaths(entry.leases);
                    std::sort(entry.leases.begin(),entry.leases.end());
                    entry.leases.erase(std::unique(entry.leases.begin(),entry.leases.end()),entry.leases.end());
                }
                if (selection && entry.selection) entry.selection->after=std::move(selection->after);
                else if (selection) entry.selection=std::move(selection);
                if (groupSession) {
                    if (!entry.afterGroupSession) entry.beforeGroupSession=groupSession_;
                    entry.afterGroupSession=std::move(groupSession);
                }
                entry.after=std::move(after);
                return;
            }
            Entry entry; entry.interactive=interactive; entry.before=std::move(before); entry.after=std::move(after);
            if (!interactive) {
                entry.before->appendResourcePaths(entry.leases);
                entry.after->appendResourcePaths(entry.leases);
                std::sort(entry.leases.begin(),entry.leases.end());
                entry.leases.erase(std::unique(entry.leases.begin(),entry.leases.end()),entry.leases.end());
            }
            entry.interaction=std::move(interaction); entry.images=acceptedImages_; entry.selection=std::move(selection);
            if (groupSession) {
                entry.beforeGroupSession=groupSession_;
                entry.afterGroupSession=std::move(groupSession);
            }
            entries_.push_back(std::move(entry));
            if (entries_.size()>limit) entries_.pop_front();
            cursor_=entries_.size();
        } catch (...) { clear(); }
    }
    SceneSnapshot::Ref snapshotHistoryEndpoint(bool redo) const {
        if (!acceptedSnapshot_ || acceptedGeneration()==UINT64_MAX ||
            (redo?!redoCount():!undoCount())) return {};
        const auto& entry=entries_[redo?cursor_:cursor_-1];
        const auto& value=redo?entry.after:entry.before;
        if (!value || value->header().sceneId!=acceptedSnapshot_->header().sceneId) return {};
        return value;
    }
    SceneSnapshot::Ref prepareSnapshotHistory(bool redo) const {
        const auto value=snapshotHistoryEndpoint(redo);
        if (!value) return {};
        if (interactiveHistoryEntry(redo))
            return value->replayInteractiveHistory(acceptedSnapshot_->header(),acceptedGeneration()+1);
        auto replay=value->patch({},std::nullopt,acceptedGeneration()+1);
        if (replay->header().nextObjectId<acceptedSnapshot_->header().nextObjectId)
            replay=replay->withAllocatorHighwater(acceptedSnapshot_->header().nextObjectId);
        return replay;
    }
    bool interactiveHistoryEntry(bool redo) const { return entries_.at(redo?cursor_:cursor_-1).interactive; }
    const Images& historyImages(bool redo) const { return entries_.at(redo?cursor_:cursor_-1).images; }
    std::optional<EditSelection> historySelection(bool redo) const {
        const auto& selection=entries_.at(redo?cursor_:cursor_-1).selection;
        return selection?std::optional(redo?selection->after:selection->before):std::nullopt;
    }
    template<class Transform>
    void transformHistory(Transform transform) noexcept {
        try {
            std::map<SceneSnapshot::Ref,SceneSnapshot::Ref> replacements;
            const auto replace=[&](SceneSnapshot::Ref& snapshot) {
                const auto found=replacements.find(snapshot);
                if (found!=replacements.end()) {snapshot=found->second;return;}
                auto updated=transform(snapshot);
                replacements.emplace(snapshot,updated);
                snapshot=std::move(updated);
            };
            for (auto& entry:entries_) {
                if (entry.galleryLayout) continue;
                const auto before=entry.before,after=entry.after;
                replace(entry.before);replace(entry.after);
                if (entry.before==before && entry.after==after) continue;
                std::vector<std::wstring> retained;
                entry.before->appendResourcePaths(retained);
                entry.after->appendResourcePaths(retained);
                std::ranges::sort(retained);
                const auto unreferenced=[&](const std::wstring& path) {
                    return !std::ranges::binary_search(retained,path);
                };
                std::erase_if(entry.leases,unreferenced);
                std::erase_if(entry.images,[&](const auto& image) { return unreferenced(image.first); });
            }
        } catch (...) { clear(); }
    }
    void retainLatestHistoryImages(const Images& images) {
        if (!entries_.empty() && cursor_==entries_.size() && !entries_.back().galleryLayout)
            entries_.back().images.insert(images.begin(),images.end());
    }
    static bool sameContent(ProbeState a,ProbeState b) {
        const auto context=[](ProbeState& value) {
            value.selectedId=UINT64_MAX; value.selectedHighlight.reset();
            value.framesPerSecond=60; value.settingsTab=0;
        };
        context(a); context(b); return SceneEditTransaction::sameSnapshot(std::move(a),std::move(b));
    }
    // History failure must not turn a successfully durable edit into a failed
    // save. Drop unavailable history rather than retain an incomplete entry.
    void record(const SceneEditTransaction& edit,const Images& before,const Images& after) noexcept {
        try {
            if (edit.before.sceneId!=edit.candidate.sceneId) { clear(); return; }
            if (sameContent(edit.before,edit.candidate)) return;
            Entry entry;
            entry.before=SceneSnapshot::fromState(edit.before); entry.after=SceneSnapshot::fromState(edit.candidate);
            entry.leases=edit.leases;
            for (const auto& path:entry.leases) {
                if (const auto found=before.find(path);found!=before.end()) entry.images[path]=found->second;
                if (const auto found=after.find(path);found!=after.end()) entry.images[path]=found->second;
            }
            entries_.erase(entries_.begin()+static_cast<std::ptrdiff_t>(cursor_),entries_.end());
            entries_.push_back(std::move(entry));
            if (entries_.size()>limit) entries_.pop_front();
            cursor_=entries_.size();
        } catch (...) { clear(); }
    }
    std::vector<std::wstring> leases() const {
        // Deduplicate borrowed paths before copying the result for the resource registry.
        std::set<std::wstring_view> paths;
        std::set<const PublicObjectGroupSession*> groupSessions;
        for (const auto& entry:entries_) {
            paths.insert(entry.leases.begin(),entry.leases.end());
            for (const auto& [path,_]:entry.images) paths.insert(path);
            for (const auto& session:{entry.beforeGroupSession,entry.afterGroupSession})
                if (session && groupSessions.insert(session.get()).second)
                    for (const auto& [_,group]:session->groups) for (const auto& cell:group->parked)
                        paths.insert(cell->paths.begin(),cell->paths.end());
        }
        return {paths.begin(),paths.end()};
    }
    HRESULT prepare(const ProbeState& current,bool redo,ProbeState& next,Images& images) const {
        try {
            if ((redo && !redoCount()) || (!redo && !undoCount())) return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            const auto& entry=entries_[redo?cursor_:cursor_-1];
            if (entry.galleryLayout || current.generation==UINT64_MAX || (redo && !current.generation))
                return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            auto expected=(redo?entry.before:entry.after)->materialize();
            const bool validateCurrentInComparison=expected.libraryMetadata==current.libraryMetadata;
            if (validateCurrentInComparison) {
                // Compare the history endpoint with the current editor header so the writer checks
                // its values and exact size, including the optional selected highlight.
                expected.selectedId=current.selectedId;
                expected.selectedHighlight=current.selectedHighlight;
                expected.framesPerSecond=current.framesPerSecond;
                expected.settingsTab=current.settingsTab;
                if (!SceneEditTransaction::sameSnapshot(std::move(expected),current))
                    return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            } else if (!sameContent(std::move(expected),current)) {
                return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            auto restored=(redo?entry.after:entry.before)->materialize();
            if (restored.sceneId!=current.sceneId) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            // Stable allocator normalization can rewrite metadata before comparison.
            // In that case the current scene still needs its original writer validation.
            if (!validateCurrentInComparison) {
                auto validated=current;
                if (redo) validated.nextObjectId=std::max(validated.nextObjectId,restored.nextObjectId);
                std::vector<unsigned char> bytes;
                if (FAILED(encodeProbeState(validated,bytes))) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            restored.framesPerSecond=current.framesPerSecond;
            restored.settingsTab=current.settingsTab;
            restored.selectedHighlight=current.selectedHighlight;
            if (restored.selectedHighlight && std::none_of(restored.objects.begin(),restored.objects.end(),
                [&](const auto& object) { return object.id==*restored.selectedHighlight; })) restored.selectedHighlight.reset();
            restored.generation=current.generation+1;
            restored.nextObjectId=std::max(restored.nextObjectId,current.nextObjectId);
            const auto code=prepareSceneCandidate(restored);
            if (FAILED(code)) return code;
            Images required;
            for (const auto& object:restored.objects) if (object.basic.image && !object.basic.image->path.empty())
                if (const auto found=entry.images.find(object.basic.image->path);found!=entry.images.end()) required.emplace(*found);
            next=std::move(restored); images=std::move(required); return S_OK;
        } catch (HRESULT code) { return code; } catch (...) { return E_FAIL; }
    }
    void complete(bool redo) {
        if (redo?!redoCount():!undoCount()) return;
        const auto& entry=entries_[redo?cursor_:cursor_-1];
        if (entry.afterGroupSession) groupSession_=redo?entry.afterGroupSession:entry.beforeGroupSession;
        if (redo) ++cursor_;
        else --cursor_;
    }
private:
    SceneSnapshot::Ref acceptedSnapshot_,durableSnapshot_;
    mutable std::optional<ProbeState> accepted_,durable_;
    std::optional<SnapshotSave> interactiveFlight_;
    bool interactiveEnabled_{},interactivePending_{},interactiveConflict_{},editBarrier_{};
    std::uint64_t lastInputAt_{},retryAt_{};
    std::size_t retryAttempt_{};
    HRESULT interactiveError_{S_OK};
    Images acceptedImages_,durableImages_;
    GroupSession groupSession_;
    std::optional<SaveCandidate> inFlightSave_,latestSave_;
    struct QueuedEdit {
        FieldTarget receipt;
        std::uint64_t loaderGeneration{},committedGeneration{};
        HRESULT code{S_OK};
        bool terminal{},consumed{},composition{},sceneScope{},durable{},componentEdit{};
    };
    void pruneConsumedReceipts() {
        std::erase_if(receipts_,[](const auto& entry) { return entry.second.consumed; });
    }
    static void settleTerminal(QueuedEdit& owner,const ReceiptSettlement& state) {
        if (owner.receipt.sceneId!=state.workspaceSceneId || owner.receipt.epoch!=state.workspaceEpoch)
            owner.code=HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        if (SUCCEEDED(owner.code) && !state.saveInFlight && state.latestSaveGeneration &&
            *state.latestSaveGeneration==owner.committedGeneration && FAILED(state.saveError)) owner.code=state.saveError;
        owner.durable=SUCCEEDED(owner.code) && state.durableState &&
            state.durableState->sceneId==owner.receipt.sceneId &&
            state.durableState->generation>=owner.committedGeneration;
    }
    std::optional<Preview> preview_;
    bool previewApplying_{},previewRestoring_{},previewChanged_{};
    struct Traversal { bool redo{}; std::uint64_t generation{}; };
    std::optional<Traversal> traversal_;
    std::optional<QueuedEdit> activeReceipt_;
    std::map<std::uint64_t,QueuedEdit> receipts_;
    std::uint64_t receiptSequence_{};
    struct Entry {
        SceneSnapshot::Ref before,after;
        std::vector<std::wstring> leases;
        Images images;
        std::string interaction;
        std::optional<SelectionChange> selection;
        std::optional<GalleryLayoutEdit> galleryLayout;
        GroupSession beforeGroupSession,afterGroupSession;
        bool interactive{};
    };
    std::deque<Entry> entries_;
    std::size_t cursor_{};
};
}
