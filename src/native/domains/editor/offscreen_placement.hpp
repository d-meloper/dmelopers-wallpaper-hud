#pragma once

#include "native/domains/editor/edit_mode_groups.hpp"
#include "core/bounds.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <vector>

namespace hud::offscreen_placement {

inline bool changed(const Object& before,const Object& after) {
    return before.x!=after.x || before.y!=after.y || before.width!=after.width || before.height!=after.height ||
        before.scale!=after.scale || before.rotation!=after.rotation || before.monitorId!=after.monitorId;
}

namespace detail {

inline BoundsRect clipToBounds(const PixelRect& rect,const BoundsRect& bounds) {
    return {std::max(bounds.left,double(rect.left)),std::max(bounds.top,double(rect.top)),
        std::min(bounds.right,double(rect.right)),std::min(bounds.bottom,double(rect.bottom))};
}

inline double unionFraction(std::span<const BoundsRect> intersections,const BoundsRect& bounds) {
    std::vector<double> edges;
    for (const auto& rect:intersections) {edges.push_back(rect.left);edges.push_back(rect.right);}
    std::ranges::sort(edges);
    edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
    double fraction=0;
    for (std::size_t i=1;i<edges.size();++i) {
        std::vector<std::pair<double,double>> spans;
        for (const auto& rect:intersections)
            if (rect.left<=edges[i-1] && rect.right>=edges[i]) spans.emplace_back(rect.top,rect.bottom);
        std::ranges::sort(spans);
        auto coveredEnd=bounds.top;
        double coveredHeight=0;
        for (const auto& [top,bottom]:spans) {
            if (bottom<=coveredEnd) continue;
            coveredHeight+=bottom-std::max(coveredEnd,top);
            coveredEnd=bottom;
        }
        fraction+=((edges[i]-edges[i-1])/bounds.width())*(coveredHeight/bounds.height());
    }
    return fraction;
}

inline void appendTaskbarOcclusion(const PixelRect& taskbar,const PixelRect& display,
    std::span<const PixelRect> displays,const BoundsRect& bounds,std::vector<BoundsRect>& occlusions) {
    const PixelRect bar{std::max(taskbar.left,display.left),std::max(taskbar.top,display.top),
        std::min(taskbar.right,display.right),std::min(taskbar.bottom,display.bottom)};
    const auto clipped=clipToBounds(bar,bounds);
    if (clipped.left>=clipped.right || clipped.top>=clipped.bottom) return;

    const bool horizontal=double(taskbar.right)-taskbar.left>=double(taskbar.bottom)-taskbar.top;
    const bool atFirstEdge=horizontal?bar.top==display.top:bar.left==display.left;
    const bool atLastEdge=horizontal?bar.bottom==display.bottom:bar.right==display.right;
    if (atFirstEdge==atLastEdge) return;
    const auto edge=horizontal?(atFirstEdge?display.top:display.bottom):(atFirstEdge?display.left:display.right);
    const auto begin=horizontal?clipped.left:clipped.top;
    const auto end=horizontal?clipped.right:clipped.bottom;

    const auto boundsStart=horizontal?bounds.top:bounds.left;
    const auto boundsEnd=horizontal?bounds.bottom:bounds.right;
    const bool crossesEdge=atFirstEdge?boundsStart<edge:boundsEnd>edge;
    if (!crossesEdge) {
        occlusions.push_back(clipped);
        return;
    }

    // A crossing protects only the span that continues into an adjoining display.
    std::vector<std::pair<double,double>> seams;
    for (const auto& neighbor:displays) {
        const auto lower=horizontal?neighbor.top:neighbor.left;
        const auto upper=horizontal?neighbor.bottom:neighbor.right;
        if (atFirstEdge?lower>=edge || upper<edge:lower>edge || upper<=edge) continue;
        const auto sharedBegin=std::max(begin,double(horizontal?neighbor.left:neighbor.top));
        const auto sharedEnd=std::min(end,double(horizontal?neighbor.right:neighbor.bottom));
        if (sharedBegin<sharedEnd) seams.emplace_back(sharedBegin,sharedEnd);
    }
    std::ranges::sort(seams);
    const auto append=[&](double first,double last) {
        if (first>=last) return;
        occlusions.push_back(horizontal?BoundsRect{first,clipped.top,last,clipped.bottom}:
            BoundsRect{clipped.left,first,clipped.right,last});
    };
    auto next=begin;
    for (const auto& [first,last]:seams) {
        append(next,first);
        next=std::max(next,last);
    }
    append(next,end);
}

}

inline bool mostlyOutside(const BoundsRect& bounds,const Screen& screen,std::span<const PixelRect> taskbars={}) {
    const auto width=bounds.width(),height=bounds.height();
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) return false;
    std::vector<PixelRect> displays;
    const auto addDisplay=[&](const PixelRect& display) {
        if (display.left<display.right && display.top<display.bottom) displays.push_back(display);
    };
    if (screen.monitors.empty()) addDisplay(screen.pixels);
    else for (const auto& monitor:screen.monitors) addDisplay(monitor.pixels);
    if (displays.empty()) return false;

    std::vector<BoundsRect> intersections;
    for (const auto& display:displays) {
        const auto overlap=detail::clipToBounds(display,bounds);
        if (overlap.left<overlap.right && overlap.top<overlap.bottom) intersections.push_back(overlap);
    }
    // Count overlapping monitors and taskbar occlusions once each.
    const auto visibleFraction=detail::unionFraction(intersections,bounds);
    constexpr double maxVisibleFraction=0.35;
    constexpr double error=8*std::numeric_limits<double>::epsilon();
    if (visibleFraction<=maxVisibleFraction+error) return true;
    std::vector<BoundsRect> occlusions;
    for (const auto& taskbar:taskbars) for (const auto& display:displays)
        detail::appendTaskbarOcclusion(taskbar,display,displays,bounds,occlusions);
    return visibleFraction-detail::unionFraction(occlusions,bounds)<=maxVisibleFraction+error;
}

template<class InScope>
std::vector<std::set<ObjectId>> deletionUnits(const ObjectGraph& graph,const edit_mode::EditGroups& groups,
    const edit_mode::EditGroupIndex& groupIndex,const std::set<ObjectId>& changedIds,InScope inScope) {
    const auto familyRoot=[&](ObjectId id) {
        for (auto parent=graph.parent(id);parent && inScope(*parent);parent=graph.parent(id)) id=*parent;
        return id;
    };
    std::set<ObjectId> processed;
    std::vector<std::set<ObjectId>> result;
    for (const auto id:changedIds) {
        if (!inScope(id) || processed.contains(familyRoot(id))) continue;
        std::set<ObjectId> roots;
        std::set<edit_mode::GroupMember> expandedGroups;
        std::vector<ObjectId> pending;
        const auto addRoot=[&](ObjectId member) {
            if (const auto root=familyRoot(member);roots.insert(root).second) pending.push_back(root);
        };
        addRoot(id);
        for (std::size_t i=0;i<pending.size();++i) {
            const auto member=pending[i];
            for (const auto child:graph.children(member)) if (inScope(child)) pending.push_back(child);
            const auto group=groupIndex.outer(member);
            if (!std::holds_alternative<edit_mode::EditGroupId>(group) || !expandedGroups.insert(group).second) continue;
            for (const auto leaf:groupIndex.leaves(groups,group)) if (inScope(leaf)) addRoot(leaf);
        }
        processed.insert(roots.begin(),roots.end());
        result.push_back(std::move(roots));
    }
    return result;
}
}
