#pragma once
#include "scene_layout_system.hpp"
#include "native/launch.hpp"
#include "core/activation.hpp"
#include <memory>
#include <span>

namespace hud {
class ActionSystem {
public:
    void startWorker(HWND owner,UINT ready,UINT stopped) {
        worker_=std::make_unique<LaunchService>(owner,ready,stopped);
        workerStopped_=false;
    }
    bool hasWorker() const { return static_cast<bool>(worker_); }
    bool workerStopped() const { return workerStopped_; }
    void notifyWorkerStopped() { workerStopped_=true; }
    void stopWorker() { if (worker_) worker_->stop(); }
    void releaseWorker() { worker_.reset(); }
    bool pending() const { return pending_; }
    bool begin(ObjectId id,std::uint64_t tick,unsigned doubleClickMs) {
        if (pending_ || !gate_.begin(id,tick,doubleClickMs)) return false;
        pending_=true; return true;
    }
    void clearPending() { pending_=false; }
    void finishGate() { gate_.finish(); }
    void finish() { clearPending(); finishGate(); }
    bool submit(ObjectId id,LaunchAction action) {
        return worker_ && worker_->submit(id,std::move(action));
    }
    std::optional<LaunchResult> takeResult() { return worker_?worker_->take():std::nullopt; }

static const LaunchAction* sceneAction(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id,SceneLayoutSystem* cache=nullptr,
    std::optional<ObjectId> inputSurface={},const SlotPresentationView* preparedPolicy=nullptr,
    PointerTarget purpose=PointerTarget::LeftClick) {
    const auto object=std::find_if(objects.begin(),objects.end(),[=](const auto& object) { return object.id==id; });
    if (object==objects.end()) return nullptr;
    const auto snapshot=cache?cache->activeWorld(objects,graph):nullptr;
    const auto uncached=cache?std::optional<TransformMap>{}:SceneLayoutSystem::sceneTransforms(objects,graph);
    const auto world=cache?snapshot.get():uncached?&*uncached:nullptr;
    if (!world || !world->at(id).active) return nullptr;
    const auto surface=inputSurface.value_or(id);
    if (surface!=id) {
        auto policySnapshot=(!preparedPolicy && cache)?cache->slotPresentation(objects,graph):
            std::shared_ptr<const SlotPresentationView>{};
        if (!preparedPolicy && !policySnapshot) {
            SceneLayoutSystem local;policySnapshot=local.slotPresentation(objects,graph);
        }
        const auto& policy=preparedPolicy?*preparedPolicy:*policySnapshot;
        if (policy.sourceSlot(surface)!=std::optional(id)) return nullptr;
    }
    if (!world->contains(surface) || !world->at(surface).active) return nullptr;
    if (purpose==PointerTarget::RightClick) {
        // The context menu uses the authored group's input permission while
        // the action still comes from the clicked surface or its slot item.
        std::optional<SceneLayoutSystem> local;
        const auto& indices=(cache?*cache:local.emplace()).hierarchy(objects,graph).indices;
        if (const auto group=publicObjectGroupSelectionOwner(objects,graph,indices,surface)) {
            if (!world->at(*group).active || !objectAcceptsPointer(objects[indices.at(*group)].object,purpose))
                return nullptr;
        } else if (!graphInputAllowed(objects,graph,indices,surface,purpose)) return nullptr;
    } else if (!graphInputAllowed(objects,graph,surface,purpose)) return nullptr;
    if (object->basic.clickAction && object->componentEnabled(ComponentType::ClickAction)) return &*object->basic.clickAction;
    const auto owner=activeSlot(objects,id)?slotItem(objects,graph,id):
        activeItem(objects,id)?std::optional(id):std::nullopt;
    if (!owner) return nullptr;
    const auto item=std::find_if(objects.begin(),objects.end(),[&](const auto& object) { return object.id==*owner; });
    if (item==objects.end() || !item->item() || !world->at(item->id).active) return nullptr;
    if (purpose==PointerTarget::RightClick && !item->componentEnabled(ComponentType::Item)) return nullptr;
    return item->basic.clickAction && item->componentEnabled(ComponentType::ClickAction)?&*item->basic.clickAction:nullptr;
}
private:
    ActivationGate gate_;
    std::unique_ptr<LaunchService> worker_;
    bool pending_{},workerStopped_{};
};
}
