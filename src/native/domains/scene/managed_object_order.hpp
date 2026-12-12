#pragma once
#include "native/domains/persistence/probe_state.hpp"
#include "core/object_sorting.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <span>

namespace hud {
namespace managed_order_detail {
inline constexpr std::int64_t gap=1024;
using Indices=std::vector<std::size_t>;
using Labels=std::vector<std::int64_t>;
using Layers=std::map<SortingLayer,Indices>;

inline Layers layers(const ProbeState& state) {
    if (state.objects.size()>stateLimits::objects) throw E_INVALIDARG;
    Layers result;std::set<ObjectId> ids;
    for (std::size_t index=0;index<state.objects.size();++index) {
        const auto& object=state.objects[index];
        if (!validSortingLayer(object.transform.sortingLayer) || !ids.insert(object.id).second) throw E_INVALIDARG;
        result[object.transform.sortingLayer].push_back(index);
    }
    for (auto& [_,order]:result) std::stable_sort(order.begin(),order.end(),[&](auto a,auto b) {
        return state.objects[a].transform.loadOrder<state.objects[b].transform.loadOrder;
    });
    return result;
}
inline Labels labels(const ProbeState& state) {
    Labels result;result.reserve(state.objects.size());
    for (const auto& object:state.objects) result.push_back(object.transform.loadOrder);
    return result;
}
inline bool duplicates(const Indices& order,const Labels& values) {
    for (std::size_t index=1;index<order.size();++index)
        if (values[order[index-1]]==values[order[index]]) return true;
    return false;
}
inline void compact(const Indices& order,Labels& values) {
    // The admitted object count is bounded by 4096; the centered interval is
    // tiny relative to int64 and leaves room for subsequent edge allocations.
    auto next=-static_cast<std::int64_t>(order.size()/2)*gap;
    for (const auto index:order) {values[index]=next;next+=gap;}
}
inline std::uint64_t distance(std::int64_t low,std::int64_t high) {
    return static_cast<std::uint64_t>(high)-static_cast<std::uint64_t>(low);
}
inline std::int64_t offset(std::int64_t value,std::uint64_t amount) {
    return std::bit_cast<std::int64_t>(static_cast<std::uint64_t>(value)+amount);
}
// Insert only the moved block's labels into the unoccupied interval between
// its global-SL neighbours. Other Position/band domains still reserve labels.
inline bool tryInsertLabels(const Indices& remaining,std::size_t insertion,const Indices& moved,Labels& values) {
    if (moved.empty()) return true;
    const auto count=static_cast<std::uint64_t>(moved.size());
    const bool lower=insertion>0,upper=insertion<remaining.size();
    const auto low=lower?values[remaining[insertion-1]]:(std::numeric_limits<std::int64_t>::min)();
    const auto high=upper?values[remaining[insertion]]:(std::numeric_limits<std::int64_t>::max)();
    std::uint64_t step=gap;
    if (lower && upper) step=std::min(step,distance(low,high)/(count+1));
    else if (lower) step=std::min(step,distance(low,high)/count);
    else if (upper) step=std::min(step,distance(low,high)/count);
    if (!step) return false;
    const auto first=lower?offset(low,step):upper?
        offset(high,std::uint64_t{0}-step*count):0;
    for (std::size_t index=0;index<moved.size();++index)
        values[moved[index]]=offset(first,step*static_cast<std::uint64_t>(index));
    return true;
}
inline void insertLabels(const Indices& remaining,std::size_t insertion,const Indices& moved,Labels& values) {
    if (tryInsertLabels(remaining,insertion,moved,values)) return;
    auto combined=remaining;
    combined.insert(combined.begin()+static_cast<std::ptrdiff_t>(insertion),moved.begin(),moved.end());
    compact(combined,values);
}
inline std::set<ObjectId> apply(ProbeState& state,const Labels& values) {
    // Allocate the complete change set before assigning any saved values.
    std::set<ObjectId> changed;
    for (std::size_t index=0;index<values.size();++index)
        if (state.objects[index].transform.loadOrder!=values[index]) changed.insert(state.objects[index].id);
    for (std::size_t index=0;index<values.size();++index) state.objects[index].transform.loadOrder=values[index];
    return changed;
}
}

inline bool uniqueManagedOrders(const ProbeState& state) {
    std::set<std::pair<SortingLayer,std::int64_t>> seen;
    for (const auto& object:state.objects)
        if (!validSortingLayer(object.transform.sortingLayer) ||
            !seen.emplace(object.transform.sortingLayer,object.transform.loadOrder).second) return false;
    return true;
}

// A legacy collision is interpreted once in the existing stable SL/OIL/source
// order. Reading callers operate on a projection; immutable source/hash bytes
// must be validated before invoking this helper.
inline std::set<ObjectId> normalizeManagedOrders(ProbeState& state) {
    auto values=managed_order_detail::labels(state);
    for (const auto& [_,order]:managed_order_detail::layers(state))
        if (managed_order_detail::duplicates(order,values)) managed_order_detail::compact(order,values);
    return managed_order_detail::apply(state,values);
}

// Creation, clone/import and SL changes append incoming objects at the front
// of their destination SL. Existing objects retain their keys unless legacy
// collisions or exhausted integer space require compacting that one SL.
inline std::set<ObjectId> finalizeManagedOrders(const ProbeState& before,ProbeState& candidate) {
    std::map<ObjectId,SortingLayer> previous;
    for (const auto& object:before.objects)
        if (!previous.emplace(object.id,object.transform.sortingLayer).second) throw E_INVALIDARG;
    auto values=managed_order_detail::labels(candidate);
    for (const auto& [layer,order]:managed_order_detail::layers(candidate)) {
        managed_order_detail::Indices existing,incoming;
        for (const auto index:order) {
            const auto found=previous.find(candidate.objects[index].id);
            (found==previous.end() || found->second!=layer?incoming:existing).push_back(index);
        }
        if (managed_order_detail::duplicates(existing,values)) managed_order_detail::compact(existing,values);
        bool alreadyPlaced=!managed_order_detail::duplicates(order,values);
        if (alreadyPlaced && !existing.empty() && !incoming.empty())
            alreadyPlaced=values[incoming.front()]>values[existing.back()];
        if (!alreadyPlaced) managed_order_detail::insertLabels(existing,existing.size(),incoming,values);
    }
    return managed_order_detail::apply(candidate,values);
}
}
