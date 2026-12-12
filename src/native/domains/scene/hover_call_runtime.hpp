#pragma once
#include "scene_object.hpp"
#include "interaction_policy.hpp"
#include "native/domains/animation/animation_system.hpp"
#include "slot_presentation_system.hpp"
#include "native/domains/rendering/text_system.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace hud {
enum class HoverCallSide { Above, Below };

// Shared by binding snapshots from one hover so a presentation rebuild keeps
// the side chosen for that tooltip.
struct HoverCallPlacementSession {
    std::optional<HoverCallSide> side;
};

struct HoverCallPlacement {
    double offsetX{},offsetY{18},margin{8};
    std::shared_ptr<HoverCallPlacementSession> session=std::make_shared<HoverCallPlacementSession>();
    bool operator==(const HoverCallPlacement&) const = default;
};
struct PresentedHoverItem {
    ObjectId anchor{},item{};
    std::optional<ItemTooltipOptions> tooltip;
};
inline PresentedHoverItem presentedHoverItem(ObjectId surface,std::span<const SceneObject> objects,
    const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,const SlotPresentationView& slots={}) {
    const auto anchor=activeItemSlot(objects,graph,indices,surface).value_or(surface);
    const auto found=indices.find(anchor);
    if (found==indices.end()) return {};
    const auto& base=objects[found->second];
    const auto item=base.slot() && base.componentEnabled(ComponentType::Slot)?
        activeSlotItem(objects,graph,indices,slots.sourceSlot(anchor).value_or(anchor)):std::optional(surface);
    if (!item) return {};
    const auto owner=indices.find(*item);
    if (owner==indices.end()) return {};
    const auto& object=objects[owner->second];
    if (!object.item() || !object.componentEnabled(ComponentType::Item) || !object.object.active) return {};
    return {anchor,object.id,object.item()->tooltip};
}
struct HoverCallContext {
    ObjectId sourceId{};
    Object world;
    double width{},height{};
    std::optional<std::wstring> slotItemName;
    std::optional<Object> frozenWorld;
    bool releasePending{};
    ObjectId tooltipItem{};
    bool itemText{};
    std::optional<HoverCallPlacement> placement;
    ObjectId tooltipAnchor{};
    std::shared_ptr<HoverCallPlacementSession> placementSession;
};
struct HoverCallBinding {
    ObjectId receiver{},source{};
    HoverDisplayMode mode{HoverDisplayMode::FollowHoveredObject};
    std::optional<Object> frozenWorld;
    double frozenWidth{},frozenHeight{};
    std::shared_ptr<const PreparedText> textLayout;
    ObjectId tooltipItem{};
    bool itemText{};
    bool releasePending{};
    std::optional<HoverCallPlacement> placement;
    bool operator==(const HoverCallBinding&) const = default;
};
struct HoverReleaseResult {
    bool held{};
    std::optional<Object> frozenWorld;
};
inline const ChildSizeComponent* hoverTextSizeLink(const SceneObject& parent,ObjectId child) {
    const auto& link=parent.basic.childSize;
    if (!link || !parent.componentEnabled(ComponentType::ChildSize) || !link->valid() || link->childId!=child ||
        (!link->widthEnabled && !link->heightEnabled) ||
        (parent.basic.text && parent.basic.text->sizeMode==TextSizeMode::Automatic)) return nullptr;
    return &*link;
}

// Generic receiver runtime. The adapter applies scene Active changes and
// Presentation lifetime commands; this owner decides delivery and retention.
class HoverCallRuntime {
public:
    using Clock=ScalarTransition::Clock;
    const std::map<ObjectId,HoverCallContext>& received() const { return received_; }
    void receive(ObjectId target,HoverCallContext value) {
        value.releasePending=false;
        received_.insert_or_assign(target,std::move(value));
    }
    void hold(ObjectId target,Object world) {
        if (const auto found=received_.find(target);found!=received_.end()) {
            found->second.frozenWorld=std::move(world);found->second.releasePending=true;
        }
    }
    HoverCallBinding binding(ObjectId target,const HoverCallContext& context,HoverDisplayMode mode) const {
        HoverCallBinding result{target,context.tooltipAnchor?context.tooltipAnchor:context.sourceId,mode};
        result.frozenWorld=context.frozenWorld;result.frozenWidth=context.width;result.frozenHeight=context.height;
        result.tooltipItem=context.tooltipItem;result.itemText=context.itemText;result.placement=context.placement;
        result.releasePending=context.releasePending;
        return result;
    }
    void forget(ObjectId target) {
        received_.erase(target);
        textLayouts_.erase(target);
        if (recentNames_ && recentNames_->receiver==target) recentNames_.reset();
    }
    void clearReceived() {
        received_.clear();
        textLayouts_.clear();
        recentNames_.reset();
        tooltipSource_={};
    }

    std::shared_ptr<const PreparedText> hoverTextLayout(ObjectId target,const TextComponent& base,
        double width,double height,bool fixedSize=true,std::optional<AutomaticTextLimits> limits={}) {
        const auto cached=textLayouts_.find(target);
        if (cached!=textLayouts_.end() && cached->second.width==width && cached->second.height==height &&
            cached->second.fixedSize==fixedSize && cached->second.base==base && cached->second.limits==limits)
            return cached->second.prepared;
        auto sized=base;
        if (fixedSize) { sized.sizeMode=TextSizeMode::Fixed;sized.width=width;sized.height=height; }
        std::shared_ptr<const PreparedText> prepared;
        std::wstring error;
        const auto* previous=cached!=textLayouts_.end()?cached->second.prepared.get():nullptr;
        auto code=TextSystem::prepareText(sized,prepared,error,previous,limits);
        if (FAILED(code) && code!=E_OUTOFMEMORY && !sized.font.path.empty()) {
            sized.font=TextFont{};code=TextSystem::prepareText(sized,prepared,error,previous,limits);
        }
        if (FAILED(code)) prepared.reset();
        textLayouts_.insert_or_assign(target,HoverTextLayout{base,width,height,fixedSize,limits,prepared});
        return prepared;
    }

    std::vector<ObjectId> automaticNameReceivers(std::span<const SceneObject> objects,
        const std::map<ObjectId,std::size_t>& indices) const {
        std::vector<ObjectId> result;
        for (const auto& [id,context]:received_) {
            const auto receiver=indices.find(id);
            if (!context.releasePending && receiver!=indices.end() && automaticName(objects[receiver->second],context))
                result.push_back(id);
        }
        return result;
    }

    std::vector<HoverCallBinding> bindings(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const std::map<ObjectId,std::size_t>& indices,const Screen& screen,const TransformMap* world) {
        std::vector<HoverCallBinding> result;result.reserve(received_.size());
        for (auto& [id,context]:received_) {
            const auto receiver=indices.find(id);
            if (receiver==indices.end() || (!context.tooltipItem && (!objects[receiver->second].hoverDisplay() ||
                !objects[receiver->second].componentEnabled(ComponentType::HoverReceive)))) continue;
            const auto& object=objects[receiver->second];
            auto value=binding(id,context,context.tooltipItem?
                (context.placement?HoverDisplayMode::FollowHoveredX:HoverDisplayMode::Fixed):object.basic.hoverReceive->mode);
            const bool slotText=object.basic.hoverReceive && object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay;
            if (!value.placement && value.mode==HoverDisplayMode::FollowHoveredX) {
                bool legacyText=slotText;
                if (!legacyText && object.basic.childSize && object.componentEnabled(ComponentType::ChildSize)) {
                    const auto child=indices.find(object.basic.childSize->childId);
                    const auto called=received_.find(object.basic.childSize->childId);
                    legacyText=child!=indices.end() && called!=received_.end() && called->second.sourceId==context.sourceId &&
                        objects[child->second].basic.hoverReceive && objects[child->second].componentEnabled(ComponentType::HoverReceive) &&
                        objects[child->second].basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay;
                }
                if (legacyText) value.placement=HoverCallPlacement{.session=context.placementSession};
            }
            if (value.placement) {
                if (!context.placementSession) context.placementSession=std::make_shared<HoverCallPlacementSession>();
                value.placement->session=context.placementSession;
            } else context.placementSession.reset();
            result.push_back(std::move(value));
        }
        for (auto& value:result) {
            const auto& context=received_.at(value.receiver);
            const auto& object=objects[indices.at(value.receiver)];
            const auto* base=automaticName(object,context);
            if (recentNames_ && recentNames_->receiver==value.receiver && (!base || !context.itemText))
                recentNames_.reset();
            if (!base) continue;
            if (context.releasePending) {
                // A released bubble and its caption share the last display size.
                if (const auto cached=textLayouts_.find(value.receiver);cached!=textLayouts_.end())
                    value.textLayout=cached->second.prepared;
                continue;
            }
            auto text=*base;text.content=*context.slotItemName;
            const auto limits=nameLimits(value,context,text,result,objects,graph,indices,screen,world);
            value.textLayout=context.itemText?itemNameLayout(object,text,limits,screen,world):
                hoverTextLayout(value.receiver,text,text.width,text.height,false,limits);
        }
        return result;
    }

    bool itemTooltipChanged(ObjectId source,std::span<const SceneObject> objects,const ObjectGraph& graph,
        const std::map<ObjectId,std::size_t>& indices,const PresentedHoverItem& presented) const {
        const auto owner=indices.find(presented.item);
        const auto* item=owner==indices.end()?nullptr:objects[owner->second].item();
        if (tooltipSource_.source!=source || tooltipSource_.anchor!=presented.anchor ||
            tooltipSource_.item!=presented.item || tooltipSource_.options!=presented.tooltip ||
            std::wstring_view(tooltipSource_.name)!=(item?std::wstring_view(item->name):std::wstring_view{})) return true;
        const auto* text=item && presented.tooltip && presented.tooltip->enabled && !item->name.empty()?
            tooltipText(presented.anchor,*presented.tooltip,objects,graph,indices):nullptr;
        return text?(!tooltipSource_.text || *tooltipSource_.text!=*text):tooltipSource_.text.has_value();
    }

    template<class Adapter> bool dispatch(ObjectEvent event,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,
        std::span<const std::size_t> traversalStarts,const TransformMap* world,bool allowEnter,Adapter&& adapter,
        std::optional<PresentedHoverItem> presented={}) {
        if (event.type!=ObjectEventType::HoverEnter && event.type!=ObjectEventType::HoverLeave) return false;
        const auto release=[&](ObjectId id) {
            const auto found=indices.find(id);
            const auto received=received_.find(id);
            if (found!=indices.end() && (objects[found->second].hoverDisplay() ||
                (received!=received_.end() && received->second.tooltipItem))) {
                const auto& target=objects[found->second];
                const auto style=target.basic.animation && target.componentEnabled(ComponentType::Animation)?
                    target.basic.animation->release:TransitionProfile{};
                auto result=adapter.release(id,style);
                if (result.held) {
                    if (const auto context=received_.find(id);context!=received_.end()) {
                        context->second.releasePending=true;
                        if (result.frozenWorld) context->second.frozenWorld=std::move(result.frozenWorld);
                    }
                    return;
                }
            }
            forget(id);
        };
        if (event.type==ObjectEventType::HoverLeave) {
            if (tooltipSource_.source==event.id) tooltipSource_={};
            std::vector<ObjectId> targets;
            for (const auto& [id,context]:received_) if (context.sourceId==event.id) targets.push_back(id);
            std::sort(targets.begin(),targets.end(),[&](ObjectId a,ObjectId b) {
                const auto left=indices.find(a),right=indices.find(b);
                return left!=indices.end() && (right==indices.end() ||
                    traversalStarts[left->second]<traversalStarts[right->second]);
            });
            // The source may already be inactive/deleted. Its receiver identity
            // is sufficient to deliver the leave and release held resources.
            for (const auto id:targets) release(id);
            return !targets.empty();
        }
        if (!allowEnter || !world) return false;
        const auto source=indices.find(event.id);
        if (source==indices.end()) return false;
        const auto& sender=objects[source->second];
        if (!sender.object.hoverEnabled || !world->contains(event.id) || !world->at(event.id).active) return false;
        HoverCallContext context{event.id,world->at(event.id),sender.object.width,sender.object.height};
        if (!presented) presented=presentedHoverItem(event.id,objects,graph,indices);
        auto tooltip=tooltipSource(event.id,*presented,objects,graph,indices);
        const bool sameTooltip=tooltipSource_.source==tooltip.source && tooltipSource_.anchor==tooltip.anchor &&
            tooltipSource_.item==tooltip.item;
        tooltipSource_=tooltip;
        if (tooltip.item) context.slotItemName=tooltip.name;
        std::vector<ObjectId> targets;
        if (sender.basic.hoverSend && sender.componentEnabled(ComponentType::HoverSend)) targets=sender.basic.hoverSend->targetIds;
        if (tooltip.options && tooltip.options->enabled && !tooltip.name.empty() && tooltip.text) {
            for (const auto id:{tooltip.options->displayObjectId,tooltip.options->textObjectId})
                if (std::find(targets.begin(),targets.end(),id)==targets.end()) targets.push_back(id);
        } else tooltip.options.reset();
        std::vector<ObjectId> stale;
        for (const auto& [id,received]:received_) if (received.sourceId==event.id &&
            std::find(targets.begin(),targets.end(),id)==targets.end()) stale.push_back(id);
        for (const auto id:stale) release(id);
        bool changed=false;
        for (const auto id:targets) {
            const auto receiver=indices.find(id);
            if (receiver==indices.end()) continue;
            const auto& target=objects[receiver->second];
            const bool managed=tooltip.options && (id==tooltip.options->displayObjectId || id==tooltip.options->textObjectId);
            if (!managed && (!target.basic.hoverReceive || !target.componentEnabled(ComponentType::HoverReceive))) continue;
            auto targetContext=context;
            const auto previous=received_.find(id);
            if (sameTooltip && previous!=received_.end() && !previous->second.releasePending)
                targetContext.placementSession=previous->second.placementSession;
            if (managed) {
                targetContext.tooltipItem=tooltip.item;targetContext.tooltipAnchor=tooltip.anchor;
                targetContext.itemText=id==tooltip.options->textObjectId;
                if (const auto pose=world->find(tooltip.anchor);pose!=world->end()) targetContext.world=pose->second;
                if (id==tooltip.options->displayObjectId) targetContext.placement=HoverCallPlacement{
                    tooltip.options->offsetX,tooltip.options->offsetY,tooltip.options->margin,targetContext.placementSession};
            }
            if (managed || target.hoverDisplay()) {
                if (!managed && target.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay &&
                    (!context.slotItemName || context.slotItemName->empty() || !target.basic.text ||
                     !target.componentEnabled(ComponentType::Text))) {
                    if (received_.contains(id)) { release(id);changed=true; }
                    continue;
                }
                if (!managed && (!target.basic.image || !target.componentEnabled(ComponentType::Image) || target.basic.image->path.empty()) &&
                    (!target.basic.rectangle || !target.componentEnabled(ComponentType::Rectangle)) &&
                    (!target.basic.text || !target.componentEnabled(ComponentType::Text))) continue;
                if (!managed && target.basic.hoverReceive->mode!=HoverDisplayMode::Fixed) {
                    bool cyclic=id==event.id;
                    for (auto parent=graph.parent(event.id);parent && !cyclic;parent=graph.parent(*parent)) cyclic=*parent==id;
                    if (cyclic) continue;
                }
                if (!managed && !target.object.active) { adapter.activate(id);changed=true; }
                adapter.reenter(id,received_.contains(id));
            }
            receive(id,std::move(targetContext));changed=true;
        }
        return changed || !stale.empty();
    }

    // A finished notification from an old exit must not erase a new enter.
    // Structural retirement is different: IDs are non-reused scene identities.
    template<class OnRetire> bool retire(ObjectId id,bool structural,OnRetire&& onRetire) {
        const auto found=received_.find(id);
        if (found==received_.end() || (!structural && !found->second.releasePending)) return false;
        forget(id);onRetire(id);return true;
    }
private:
    static const TextComponent* automaticName(const SceneObject& object,const HoverCallContext& context) {
        const bool legacy=object.basic.hoverReceive && object.componentEnabled(ComponentType::HoverReceive) &&
            object.basic.hoverReceive->kind==HoverReceiveKind::SlotItemTextDisplay &&
            object.basic.hoverReceive->mode!=HoverDisplayMode::FollowHoveredObject;
        return (context.itemText || legacy) && object.basic.text && object.componentEnabled(ComponentType::Text) &&
            object.basic.text->sizeMode==TextSizeMode::Automatic && context.slotItemName?&*object.basic.text:nullptr;
    }

    static AutomaticTextLimits nameLimits(const HoverCallBinding& caption,const HoverCallContext& context,
        const TextComponent& text,std::span<const HoverCallBinding> bindings,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices,const Screen& screen,const TransformMap* world) {
        AutomaticTextLimits limits{text.width,std::numeric_limits<double>::max()};
        if (!world) return limits;
        const HoverCallBinding* bubble=nullptr;
        for (std::optional<ObjectId> id=caption.receiver;id;id=graph.parent(*id)) {
            const auto found=std::ranges::find(bindings,*id,&HoverCallBinding::receiver);
            if (found!=bindings.end() && found->source==caption.source && found->placement) {bubble=&*found;break;}
        }
        if (!bubble || !world->contains(bubble->receiver)) return limits;
        const auto source=world->find(caption.source);
        const auto area=screen.workArea(source!=world->end()?source->second.monitorId:context.world.monitorId);
        const auto& bubblePose=world->at(bubble->receiver);
        const auto edge=2*bubble->placement->margin*screen.forMonitor(bubblePose.monitorId).layoutFactor()+4;
        const auto outline=text.outline.enabled && text.outline.opacity>0?text.outline.width:0;
        const auto shadow=text.shadow.enabled && text.shadow.opacity>0?
            text.shadow.distance+text.shadow.blur+text.shadow.spread:0;
        const auto reduce=[&](const Object& pose,std::optional<double> paddingWidth,std::optional<double> paddingHeight) {
            const auto scale=pose.scale*screen.forMonitor(pose.monitorId).layoutFactor();
            if (!std::isfinite(scale) || scale<=0) return;
            auto width=std::max(1.0,(area.width()-edge)/scale);
            auto height=std::max(1.0,(area.height()-edge)/scale);
            const auto axis=rotateScenePoint({1,0},pose.rotation);
            const auto cosine=std::abs(axis.x),sine=std::abs(axis.y);
            if (cosine<1e-6) std::swap(width,height);
            else if (sine>=1e-6) {
                const auto factor=std::min(width/(cosine*width+sine*height),height/(sine*width+cosine*height));
                width*=factor;height*=factor;
            }
            if (paddingWidth) limits.width=std::min(limits.width,std::max(1.0,width-*paddingWidth));
            if (paddingHeight) limits.height=std::min(limits.height,std::max(1.0,height-*paddingHeight));
        };
        if (const auto pose=world->find(caption.receiver);pose!=world->end())
            reduce(pose->second,2*(outline+shadow),2*(outline+shadow));
        double widthOffsets{},heightOffsets{};
        bool widthDriven=true,heightDriven=true;
        for (auto child=caption.receiver;child!=bubble->receiver;) {
            const auto parent=graph.parent(child);
            if (!parent || !indices.contains(*parent) || !world->contains(*parent)) break;
            const auto* link=hoverTextSizeLink(objects[indices.at(*parent)],child);
            if (!link) break;
            widthDriven=widthDriven && link->widthEnabled;heightDriven=heightDriven && link->heightEnabled;
            if (!widthDriven && !heightDriven) break;
            widthOffsets+=link->widthOffset;heightOffsets+=link->heightOffset;
            reduce(world->at(*parent),widthDriven?std::optional(widthOffsets):std::nullopt,
                heightDriven?std::optional(heightOffsets):std::nullopt);
            child=*parent;
        }
        return limits;
    }

    // Signature of the last delivered tooltip configuration. InputSystem
    // remains the sole owner of the actual hovered object.
    struct TooltipSource {
        ObjectId source{},anchor{},item{};std::optional<ItemTooltipOptions> options;std::wstring name;
        std::optional<TextComponent> text;
        bool operator==(const TooltipSource&) const = default;
    };
    static const TextComponent* tooltipText(ObjectId source,const ItemTooltipOptions& options,
        std::span<const SceneObject> objects,const ObjectGraph& graph,const std::map<ObjectId,std::size_t>& indices) {
        const auto root=indices.find(options.displayObjectId),text=indices.find(options.textObjectId);
        if (root==indices.end() || text==indices.end() || !objects[text->second].basic.text ||
            !objects[text->second].componentEnabled(ComponentType::Text)) return nullptr;
        bool descendant=false;
        for (auto node=options.textObjectId;node;) {
            if (node==options.displayObjectId) {descendant=true;break;}
            const auto parent=graph.parent(node);node=parent.value_or(0);
        }
        if (!descendant) return nullptr;
        for (auto node=source;node;) {
            if (node==options.displayObjectId) return nullptr;
            const auto parent=graph.parent(node);node=parent.value_or(0);
        }
        return &*objects[text->second].basic.text;
    }
    static TooltipSource tooltipSource(ObjectId source,const PresentedHoverItem& presented,
        std::span<const SceneObject> objects,const ObjectGraph& graph,
        const std::map<ObjectId,std::size_t>& indices) {
        TooltipSource result;result.source=source;
        const auto item=indices.find(presented.item);
        if (item==indices.end()) return result;
        const auto* value=objects[item->second].item();
        if (!value) return result;
        result.anchor=presented.anchor;result.item=presented.item;
        result.options=presented.tooltip;result.name=value->name;
        if (result.options && result.options->enabled && !result.name.empty())
            if (const auto* text=tooltipText(result.anchor,*result.options,objects,graph,indices)) result.text=*text;
        return result;
    }
    struct HoverTextLayout {
        TextComponent base;
        double width{},height{};
        bool fixedSize{};
        std::optional<AutomaticTextLimits> limits;
        std::shared_ptr<const PreparedText> prepared;
    };
    struct RecentNames {
        ObjectId receiver{};
        TextComponent style;
        AutomaticTextLimits limits;
        double scale{};
        std::array<wchar_t,LOCALE_NAME_MAX_LENGTH> locale{};
        std::array<std::shared_ptr<const PreparedText>,16> layouts{};
    };
    // A held tooltip can change sources repeatedly before its release completes.
    // Share the immutable layout and its renderer lookup for one receiver only.
    std::shared_ptr<const PreparedText> itemNameLayout(const SceneObject& object,const TextComponent& text,
        AutomaticTextLimits limits,const Screen& screen,const TransformMap* world) {
        const auto id=object.id;
        const auto& style=*object.basic.text;
        const auto* pose=world && world->contains(id)?&world->at(id):nullptr;
        const auto scale=pose?pose->scale*screen.forMonitor(pose->monitorId).layoutFactor():0;
        std::array<wchar_t,LOCALE_NAME_MAX_LENGTH> locale{};
        if (!std::isfinite(scale) || scale<=0 || object.item() || object.basic.rectangle ||
            !style.font.path.empty() || style.font.family.size()>128 || style.content.size()>128 ||
            text.content.size()>128 || style.outline.enabled || style.shadow.enabled ||
            !GetUserDefaultLocaleName(locale.data(),LOCALE_NAME_MAX_LENGTH)) {
            recentNames_.reset();
            return hoverTextLayout(id,text,text.width,text.height,false,limits);
        }
        if (!recentNames_ || recentNames_->receiver!=id || recentNames_->style!=style ||
            recentNames_->limits!=limits || recentNames_->scale!=scale || recentNames_->locale!=locale) {
            // A prior layout can still identify a raster at the previous scale.
            textLayouts_.erase(id);
            recentNames_.emplace(RecentNames{id,style,limits,scale,locale});
        }
        auto& layouts=recentNames_->layouts;
        const auto found=std::ranges::find_if(layouts,[&](const auto& layout) {
            return layout && layout->value.content==text.content;
        });
        if (found!=layouts.end()) {
            const auto current=textLayouts_.find(id);
            if (current!=textLayouts_.end() && current->second.prepared==*found) return *found;
            auto prepared=*found;
            std::rotate(layouts.begin(),found,found+1);
            textLayouts_.insert_or_assign(id,HoverTextLayout{text,text.width,text.height,false,limits,prepared});
            return prepared;
        }
        auto prepared=hoverTextLayout(id,text,text.width,text.height,false,limits);
        if (!prepared || !prepared->warning.empty()) {
            layouts={};
        } else if (!prepared->boundedAutomatic) {
            // Plain glyphs only. Include overhang, outward rounding and the
            // pixel guards in a conservative 128 KiB BGRA limit per layout.
            const auto width=(prepared->width+prepared->overhangLeft+prepared->overhangRight)*scale+4;
            const auto height=(prepared->height+prepared->overhangTop+prepared->overhangBottom)*scale+4;
            if (width*height<=32*1024) {
                std::move_backward(layouts.begin(),layouts.end()-1,layouts.end());
                layouts.front()=prepared;
            }
        }
        return prepared;
    }
    std::optional<RecentNames> recentNames_;
    std::map<ObjectId,HoverCallContext> received_;
    std::map<ObjectId,HoverTextLayout> textLayouts_;
    TooltipSource tooltipSource_;
};
}
