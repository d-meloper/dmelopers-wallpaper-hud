#pragma once

#include "indicator_bar_controller.hpp"
#include <map>
#include <set>
#include <span>

namespace hud {

struct IndicatorBarPresentationTargets {
    std::set<ObjectId> bars;
    IndicatorBarSampleRequest sample;
};

inline bool indicatorBarConfigured(const IndicatorBarComponent& bar,
    const std::map<ObjectId,std::size_t>& indices) {
    if (bar.cells.empty()) return false;
    for (const auto& cell:bar.cells) {
        if (!cell.cellId || !cell.filledImageId ||
            !indices.contains(cell.cellId) || !indices.contains(cell.filledImageId) ||
            (cell.emptyImageId && !indices.contains(cell.emptyImageId))) return false;
    }
    return true;
}

inline IndicatorBarPresentationTargets indicatorBarPresentationTargets(
    std::span<const SceneObject> objects,std::span<const std::size_t> barIndices,
    const std::map<ObjectId,std::size_t>& indices,const std::set<ObjectId>& presentedImages) {
    IndicatorBarPresentationTargets targets;
    for (const auto index:barIndices) if (index<objects.size() && objects[index].custom.indicatorBar) {
        const auto& object=objects[index];
        const auto& bar=*object.custom.indicatorBar;
        if (!indicatorBarConfigured(bar,indices)) continue;
        const auto visible=std::any_of(bar.cells.begin(),bar.cells.end(),[&](const auto& cell) {
            return presentedImages.contains(cell.filledImageId);
        });
        if (!visible) continue;
        targets.bars.insert(object.id);
        if (bar.source==IndicatorBarSource::Manual) continue;
        targets.sample.include(bar.source,bar.drive);
    }
    return targets;
}

// Runtime display state belongs to the scene owner; it never changes the
// stored bar or its Undo history. A hidden bar has no active transition.
inline double presentedIndicatorBarFraction(std::map<ObjectId,IndicatorBarDisplay>& displays,
    ObjectId id,double fraction,bool presented,IndicatorBarDisplay::Clock::time_point now,
    TransitionProfile style={}) {
    if (!presented) {
        displays.erase(id);
        return 0;
    }
    if (fraction<0) {
        if (const auto prior=displays.find(id);prior!=displays.end()) prior->second.snap(0);
        return 0;
    }
    const auto [entry,created]=displays.try_emplace(id);
    if (created || !style.animated()) {
        entry->second.snap(fraction);
        return fraction;
    }
    return entry->second.moveTo(fraction,style,now);
}

} // namespace hud
