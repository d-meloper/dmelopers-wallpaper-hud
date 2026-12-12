#pragma once
#include "native/domains/scene/component_contract.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/assets/asset_common_options_runtime.hpp"
#include <optional>

namespace hud {
struct ObjectComponentEditResult {
    HRESULT code{E_INVALIDARG};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> createdObjects;
    bool changed{};
};

template<class T>
inline void assignObjectComponentValue(std::optional<T>& target,ComponentOperation operation,
    const ComponentValue& value,T initial={}) {
    if (operation==ComponentOperation::Remove) {target.reset();return;}
    if (std::holds_alternative<std::monostate>(value)) {
        if (operation!=ComponentOperation::Add) throw E_INVALIDARG;
        target=std::move(initial);
        return;
    }
    const auto supplied=std::get_if<T>(&value);if (!supplied) throw E_INVALIDARG;
    target=*supplied;
}

inline void assignItemOrAnimationComponent(SavedObject& object,ComponentType type,ComponentOperation operation,
    const ComponentValue& value) {
    if (type==ComponentType::Item) assignObjectComponentValue(object.custom.item,operation,value);
    else if (type==ComponentType::Animation) assignObjectComponentValue(object.basic.animation,operation,value);
    else throw E_INVALIDARG;
}

// One candidate owns the component mutation and any reference or graph cleanup.
inline ObjectComponentEditResult editObjectComponent(const ProbeState& before,ObjectId id,
    ComponentType type,ComponentOperation operation,const ComponentValue& value={},
    std::optional<std::int32_t> updateMs=std::nullopt) {
    ObjectComponentEditResult result;
    try {
        const auto descriptor=componentDescriptor(type);if (!descriptor) throw E_INVALIDARG;
        auto next=before;
        auto found=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& object){return object.id==id;});
        if (found==next.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto& previous=before.objects[static_cast<std::size_t>(found-next.objects.begin())];
        const bool present=hasComponent(*found,type);
        const auto priorHoverKind=found->basic.hoverReceive?
            std::optional(found->basic.hoverReceive->kind):std::optional<HoverReceiveKind>{};
        if (operation==ComponentOperation::Add && present) throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (operation!=ComponentOperation::Add && !present) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (updateMs && (operation==ComponentOperation::Remove || !validObjectUpdateMs(*updateMs))) throw E_INVALIDARG;

        if (operation==ComponentOperation::SetEnabled) {
            const auto enabled=std::get_if<bool>(&value);
            if (!enabled || updateMs) throw E_INVALIDARG;
            const bool wasEnabled=found->componentEnabled(type);
            if (*enabled) found->disabledComponents.erase(type);
            else found->disabledComponents.insert(type);
            result.code=S_OK;result.changed=wasEnabled!=*enabled;
            if (result.changed) {
                const auto prepared=prepareSceneCandidate(next);if (FAILED(prepared)) throw prepared;
                result.candidate=std::move(next);
            }
            result.message=L"컴포넌트 활성화 설정을 적용했습니다.";
            return result;
        }

        const auto assign=[&]<class T>(std::optional<T>& target,T initial) {
            assignObjectComponentValue(target,operation,value,std::move(initial));
        };
        if (operation==ComponentOperation::Remove) {
            ObjectGraph graph;TransformMap local;
            for (const auto& object:next.objects) {
                if (!graph.add(object.id)) throw E_INVALIDARG;
                local.emplace(object.id,object.transform);
            }
            for (const auto& link:next.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
            const auto world=resolveTransforms(graph,local);if (!world) throw E_INVALIDARG;
            const auto detach=[&](ObjectId parent,ObjectId child) {
                const auto link=std::find(next.links.begin(),next.links.end(),ObjectLink{parent,child});
                if (link==next.links.end()) return;
                const auto item=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& object){return object.id==child;});
                if (item==next.objects.end()) throw E_INVALIDARG;
                const auto active=item->transform.active;
                item->transform=world->at(child);item->transform.active=active;
                next.links.erase(link);
                const auto owner=std::find_if(next.objects.begin(),next.objects.end(),
                    [&](const auto& object){return object.id==parent;});
                if (owner==next.objects.end()) throw E_INVALIDARG;
                if (owner->basic.childSize && owner->basic.childSize->childId==child)
                    owner->basic.childSize->childId=0;
                if (owner->custom.objectGroup) {
                    auto& group=*owner->custom.objectGroup;
                    if (group.templateId==child) group.templateId=0;
                    std::erase_if(group.cells,[&](const auto& entry){return entry.second==child;});
                }
            };
            if (type==ComponentType::Slot || type==ComponentType::ObjectGroup) {
                const auto edges=next.links;
                for (const auto& link:edges) {
                    if (link.parent!=id) continue;
                    const auto child=std::find_if(next.objects.begin(),next.objects.end(),
                        [&](const auto& object){return object.id==link.child;});
                    if (child==next.objects.end()) throw E_INVALIDARG;
                    const bool groupOwns=found->custom.objectGroup &&
                        (found->custom.objectGroup->templateId==link.child ||
                        std::any_of(found->custom.objectGroup->cells.begin(),found->custom.objectGroup->cells.end(),
                            [&](const auto& entry){return entry.second==link.child;}));
                    const bool slotOwns=found->custom.slot &&
                        child->custom.item;
                    const bool childSizeOwns=found->basic.childSize && found->basic.childSize->childId==link.child;
                    const bool barOwns=found->custom.indicatorBar &&
                        std::any_of(found->custom.indicatorBar->cells.begin(),found->custom.indicatorBar->cells.end(),
                            [&](const auto& cell){return cell.cellId==link.child ||
                                cell.emptyImageId==link.child || cell.filledImageId==link.child;});
                    if ((type==ComponentType::Slot && slotOwns && !groupOwns && !childSizeOwns && !barOwns) ||
                        (type==ComponentType::ObjectGroup && groupOwns && !slotOwns && !childSizeOwns && !barOwns))
                        detach(link.parent,link.child);
                }
            }
            if (type==ComponentType::Item) if (const auto parent=graph.parent(id)) {
                const auto owner=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& object){return object.id==*parent;});
                if (owner!=next.objects.end() && owner->custom.slot) {
                    const bool groupOwns=owner->custom.objectGroup &&
                        (owner->custom.objectGroup->templateId==id ||
                        std::any_of(owner->custom.objectGroup->cells.begin(),owner->custom.objectGroup->cells.end(),
                            [&](const auto& entry){return entry.second==id;}));
                    const bool childSizeOwns=owner->basic.childSize && owner->basic.childSize->childId==id;
                    const bool barOwns=owner->custom.indicatorBar &&
                        std::any_of(owner->custom.indicatorBar->cells.begin(),owner->custom.indicatorBar->cells.end(),
                            [&](const auto& cell){return cell.cellId==id || cell.emptyImageId==id || cell.filledImageId==id;});
                    if (!groupOwns && !childSizeOwns && !barOwns) detach(*parent,id);
                }
            }
            if (type==ComponentType::HoverReceive)
                for (auto& object:next.objects) if (object.basic.hoverSend) {
                    auto& ids=object.basic.hoverSend->targetIds;
                    ids.erase(std::remove(ids.begin(),ids.end(),id),ids.end());
                }
            if (type==ComponentType::ObjectGroup) {
                found->custom.slotPresentation.reset();
                found->disabledComponents.erase(ComponentType::SlotPresentation);
                for (auto& object:next.objects)
                    if (object.custom.slotPresentation && object.custom.slotPresentation->sourceGroupId==id) {
                        object.custom.slotPresentation->sourceGroupId.reset();
                        object.custom.slotPresentation->sourceEnabled=false;
                    }
            }
        }
        switch (type) {
        case ComponentType::Image: assign(found->basic.image,SavedImage{{},found->transform.width,found->transform.height,{}});break;
        case ComponentType::Text: assign(found->basic.text,TextComponent{});break;
        case ComponentType::Rectangle: assign(found->basic.rectangle,RectangleComponent{found->transform.width,found->transform.height});break;
        case ComponentType::Outline:
            assign(found->basic.outline,OutlineComponent{true});
            if (found->basic.outline && !found->basic.outline->options.value.valid()) throw E_INVALIDARG;
            break;
        case ComponentType::ClickAction:
            assign(found->basic.clickAction,LaunchAction{});
            if (const auto& action=found->basic.clickAction;action && action->type==LaunchType::DetailScene &&
                !detail_scene::findContent(detail_scene::readRegistry(next),next,action->path))
                throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            break;
        case ComponentType::ChildSize: assign(found->basic.childSize,ChildSizeComponent{});break;
        case ComponentType::EditExposure: assign(found->basic.editExposure,EditExposureComponent{});break;
        case ComponentType::HoverSend:
            assign(found->basic.hoverSend,HoverSendComponent{});
            if (operation==ComponentOperation::Add) found->transform.hoverEnabled=true;
            break;
        case ComponentType::HoverReceive:
            assign(found->basic.hoverReceive,HoverReceiveComponent{});
            if (found->basic.hoverReceive && hoverReceiveDisplays(found->basic.hoverReceive->kind) &&
                (!priorHoverKind || *priorHoverKind!=found->basic.hoverReceive->kind))
                found->transform.active=false;
            break;
        case ComponentType::Animation:
        case ComponentType::Item: assignItemOrAnimationComponent(*found,type,operation,value);break;
        case ComponentType::InputGroup: assign(found->basic.inputGroup,InputGroupComponent{});break;
        case ComponentType::HoverFeedback:
            assign(found->basic.hoverFeedback,HoverFeedbackComponent{});
            break;
        case ComponentType::AudioPlayback: assign(found->basic.audioPlayback,AudioPlaybackComponent{});break;
        case ComponentType::ParticlePlayback: assign(found->basic.particlePlayback,ParticlePlaybackComponent{});break;
        case ComponentType::Slot: assign(found->custom.slot,SlotComponent{});
            if (operation==ComponentOperation::Add && !found->basic.inputGroup) found->basic.inputGroup.emplace();
            break;
        case ComponentType::ObjectGroup: {
            ObjectGroupComponent initial;
            assign(found->custom.objectGroup,initial);
            if (found->custom.objectGroup) found->custom.objectGroup->normalizePublicHighlight();
            if (operation==ComponentOperation::Add) initializeObjectGroupInput(found->transform);
            break;
        }
        case ComponentType::SlotPresentation:
            assign(found->custom.slotPresentation,SlotPresentationComponent{});break;
        case ComponentType::IndicatorBar:
            assign(found->custom.indicatorBar,IndicatorBarComponent{});
            if (operation==ComponentOperation::Add && found->custom.indicatorBar &&
                found->custom.indicatorBar->kind!=IndicatorBarKind::Air && !found->basic.animation) {
                found->basic.animation.emplace();
                found->basic.animation->value={Ease::Smoothstep,0,1000};
            }
            break;
        case ComponentType::Clock: assign(found->custom.clock,ClockComponent{});break;
        case ComponentType::ClockText: assign(found->custom.clockText,ClockTextComponent{});break;
        }
        if (operation==ComponentOperation::Remove) found->disabledComponents.erase(type);
        if (operation==ComponentOperation::Add && descriptor->requiredBasic &&
            !hasComponent(*found,*descriptor->requiredBasic)) {
            if (*descriptor->requiredBasic==ComponentType::Image)
                found->basic.image=SavedImage{{},found->transform.width,found->transform.height,{}};
            else if (*descriptor->requiredBasic==ComponentType::Text)
                found->basic.text=TextComponent{};
            else throw E_INVALIDARG;
        }
        if (updateMs) found->transform.updateMs=*updateMs;
        if (!validUpdateMsCombination(*found)) throw E_INVALIDARG;
        bool hoverLayoutOnly=false;
        if (type==ComponentType::ObjectGroup && operation==ComponentOperation::Update &&
            previous.custom.objectGroup && found->custom.objectGroup) {
            auto& group=*found->custom.objectGroup;
            const auto hoverLayout=group.hoverLayout;
            group.hoverLayout=previous.custom.objectGroup->hoverLayout;
            hoverLayoutOnly=group==*previous.custom.objectGroup;
            group.hoverLayout=hoverLayout;
        }
        if (operation==ComponentOperation::Update) {
            if (type==ComponentType::Outline)
                asset_common::excludeFields(next,{{id,"outline.color"},{id,"outline.width"}});
            else if (type==ComponentType::HoverFeedback)
                asset_common::excludeFields(next,{{id,"hoverFeedback.outlineColor"},{id,"hoverFeedback.outlineWidth"}});
        }
        // Hover layout settings do not alter the grid, graph or saved boxes.
        // Validate the same candidate without regenerating cells or consuming IDs.
        asset_common::validateTargets(next);
        const auto prepared=hoverLayoutOnly?validateSceneCandidate(next):prepareSceneCandidate(next);
        if (FAILED(prepared)) throw prepared;
        result.code=S_OK;result.changed=true;result.candidate=std::move(next);
        result.message=L"컴포넌트 변경을 적용했습니다.";
    } catch (HRESULT code) {result.code=code;}
    catch (const std::bad_variant_access&) {result.code=E_INVALIDARG;}
    catch (...) {result.code=E_FAIL;}
    return result;
}
}
