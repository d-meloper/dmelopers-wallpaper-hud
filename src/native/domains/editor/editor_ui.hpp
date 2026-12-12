#pragma once
#include "core/bounds.hpp"
#include "editor_resize_handles.hpp"
#include "native/domains/rendering/renderer.hpp"
#include "native/domains/scene/scene_runtime.hpp"
#include <array>
#include <initializer_list>
#include <limits>
#include <memory>
#include <set>

namespace hud {
inline constexpr std::int64_t marqueeLoadOrder=std::numeric_limits<std::int64_t>::max();
inline constexpr unsigned editorMarqueePart=64;
inline constexpr unsigned editorClippedSelectionPart=65;
// Use an editor-only render key even when a dash ID overlaps a scene object.
inline constexpr unsigned editorDashedSelectionPart=66;

struct EditorRenderPalette {
    static std::shared_ptr<const DecodedImage> colour(std::initializer_list<std::uint8_t> bgra) {
        auto image=std::make_shared<DecodedImage>(); image->width=image->height=1; image->stride=4;
        // Atlas surfaces avoid a swap chain for editor decoration. Every
        // rectangle shares a single pixel of its colour while editing.
        image->atlas.push_back({1,1,4,{}}); image->atlas.back().pixels=bgra;
        image->frames.push_back({0,0,0,0});
        return image;
    }
    static std::shared_ptr<const DecodedImage> colour(editor_selection_style::Color bgr) {
        return colour({bgr[0],bgr[1],bgr[2],0xff});
    }
    std::shared_ptr<const DecodedImage> cyan=colour(editor_selection_style::stroke);
    std::shared_ptr<const DecodedImage> fill=colour({0x20,0x1b,0x10,0x20});
    std::shared_ptr<const DecodedImage> dark=colour(editor_selection_style::shadow);
};

// Body output is authoritative for aliases, disabled components and retained
// parts. A warm editor cache never scans this borrowed source.
struct EditorPaintSource {
    const std::array<std::vector<RenderItem>,sceneSurfaceCount>* layers{};
    std::uint64_t revision{};
    bool changed{};
};
struct EditorPaintOrder {
    SortingLayer sortingLayer{};
    std::int64_t loadOrder{};
    unsigned slotDepth{};
    DetailPaintTier detailTier{};
    bool operator==(const EditorPaintOrder&) const=default;
};
inline constexpr bool sortingLess(const EditorPaintOrder& a,const EditorPaintOrder& b) {
    return sortingLessWithSlotDepth(a,b);
}
inline constexpr EditorPaintOrder editorPaintOrder(ScenePaintOrder order) {
    return {order.pose->sortingLayer,order.pose->loadOrder,order.slotDepth,order.detailTier};
}
struct EditorGroupOutline {
    PixelRect bounds;
    unsigned surface{};
    EditorPaintOrder order;
    bool operator==(const EditorGroupOutline&) const=default;
};

inline BoundsRect editorBodyDestination(const Geometry& body,const Screen& screen) {
    const auto factor=screen.renderFactor();
    return {body.window.left+body.left*factor,body.window.top+body.top*factor,
        body.window.left+body.right*factor,body.window.top+body.bottom*factor};
}

inline EditorResizeFrame editorSelectionResizeFrame(PixelRect bounds,unsigned surface,const Screen& screen,
    const Geometry* body,double padding) {
    const auto box=body?editorBodyDestination(*body,screen):
        BoundsRect{double(bounds.left),double(bounds.top),double(bounds.right),double(bounds.bottom)};
    SceneResizeFrame frame;
    frame.center={(box.left+box.right)/2,(box.top+box.bottom)/2};
    frame.width=box.width();frame.height=box.height();frame.aggregate=!body;
    if (body && std::remainder(body->rotation,360.0)!=0) {
        const auto pivot=body->pivotPixels;
        const auto offset=unrotateScenePoint({frame.center.x-pivot.x,frame.center.y-pivot.y},body->rotation);
        frame.center={pivot.x+offset.x,pivot.y+offset.y};
        frame.xAxis=unrotateScenePoint({1,0},body->rotation);
        frame.yAxis=unrotateScenePoint({0,1},body->rotation);
    }
    return {frame,desktopSurface(surface)?desktopFrontSurface:surface,padding};
}

inline std::optional<std::pair<int,int>> editorStrokeOverlap(const std::array<Point,4>& stroke,
    PixelRect strip,bool horizontal) {
    const auto along=[horizontal](Point p) { return horizontal?p.x:p.y; };
    const auto across=[horizontal](Point p) { return horizontal?p.y:p.x; };
    const double bandStart=horizontal?strip.top:strip.left,bandEnd=horizontal?strip.bottom:strip.right;
    const int first=horizontal?strip.left:strip.top,last=horizontal?strip.right:strip.bottom;
    double low=last,high=first;
    double minAcross=across(stroke.front()),maxAcross=minAcross;
    const auto add=[&](double value) { low=std::min(low,value);high=std::max(high,value); };
    for (std::size_t index=0;index<stroke.size();++index) {
        const auto a=stroke[index],b=stroke[(index+1)%stroke.size()];
        const auto start=across(a),end=across(b);
        minAcross=std::min(minAcross,start);maxAcross=std::max(maxAcross,start);
        if (start>=bandStart && start<=bandEnd) add(along(a));
        if (start!=end) for (const auto edge:{bandStart,bandEnd})
            if (edge>=std::min(start,end) && edge<=std::max(start,end))
                add(along(a)+(along(b)-along(a))*(edge-start)/(end-start));
    }
    low=std::max(low,double(first));high=std::min(high,double(last));
    if (minAcross>=bandEnd || maxAcross<=bandStart || low>=high) return {};
    return std::pair{static_cast<int>(std::floor(low)),static_cast<int>(std::ceil(high))};
}

// Editor decoration participates in the same compositor ordering as images.
inline std::array<std::vector<RenderItem>,sceneSurfaceCount> editorRenderItems(
    std::span<const SceneObject> objects,const ObjectGraph& graph,const TransformMap& world,
    const Screen& screen,const std::set<ObjectId>& selected,std::optional<PixelRect> marquee,
    const EditorRenderPalette& palette,
    std::span<const std::optional<PixelRect>> cachedBounds={},const SceneHierarchy* hierarchy=nullptr,
    std::span<const std::optional<Geometry>> cachedGeometry={},std::optional<ObjectId> hovered={},
    const std::array<std::vector<RenderItem>,sceneSurfaceCount>* painted=nullptr,
    std::span<const EditorGroupOutline> groups={},std::span<const EditorGroupOutline> partialGroups={},
    std::optional<PixelRect>* multiSelectionBounds=nullptr,bool selectingRange=false,
    std::optional<EditorResizeFrame>* resizeFrame=nullptr) {
    std::array<std::vector<RenderItem>,sceneSurfaceCount> result;
    if (resizeFrame) resizeFrame->reset();
    using SurfaceOrders=std::array<std::optional<EditorPaintOrder>,sceneSurfaceCount>;
    std::vector<SurfaceOrders> ownOrders,subtreeOrders;
    const auto include=[](auto& destination,const EditorPaintOrder& order) {
        if (!destination || sortingLess(*destination,order)) destination=order;
    };
    if (painted && hierarchy) {
        ownOrders.resize(objects.size());
        for (unsigned layer=0;layer<sceneSurfaceCount;++layer) for (const auto& item:(*painted)[layer]) {
            if (item.opacity<=0) continue;
            const auto found=hierarchy->indices.find(item.id);
            if (found!=hierarchy->indices.end())
                include(ownOrders[found->second][layer],{item.sortingLayer,item.loadOrder,item.slotDepth,item.detailTier});
        }
        subtreeOrders=ownOrders;
        for (auto it=hierarchy->traversal.rbegin();it!=hierarchy->traversal.rend();++it) {
            const auto parent=hierarchy->parents[*it];
            if (parent!=SceneHierarchy::none) for (unsigned layer=0;layer<sceneSurfaceCount;++layer)
                if (subtreeOrders[*it][layer]) include(subtreeOrders[parent][layer],*subtreeOrders[*it][layer]);
        }
    }
    const auto paintLocation=[&](std::size_t index) {
        const auto& object=objects[index];
        const auto paint=hierarchy?scenePaintOrder(objects,*hierarchy,world,index):ScenePaintOrder{&world.at(object.id)};
        const auto layer=sceneSurface(*paint.pose);
        auto order=editorPaintOrder(paint);
        const bool group=(object.basic.inputGroup && object.componentEnabled(ComponentType::InputGroup)) ||
            !object.basic.image || !object.componentEnabled(ComponentType::Image);
        if (!ownOrders.empty()) {
            const auto& actual=(group?subtreeOrders:ownOrders)[index][layer];
            if (actual) order=*actual;
        }
        return std::pair{layer,order};
    };
    std::uint64_t id=UINT64_MAX;
    const auto rectangle=[&](unsigned layer,PixelRect r,const auto& image,EditorPaintOrder order,unsigned part=0) {
        r={std::max(r.left,screen.desktopBounds().left),std::max(r.top,screen.desktopBounds().top),
            std::min(r.right,screen.desktopBounds().right),std::min(r.bottom,screen.desktopBounds().bottom)};
        if (r.width()<=0 || r.height()<=0) return;
        result[layer].push_back({id--,image,Geometry{r,0,0,r.width()/screen.factor(),r.height()/screen.factor()},0,order.loadOrder});
        result[layer].back().sortingLayer=order.sortingLayer;
        result[layer].back().slotDepth=order.slotDepth;
        result[layer].back().detailTier=order.detailTier;
        result[layer].back().part=part;
    };
    const auto outlineEdges=[](auto r,auto thickness) {
        return std::array<decltype(r),4>{{{r.left,r.top,r.right,std::min(r.bottom,r.top+thickness)},
            {r.left,std::max(r.top,r.bottom-thickness),r.right,r.bottom},
            {r.left,r.top+thickness,std::min(r.right,r.left+thickness),r.bottom-thickness},
            {std::max(r.left,r.right-thickness),r.top+thickness,r.right,r.bottom-thickness}}};
    };
    const auto outline=[&](unsigned layer,PixelRect r,int thickness,const auto& image,EditorPaintOrder order,unsigned part=0) {
        for (const auto& edge:outlineEdges(r,thickness)) rectangle(layer,edge,image,order,part);
    };
    const auto expand=[](auto r,auto padding) {
        return decltype(r){r.left-padding,r.top-padding,r.right+padding,r.bottom+padding};
    };
    std::vector<PixelRect> solidStrokes;
    std::vector<std::array<Point,4>> rotatedStrokes;
    std::optional<PixelRect> selectedBounds;
    SurfaceOrders selectedOrders;
    std::size_t selectedCount{};
    const auto unitCount=selected.size()+groups.size();
    const auto selectionOutline=[&](PixelRect bounds,unsigned layer,EditorPaintOrder order,const Geometry* body=nullptr) {
        if (bounds.width()<=0 || bounds.height()<=0) return;
        constexpr auto outer=editor_selection_style::outlineWidth,inner=editor_selection_style::lineWidth;
        const auto full=expand(bounds,outer);
        const bool rotated=body && std::remainder(body->rotation,360.0)!=0;
        if (rotated) {
            // The integer window encloses the rotated object for clipping. Its
            // unrotated destination and pivot are the visible outline's owner.
            const auto destination=editorBodyDestination(*body,screen);
            const auto pivot=body->pivotPixels;
            const auto paint=[&](double padding,const auto& colour,bool excludesDashes) {
                for (const auto& edge:outlineEdges(expand(destination,padding),padding)) {
                    const auto placement=rotatedPixelGeometry(edge.left,edge.top,edge.right,edge.bottom,screen,body->rotation,pivot);
                    if (!placement) continue;
                    result[layer].push_back({id--,colour,*placement,0,order.loadOrder});
                    result[layer].back().sortingLayer=order.sortingLayer;
                    result[layer].back().slotDepth=order.slotDepth;
                    result[layer].back().detailTier=order.detailTier;
                    if (excludesDashes) {
                        const auto rotate=[&](double x,double y) {
                            const auto offset=unrotateScenePoint({x-pivot.x,y-pivot.y},body->rotation);
                            return Point{pivot.x+offset.x,pivot.y+offset.y};
                        };
                        rotatedStrokes.push_back({rotate(edge.left,edge.top),rotate(edge.right,edge.top),
                            rotate(edge.right,edge.bottom),rotate(edge.left,edge.bottom)});
                    }
                }
            };
            paint(outer,palette.dark,!selectingRange && !partialGroups.empty());
            paint(inner,palette.cyan,false);
        } else {
            outline(layer,full,outer,palette.dark,order);
            outline(layer,expand(bounds,inner),inner,palette.cyan,order);
        }
        const auto& desktop=screen.desktopBounds();
        if (full.left>=desktop.right || full.right<=desktop.left || full.top>=desktop.bottom || full.bottom<=desktop.top) return;
        if (resizeFrame && !selectingRange && unitCount==1)
            *resizeFrame=editorSelectionResizeFrame(bounds,layer,screen,body,1);
        if (selectingRange || (unitCount<2 && partialGroups.empty())) return;
        if (!rotated && !partialGroups.empty()) {
            const auto edges=outlineEdges(full,outer);
            solidStrokes.insert(solidStrokes.end(),edges.begin(),edges.end());
        }
        if (selectedBounds) {
            auto& r=*selectedBounds;
            r={std::min(r.left,bounds.left),std::min(r.top,bounds.top),
                std::max(r.right,bounds.right),std::max(r.bottom,bounds.bottom)};
        } else selectedBounds=bounds;
        include(selectedOrders[layer],order);
        ++selectedCount;
    };
    const auto dashedOutline=[&](PixelRect r,unsigned layer,EditorPaintOrder order,
        unsigned part=editorDashedSelectionPart,bool excludeSolid=false) {
        constexpr int thickness=2,dash=6,period=10;
        const auto& desktop=screen.desktopBounds();
        const auto edge=[&](PixelRect strip,bool horizontal) {
            if (strip.width()<=0 || strip.height()<=0 ||
                strip.left>=desktop.right || strip.right<=desktop.left ||
                strip.top>=desktop.bottom || strip.bottom<=desktop.top) return;
            const int origin=horizontal?strip.left:strip.top;
            const int first=std::max(origin,horizontal?desktop.left:desktop.top);
            const int last=std::min(horizontal?strip.right:strip.bottom,horizontal?desktop.right:desktop.bottom);
            std::vector<std::pair<int,int>> covered;
            if (excludeSolid) for (const auto& solid:solidStrokes) {
                const PixelRect overlap{std::max(strip.left,solid.left),std::max(strip.top,solid.top),
                    std::min(strip.right,solid.right),std::min(strip.bottom,solid.bottom)};
                if (overlap.width()>0 && overlap.height()>0)
                    covered.emplace_back(horizontal?overlap.left:overlap.top,horizontal?overlap.right:overlap.bottom);
            }
            if (excludeSolid) for (const auto& stroke:rotatedStrokes)
                if (const auto overlap=editorStrokeOverlap(stroke,strip,horizontal)) covered.push_back(*overlap);
            std::sort(covered.begin(),covered.end());
            const auto paint=[&](int begin,int end) {
                for (int start=begin-(begin-origin)%period;start<end;start+=period) {
                    const auto a=std::max(start,begin),b=std::min(start+dash,end);
                    if (a<b) rectangle(layer,horizontal?PixelRect{a,strip.top,b,strip.bottom}:
                        PixelRect{strip.left,a,strip.right,b},palette.cyan,order,part);
                }
            };
            int start=first;
            for (const auto& [begin,end]:covered) {
                if (begin>start) paint(start,std::min(begin,last));
                start=std::max(start,end);
                if (start>=last) return;
            }
            paint(start,last);
        };
        const auto edges=outlineEdges(r,thickness);
        for (std::size_t i=0;i<edges.size();++i) edge(edges[i],i<2);
    };
    const auto bodyGeometry=[&](std::size_t index) -> std::optional<Geometry> {
        const auto& object=objects[index];
        if (!object.basic.image || !object.componentEnabled(ComponentType::Image)) return {};
        if (cachedGeometry.size()==objects.size()) return cachedGeometry[index];
        return objectGeometry(object,world.at(object.id),screen);
    };
    const auto objectBounds=[&](std::size_t index,const std::optional<Geometry>& body) -> std::optional<PixelRect> {
        const auto& object=objects[index];
        std::optional<PixelRect> bounds;
        if (body) bounds=body->window;
        else if (object.basic.image && cachedGeometry.size()==objects.size()) {
            if (cachedGeometry[index]) bounds=cachedGeometry[index]->window;
        }
        else if (cachedBounds.size()==objects.size()) bounds=cachedBounds[index];
        else if (const auto g=objectGeometry(object,world.at(object.id),screen)) bounds=g->window;
        else if (!object.basic.image) {
            std::vector<Geometry> children;
            for (const auto& child:objects) {
                auto parent=graph.parent(child.id); bool descendant=false;
                while (parent) { if (*parent==object.id) { descendant=true; break; } parent=graph.parent(*parent); }
                if (descendant && world.at(child.id).active)
                    if (const auto childGeometry=objectGeometry(child,world.at(child.id),screen)) children.push_back(*childGeometry);
            }
            bounds=sceneBounds(children);
            if (!bounds) if (const auto handle=geometry(world.at(object.id),12,12,screen)) bounds=handle->window;
        }
        return bounds;
    };
    if (hovered) {
        std::optional<std::size_t> index;
        if (hierarchy) {
            if (const auto found=hierarchy->indices.find(*hovered);found!=hierarchy->indices.end()) index=found->second;
        } else for (std::size_t i=0;i<objects.size();++i) if (objects[i].id==*hovered) { index=i; break; }
        if (index && world.at(*hovered).active) {
            const auto body=bodyGeometry(*index);
            if (const auto bounds=objectBounds(*index,body)) {
                const auto desktop=screen.desktopBounds();
                const PixelRect visible{std::max(bounds->left,desktop.left),std::max(bounds->top,desktop.top),
                    std::min(bounds->right,desktop.right),std::min(bounds->bottom,desktop.bottom)};
                if (visible.width()>0 && visible.height()>0) {
                    // A single shared pixel supplies the editor tint. A separate
                    // visual part keeps selection-border identities unchanged.
                    const auto [layer,order]=paintLocation(*index);
                    const auto shape=body && std::remainder(body->rotation,360.0)!=0?*body:
                        Geometry{visible,0,0,visible.width()/screen.factor(),visible.height()/screen.factor()};
                    result[layer].push_back({UINT64_MAX,palette.cyan,shape,0,order.loadOrder,{},1,0.24f});
                    result[layer].back().sortingLayer=order.sortingLayer;
                    result[layer].back().slotDepth=order.slotDepth;
                    result[layer].back().detailTier=order.detailTier;
                }
            }
        }
    }
    std::vector<std::size_t> selectedIndices;
    if (hierarchy) {
        for (auto objectId:selected) if (const auto found=hierarchy->indices.find(objectId);found!=hierarchy->indices.end()) selectedIndices.push_back(found->second);
        std::sort(selectedIndices.begin(),selectedIndices.end());
    } else for (std::size_t index=0;index<objects.size();++index) if (selected.contains(objects[index].id)) selectedIndices.push_back(index);
    for (auto index:selectedIndices) {
        const auto& object=objects[index];
        if (!world.at(object.id).active) continue;
        auto body=bodyGeometry(index);
        const auto bounds=objectBounds(index,body);
        if (bounds) {
            if (!body && resizeFrame && !selectingRange && unitCount==1) {
                const auto logical=cachedGeometry.size()==objects.size()?cachedGeometry[index]:
                    objectGeometry(object,world.at(object.id),screen);
                // A rotation applies to one logical body. A selected subtree
                // whose outline includes descendants uses its aggregate bounds.
                if (logical && logical->window==*bounds) body=logical;
            }
            const auto [layer,order]=paintLocation(index);
            selectionOutline(*bounds,layer,order,body?&*body:nullptr);
        }
    }
    for (const auto& group:groups) selectionOutline(group.bounds,group.surface,group.order);
    // Put the aggregate just outside the solid stroke so it stays visible
    // even when selected objects share the same bounds.
    const auto multi=selectedCount>=2?std::optional(expand(*selectedBounds,6)):std::nullopt;
    if (multiSelectionBounds) *multiSelectionBounds=multi;
    if (!selectingRange) for (const auto& group:partialGroups) {
        if (selectedCount<2 || group.bounds!=*selectedBounds)
            dashedOutline(expand(group.bounds,2),group.surface,group.order,editorDashedSelectionPart,true);
    }
    if (multi) {
        std::optional<EditorPaintOrder> order;
        unsigned contributors=0,surface=0;
        for (unsigned layer=0;layer<sceneSurfaceCount;++layer) if (selectedOrders[layer]) {
            ++contributors; surface=layer;
            include(order,*selectedOrders[layer]);
        }
        if (resizeFrame && selectedCount==unitCount) {
            unsigned front=desktopFrontSurface;
            for (unsigned layer=1;layer<desktopFrontSurface;++layer)
                if (selectedOrders[layer]) front=layer;
            *resizeFrame=editorSelectionResizeFrame(*selectedBounds,front,screen,nullptr,5);
        }
        if (contributors==1) dashedOutline(*multi,surface,*order);
        else {
            dashedOutline(*multi,desktopFrontSurface,selectedOrders[desktopFrontSurface].value_or(*order));
            // Higher HUD windows can cover the front Desktop band. Paint there
            // too, within their existing regions, to keep the same outline.
            for (unsigned layer=1;layer<desktopFrontSurface;++layer)
                if (selectedOrders[layer]) dashedOutline(*multi,layer,*selectedOrders[layer],editorClippedSelectionPart);
        }
    }
    if (marquee) {
        // The Desktop front band carries the whole marquee. Normal and Topmost
        // copies are clipped to their existing HUD window regions by the host.
        const EditorPaintOrder order{SortingLayer::InventoryHighlight,marqueeLoadOrder,std::numeric_limits<unsigned>::max(),
            DetailPaintTier::Overlay};
        for (unsigned layer=1;layer<sceneSurfaceCount;++layer) {
            rectangle(layer,*marquee,palette.fill,order,editorMarqueePart);
            outline(layer,*marquee,1,palette.cyan,order,editorMarqueePart);
        }
    }
    return result;
}

class EditorRenderCache {
public:
    const std::array<std::vector<RenderItem>,sceneSurfaceCount>& items(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const TransformMap& world,const Screen& screen,const std::set<ObjectId>& selected,
        std::optional<PixelRect> marquee,std::span<const std::optional<PixelRect>> bounds,std::uint64_t revision,
        const SceneHierarchy& hierarchy,std::span<const std::optional<Geometry>> geometry,std::optional<ObjectId> hovered={},
        std::uint64_t orderRevision=0,EditorPaintSource paint={},std::span<const EditorGroupOutline> groups={},
        std::span<const EditorGroupOutline> partialGroups={},bool selectingRange=false,bool wantResizeFrame=false) {
        if (valid_ && !paint.changed && revision_==revision && orderRevision_==orderRevision &&
            paintRevision_==paint.revision && hasPaintSource_==bool(paint.layers) &&
            selected_==selected && marquee_==marquee && hovered_==hovered && selectingRange_==selectingRange &&
            wantResizeFrame_==wantResizeFrame &&
            std::ranges::equal(groups_,groups) && std::ranges::equal(partialGroups_,partialGroups)) return items_;
        if (!palette_) palette_.emplace();
        if (!wantResizeFrame) resizeFrame_.reset();
        items_=editorRenderItems(objects,graph,world,screen,selected,marquee,*palette_,bounds,&hierarchy,geometry,hovered,paint.layers,
            groups,partialGroups,&multiSelectionBounds_,selectingRange,wantResizeFrame?&resizeFrame_:nullptr);
        for (auto& layer:items_) std::stable_sort(layer.begin(),layer.end(),[](const auto& a,const auto& b) { return sortingLess(a,b); });
        revision_=revision; orderRevision_=orderRevision; paintRevision_=paint.revision;hasPaintSource_=bool(paint.layers);
        selected_=selected; marquee_=marquee; hovered_=hovered; groups_.assign(groups.begin(),groups.end());
        partialGroups_.assign(partialGroups.begin(),partialGroups.end()); selectingRange_=selectingRange;
        wantResizeFrame_=wantResizeFrame;valid_=true;
        return items_;
    }
    void clear() {
        if (!valid_ && !palette_) return;
        items_={}; selected_.clear(); groups_.clear(); partialGroups_.clear(); multiSelectionBounds_.reset();
        resizeFrame_.reset();resizeDecorations_.clearBadge();
        marquee_.reset(); hovered_.reset(); palette_.reset(); valid_=false;
    }
    const std::optional<PixelRect>& multiSelectionBounds() const { return multiSelectionBounds_; }
    const std::optional<EditorResizeFrame>& resizeFrame() const { return resizeFrame_; }
    void appendResizeDecorations(std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
        std::array<std::vector<Geometry>,sceneSurfaceCount>& placements,const Screen& screen,
        std::span<const EditorResizeHandle> handles,const std::optional<EditorResizeBadge>& badge,
        const std::optional<EditorResizeFrame>& itemFrame={},bool itemMoveActive=false) {
        resizeDecorations_.append(items,placements,screen,handles,badge,itemFrame,itemMoveActive);
    }
private:
    std::array<std::vector<RenderItem>,sceneSurfaceCount> items_;
    std::optional<EditorRenderPalette> palette_;
    EditorResizeDecorations resizeDecorations_;
    std::optional<EditorResizeFrame> resizeFrame_;
    std::set<ObjectId> selected_;
    std::vector<EditorGroupOutline> groups_,partialGroups_;
    std::optional<PixelRect> marquee_,multiSelectionBounds_;
    std::optional<ObjectId> hovered_;
    std::uint64_t revision_{};
    std::uint64_t orderRevision_{};
    std::uint64_t paintRevision_{};
    bool hasPaintSource_{};
    bool selectingRange_{};
    bool wantResizeFrame_{};
    bool valid_{};
};
}
