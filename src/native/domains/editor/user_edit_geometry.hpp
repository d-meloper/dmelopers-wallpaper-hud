#pragma once

#include "native/domains/persistence/scene_snapshot.hpp"
#include "resize_geometry.hpp"
#include "scene_transform_edit.hpp"
#include "native/domains/rendering/text_system.hpp"
#include "native/domains/scene/child_size.hpp"
#include "image_selection_geometry.hpp"
#include "user_edit_bindings.hpp"
#include <cmath>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <utility>

namespace hud {
namespace user_edit_geometry_detail {
inline bool setSize(SavedObject& object,double width,double height,bool explicitSize,bool fixedText,bool preserveCentre) {
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) return false;
    width=wholeObjectSize(width);height=wholeObjectSize(height);
    auto transform=object.transform;
    if (!adjustCentreForResize(transform,transform.width,transform.height,width,height)) return false;
    if (preserveCentre) {transform.x=object.transform.x;transform.y=object.transform.y;}
    setObjectSizeFields(transform,object.basic,width,height,explicitSize,fixedText);
    normalizeObjectTransform(transform);
    if (!validTransform(transform)) return false;
    object.transform=std::move(transform);
    if (object.basic.rectangle && !object.basic.rectangle->valid()) return false;
    if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Fixed && !object.basic.text->valid()) return false;
    return true;
}
}

struct UserEditImageResize {
    std::set<ObjectId> targets;
    unsigned imageWidth{},imageHeight{};
};

// Finish only the geometry owned by this option and its direct ChildSize
// dependency chain. Worker poses are deliberately ignored: the latest accepted
// pose owns the resize pivot, and a live gesture keeps its separate position.
// E_PENDING retains newly discovered fixed-text ancestors in patch.objects so
// the caller can prepare those components and reevaluate against a fresh state.
inline HRESULT prepareUserEditGeometry(const SceneSnapshot& before,UserEditPatch& patch,
    std::span<const SceneObject> prepared,const ObjectGraph& graph,const UserEditImageResize* imageResize=nullptr) {
    try {
        std::map<ObjectId,std::size_t> indices;
        for (std::size_t i=0;i<patch.objects.size();++i) {
            const auto id=patch.objects[i].id;
            if (!before.object(id) || !graph.contains(id) || !indices.emplace(id,i).second) return E_INVALIDARG;
        }
        const auto current=[&](ObjectId id)->const SavedObject* {
            const auto found=indices.find(id);
            return found==indices.end()?before.object(id):&patch.objects[found->second];
        };
        const auto managedCell=[&](ObjectId id) { return objectGroupOwnsChild(graph,id,current); };
        const auto beforeObject=[&](ObjectId id) { return before.object(id); };
        if (imageResize) for (const auto id:imageResize->targets) {
            const auto* previous=before.object(id);
            if (!previous || !graph.contains(id)) return E_INVALIDARG;
            const auto entry=indices.find(id);
            if (entry==indices.end()) continue;
            auto& object=patch.objects[entry->second];
            // Decode and selection never own a transform. A different, nonempty
            // image reference in this edit is the only implicit size change.
            if (!object.basic.image) continue;
            const auto size=imageSelectionSize(graph,*previous,previous->transform,beforeObject,object.basic.image->path,
                imageResize->imageWidth,imageResize->imageHeight);
            if (size && !user_edit_geometry_detail::setSize(object,size->first,size->second,true,true,managedCell(id)))
                return E_INVALIDARG;
        }
        std::map<ObjectId,const SceneObject*> ready;
        for (const auto& object:prepared) if (!ready.emplace(object.id,&object).second) return E_INVALIDARG;
        const auto preparedFor=[&](const SavedObject& object)->const SceneObject* {
            const auto found=ready.find(object.id);
            if (found==ready.end() || !object.basic.text || found->second->basic.text!=object.basic.text ||
                !found->second->preparedText || found->second->preparedText->value!=*object.basic.text) return nullptr;
            return found->second;
        };
        bool pending=false;
        std::deque<ObjectId> changedSizes;
        // Only initially changed text requires a layout. Unrelated Outline
        // consumers and scalar transform edits retain their prepared text.
        for (auto& object:patch.objects) {
            const auto* previous=before.object(object.id);
            if (object.basic.text && object.basic.text!=previous->basic.text) {
                if (!object.basic.text->valid()) return E_INVALIDARG;
                const auto* text=preparedFor(object);
                if (!text) {pending=true;continue;}
                const bool automatic=object.basic.text->sizeMode==TextSizeMode::Automatic;
                const auto width=automatic?wholeAutomaticObjectSize(text->textWidth):text->textWidth;
                const auto height=automatic?wholeAutomaticObjectSize(text->textHeight):text->textHeight;
                if (!user_edit_geometry_detail::setSize(object,width,height,false,false,managedCell(object.id))) return E_INVALIDARG;
            }
            if (object.transform.width!=previous->transform.width || object.transform.height!=previous->transform.height) {
                if (hasSlotLinkedSize(graph,object.id,current)) return E_ACCESSDENIED;
                changedSizes.push_back(object.id);
            }
        }
        while (!changedSizes.empty()) {
            const auto childId=changedSizes.front();changedSizes.pop_front();
            const auto parentId=graph.parent(childId);if (!parentId) continue;
            const auto* child=current(childId);const auto* parent=current(*parentId);
            if (!child || !parent) return E_INVALIDARG;
            const auto* slotLink=activeSlotItemSizeBinding(graph,*parentId,current);
            const bool followsItem=slotLink && slotLink->sizeEnabled && slotLink->itemId==childId;
            auto replacement=*parent;
            double width=parent->transform.width,height=parent->transform.height;
            if (followsItem) {
                if (!compatibleSlotItemSizeLink(*parent,*child)) return E_INVALIDARG;
                const auto& originalSlot=before.object(*parentId)->transform;
                const auto* previous=before.object(childId);
                const auto size=linkedFollowerSize({previous->transform.width,previous->transform.height},
                    {child->transform.width,child->transform.height},{originalSlot.width,originalSlot.height});
                if (!size) return E_INVALIDARG;
                width=size->first;height=size->second;
            } else {
                const auto* binding=activeChildSizeBinding(*parent);
                if (!binding || binding->childId!=childId) continue;
                if (!binding->valid()) return E_INVALIDARG;
                if (parent->basic.text && parent->basic.text->sizeMode==TextSizeMode::Automatic) continue;
                if (binding->widthEnabled) width=wholeObjectSize(child->transform.width+binding->widthOffset);
                if (binding->heightEnabled) height=wholeObjectSize(child->transform.height+binding->heightOffset);
                if (width==parent->transform.width && height==parent->transform.height && parent->transform.sizeExplicit) continue;
            }
            const bool sizeChanged=width!=parent->transform.width || height!=parent->transform.height;
            if (sizeChanged || !followsItem) {
                if (!user_edit_geometry_detail::setSize(replacement,width,height,true,false,followsItem || managedCell(*parentId)))
                    return E_INVALIDARG;
                if (replacement.basic.text && !preparedFor(replacement)) pending=true;
            }
            if (followsItem) {
                auto& link=*replacement.custom.slot->itemSizeLink;
                if (!updateSlotItemSizeRatios(link,replacement.transform,child->transform)) return E_INVALIDARG;
            }
            const auto found=indices.find(*parentId);
            if (found==indices.end()) {
                const auto index=patch.objects.size();patch.objects.push_back(std::move(replacement));
                indices.emplace(*parentId,index);
            } else patch.objects[found->second]=std::move(replacement);
            if (sizeChanged || !followsItem) changedSizes.push_back(*parentId);
        }
        const auto resizeCount=patch.objects.size();
        for (std::size_t index=0;index<resizeCount;++index) {
            auto& slot=patch.objects[index];
            if (!slot.custom.slot) continue;
            const auto* previous=before.object(slot.id);
            const auto itemId=slotItemSizeTarget(graph,slot.id,current);
            if (!itemId) continue;
            const auto* previousItem=before.object(*itemId);
            auto item=*current(*itemId);
            const bool slotResized=slot.transform.width!=previous->transform.width || slot.transform.height!=previous->transform.height;
            const bool itemResized=item.transform.width!=previousItem->transform.width || item.transform.height!=previousItem->transform.height;
            if (!slotResized && !(itemResized && hasSlotLinkedSize(graph,slot.id,current))) continue;
            positionSlotItemAfterResize(*previous,*previousItem,slot,item);
            const auto [found,inserted]=indices.try_emplace(*itemId,patch.objects.size());
            if (inserted) patch.objects.push_back(std::move(item));
            else patch.objects[found->second]=std::move(item);
        }
        patch.requiresTextPreparation=pending;
        return pending?E_PENDING:S_OK;
    } catch (...) {return E_INVALIDARG;}
}
} // namespace hud
