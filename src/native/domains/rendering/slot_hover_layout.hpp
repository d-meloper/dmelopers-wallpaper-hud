#pragma once
#include "native/domains/animation/animation_system.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include "native/domains/scene/slot_group_scene.hpp"
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <vector>

namespace hud {
// Resolves group geometry only. The common mouse-emphasis owner supplies all
// settings, numeric tracks and the frame clock through Access.
class SlotHoverLayout {
public:
    using Clock=ScalarTransition::Clock;
    void reset() { cells_.clear();rows_.clear();grids_.clear();group_.reset();focused_.reset();dirty_=true; }
    void invalidate() {
        dirty_=true;
        for (auto& [_,grid]:grids_) grid.correction.fill(std::nullopt);
    }
    bool hasFocus() const { return focused_.has_value(); }
    template<class Access> void discardSettledGrids(Access access) {
        std::erase_if(grids_,[&](const auto& entry) {
            return group_!=entry.first && std::ranges::none_of(entry.second.members,[&](const auto& member) {
                return access.hoverRunning(member.index);
            });
        });
    }
    // Per-slot durations may differ. Recenter their sampled affine transforms
    // without owning a second set of numeric channels. Uniform legacy Sponge
    // transitions need no correction and retain their exact original samples.
    template<class Sample,class Getter> Sample centeredSample(std::size_t index,std::size_t parent,
        std::size_t mode,Sample value,Getter get) const {
        if (const auto found=grids_.find(parent);found!=grids_.end() && gridMember(found->second,index)) {
            const auto& grid=found->second;
            auto& cached=grid.correction[mode];
            if (!cached) {
                const auto center=gridCenter(grid,get);
                const auto x=grid.center.x-center.x,y=grid.center.y-center.y;
                cached=Point{grid.axis.x*x-grid.axis.y*y,grid.axis.y*x+grid.axis.x*y};
            }
            value.x+=cached->x;value.y+=cached->y;
            return value;
        }
        for (const auto& row:rows_) {
            if (!row.recenter || std::none_of(row.members.begin(),row.members.end(),
                [&](const auto& member) { return member.index==index; })) continue;
            const auto edge=[&](const Member& member,bool right) {
                const auto sample=get(member.index);
                const auto x=sample.scale*member.center.x+sample.x;
                const auto y=sample.scale*member.center.y+sample.y;
                return x*row.axis.x+y*row.axis.y+(right?1:-1)*member.halfWidth*sample.scale;
            };
            const auto current=(edge(row.members.front(),false)+edge(row.members.back(),true))/2;
            const auto correction=row.center-current;
            value.x+=correction*row.axis.x;value.y+=correction*row.axis.y;break;
        }
        return value;
    }

    // A derived center correction can move members whose own tracks have
    // already finished. They share the same render/input invalidation boundary.
    template<class Access> void invalidateSampleDependents(std::size_t index,std::size_t parent,Access access) const {
        if (const auto found=grids_.find(parent);found!=grids_.end() && gridMember(found->second,index)) {
            const auto& grid=found->second;
            if (std::ranges::any_of(grid.correction,[](const auto& correction) { return correction.has_value(); }))
                invalidateGrid(grid,access);
            return;
        }
        for (const auto& row:rows_) {
            if (!row.recenter || std::none_of(row.members.begin(),row.members.end(),
                [&](const auto& member) { return member.index==index; })) continue;
            for (const auto& member:row.members) access.changed(member.index);
            break;
        }
    }

    template<class Access> bool synchronize(std::span<const SceneObject> objects,const ObjectGraph& graph,
        SceneCache& cache,const SceneHierarchy& hierarchy,const TransformMap& world,
        std::optional<ObjectId> hovered,bool enabled,Clock::time_point now,Access access) {
        std::optional<std::size_t> focused,groupIndex;
        if (enabled && hovered) {
            const auto found=hierarchy.indices.find(*hovered);
            if (found!=hierarchy.indices.end()) {
                const auto index=found->second,parent=hierarchy.parents[index];
                const auto* group=hoverLayoutGroupForCell(objects,index,parent);
                if (group && access.inputEnabled(index) &&
                    graphInputAllowed(objects,graph,hierarchy.indices,*hovered,PointerTarget::Hover)) {
                    focused=index;groupIndex=parent;
                }
            }
        }
        if (!groupIndex) {
            bool immediate=!enabled;
            if (group_ && *group_<objects.size()) {
                const auto* group=objects[*group_].slotGroup();
                immediate=immediate || !group || !objectGroupHoverLayoutEnabled(*group) ||
                    !objects[*group_].componentEnabled(ComponentType::ObjectGroup);
            }
            const bool changed=restore(now,immediate,access);
            dirty_=false;return changed;
        }
        const auto& group=*objects[*groupIndex].slotGroup();
        const auto& settings=*group.effectiveHoverLayout();
        const bool grid=group.usesGridHoverLayout();
        if (group_==groupIndex && focused_==focused && !dirty_ &&
            layoutRevision_==cache.layoutRevision() && activityRevision_==cache.activityRevision() &&
            configurationRevision_==access.hoverRevision() && settings_==settings) return false;
        bool changed=group_!=groupIndex && restore(now,false,access);
        const auto& baseGroup=world.at(objects[*groupIndex].id);
        if (!(baseGroup.scale>0)) return restore(now,true,access) || changed;
        cells_.clear();
        const auto focusedCell=std::find_if(group.cells.begin(),group.cells.end(),[&](const auto& cell) {
            return cell.second==objects[*focused].id;
        })->first;
        const auto radius=settings.radius;
        for (const auto& [cell,id]:group.cells) {
            const auto found=hierarchy.indices.find(id);
            if (found==hierarchy.indices.end() || hierarchy.parents[found->second]!=*groupIndex || !world.contains(id)) continue;
            const auto index=found->second;const auto& base=world.at(id);
            const auto local=relativeTransform(base,baseGroup);
            const auto dx=double(cell.x)-focusedCell.x,dy=double(cell.y)-focusedCell.y;
            const auto distance=grid?std::hypot(dx,dy):std::abs(dx);
            double weight=0;
            if (distance<=radius && cache.active(index) && access.hoverScaleEnabled(index) &&
                (grid || (objects[index].slot() && objects[index].componentEnabled(ComponentType::Slot))))
                weight=(1+std::cos(std::numbers::pi*distance/(double(radius)+1)))/2;
            const auto scale=access.hoverScale(index,weight);
            const auto previous=access.hoverSample(index,true);
            const bool entering=scale==previous.scale?access.hoverEntering(index):scale>previous.scale;
            const auto width=base.width*base.scale/baseGroup.scale,height=base.height*base.scale/baseGroup.scale;
            auto footprint=Point{width,height};
            if (grid) {
                const auto angle=std::remainder(local.rotation,360.0)*std::numbers::pi/180;
                const auto cosine=std::abs(std::cos(angle)),sine=std::abs(std::sin(angle));
                footprint={cosine*width+sine*height,sine*width+cosine*height};
            }
            cells_.push_back({index,cell,{local.x,local.y},footprint,weight,scale,0,{},
                access.hoverProfile(index,entering),access.hoverProfile(index,false),entering});
        }
        if (std::ranges::none_of(cells_,[&](const auto& cell) { return cell.index==*focused; }))
            return restore(now,true,access) || changed;
        if (grid) {
            if (!gridTargets(group,settings,objects,world,baseGroup,*groupIndex,access))
                return restore(now,true,access) || changed;
        }
        else rowTargets(group,objects,world,baseGroup,*groupIndex,access);
        if (std::ranges::any_of(cells_,[](const auto& cell) {
            return !std::isfinite(cell.scale) || !std::isfinite(cell.targetOffset.x) || !std::isfinite(cell.targetOffset.y);
        })) return restore(now,true,access) || changed;
        bool retarget=false;
        for (const auto& cell:cells_) {
            const auto goal=access.hoverSample(cell.index,true);
            retarget=retarget || goal.scale!=cell.scale || goal.x!=cell.targetOffset.x || goal.y!=cell.targetOffset.y ||
                !access.hoverProfileMatches(cell.index,cell.profile);
        }
        if (retarget) {
            const auto [velocityScale,reconnect]=continuity(now,false,access);
            for (const auto& cell:cells_)
                changed=move(cell,cell.scale,cell.targetOffset,cell.profile,now,access,velocityScale,reconnect) || changed;
        }
        group_=groupIndex;focused_=focused;settings_=settings;
        layoutRevision_=cache.layoutRevision();activityRevision_=cache.activityRevision();
        configurationRevision_=access.hoverRevision();dirty_=false;
        return changed;
    }
private:
    struct Member { std::size_t index{};Point center;double halfWidth{},halfHeight{}; };
    struct Row { std::size_t group{};std::vector<Member> members;Point axis;double center{};bool recenter{}; };
    struct Grid {
        std::vector<Member> members;
        Point center,axis;
        mutable std::array<std::optional<Point>,3> correction;
    };
    struct Cell {
        std::size_t index{};SlotGridCell cell;
        Point base,size;
        double weight{},scale{1},targetX{};
        Point targetOffset;
        TransitionProfile profile,exit;
        bool entering{};
    };
    struct AxisTrack { double center{},halfSize{},highlightedHalfSize{},weight{},offset{}; };

    static bool gridMember(const Grid& grid,std::size_t index) {
        return std::ranges::binary_search(grid.members,index,{},&Member::index);
    }
    template<class Access> static void invalidateGrid(const Grid& grid,Access access) {
        grid.correction.fill(std::nullopt);
        for (const auto& member:grid.members) access.changed(member.index);
    }
    template<class Getter> static Point gridCenter(const Grid& grid,Getter get) {
        const auto infinity=std::numeric_limits<double>::infinity();
        Point first{infinity,infinity},last{-infinity,-infinity};
        for (const auto& member:grid.members) {
            const auto sample=get(member.index);
            const auto x=member.center.x*sample.scale+sample.x,y=member.center.y*sample.scale+sample.y;
            const Point position{x*grid.axis.x+y*grid.axis.y,y*grid.axis.x-x*grid.axis.y};
            first.x=std::min(first.x,position.x-member.halfWidth*sample.scale);
            first.y=std::min(first.y,position.y-member.halfHeight*sample.scale);
            last.x=std::max(last.x,position.x+member.halfWidth*sample.scale);
            last.y=std::max(last.y,position.y+member.halfHeight*sample.scale);
        }
        return {first.x/2+last.x/2,first.y/2+last.y/2};
    }
    static void includeTrackCell(AxisTrack& track,double center,double size,const Cell& cell) {
        track.center=center;
        track.halfSize=std::max(track.halfSize,size/2);
        track.highlightedHalfSize=std::max(track.highlightedHalfSize,size*cell.scale/2);
        track.weight=std::max(track.weight,cell.weight);
    }
    static void positionTracks(std::vector<AxisTrack>& tracks,bool reverse,double extraSpacing) {
        if (reverse) std::reverse(tracks.begin(),tracks.end());
        for (std::size_t i=1;i<tracks.size();++i) {
            const auto& previous=tracks[i-1];auto& current=tracks[i];
            const auto baseGap=current.center-previous.center-previous.halfSize-current.halfSize;
            const auto gap=std::lerp(baseGap,extraSpacing,std::max(previous.weight,current.weight));
            current.offset=previous.offset+(previous.highlightedHalfSize-previous.halfSize)+
                (current.highlightedHalfSize-current.halfSize)+(gap-baseGap);
        }
        if (reverse) std::reverse(tracks.begin(),tracks.end());
    }
    template<class Access> bool gridTargets(const ObjectGroupComponent& group,const SlotHoverLayoutSettings& settings,
        std::span<const SceneObject> objects,const TransformMap& world,const Object& baseGroup,std::size_t groupIndex,Access access) {
        std::vector<AxisTrack> columns(group.countX),rows(group.countY);
        for (const auto& cell:cells_) {
            includeTrackCell(columns[cell.cell.x],cell.base.x,cell.size.x,cell);
            includeTrackCell(rows[cell.cell.y],cell.base.y,cell.size.y,cell);
        }
        positionTracks(columns,group.cellWidth+group.spaceX<0,settings.extraSpacing);
        positionTracks(rows,group.cellHeight+group.spaceY<0,settings.extraSpacing);
        Grid grid;
        grid.axis=rotateScenePoint({1,0},baseGroup.rotation);
        grid.members.reserve(cells_.size());
        for (auto& cell:cells_) {
            const auto& base=world.at(objects[cell.index].id);
            const auto displacement=rotateScenePoint({columns[cell.cell.x].offset*baseGroup.scale,
                rows[cell.cell.y].offset*baseGroup.scale},baseGroup.rotation);
            cell.targetOffset={(1-cell.scale)*base.x+displacement.x,(1-cell.scale)*base.y+displacement.y};
            grid.members.push_back({cell.index,{base.x,base.y},cell.size.x*baseGroup.scale/2,cell.size.y*baseGroup.scale/2});
        }
        struct RestingSample { double scale{1},x{},y{}; };
        grid.center=gridCenter(grid,[](std::size_t) { return RestingSample{}; });
        if (!std::isfinite(grid.center.x) || !std::isfinite(grid.center.y)) return false;
        std::ranges::sort(grid.members,{},&Member::index);
        for (const auto& member:grid.members) access.changed(member.index);
        grids_.insert_or_assign(groupIndex,std::move(grid));
        return true;
    }

    template<class Access> void rowTargets(const ObjectGroupComponent& group,std::span<const SceneObject> objects,
        const TransformMap& world,const Object& baseGroup,std::size_t groupIndex,Access access) {
        std::sort(cells_.begin(),cells_.end(),[](const auto& a,const auto& b) { return a.cell<b.cell; });
        const auto spacing=[&](const Cell& a,const Cell& b) {
            return b.base.x-a.base.x+(a.size.x*(a.scale-1)+b.size.x*(b.scale-1))/2+
                group.hoverLayout->extraSpacing*std::max(a.weight,b.weight);
        };
        auto& first=cells_.front();const auto& last=cells_.back();
        first.targetX=first.base.x;
        for (std::size_t i=1;i<cells_.size();++i)
            cells_[i].targetX=cells_[i-1].targetX+spacing(cells_[i-1],cells_[i]);
        const auto baseCentre=(first.base.x-first.size.x/2+last.base.x+last.size.x/2)/2;
        const auto targetCentre=(first.targetX-first.size.x*first.scale/2+last.targetX+last.size.x*last.scale/2)/2;
        for (auto& cell:cells_) cell.targetX+=baseCentre-targetCentre;
        for (auto& cell:cells_) {
            const auto& base=world.at(objects[cell.index].id);
            const auto bottom=rotateScenePoint({0,-base.height*base.scale/2},baseGroup.rotation);
            const auto displacement=rotateScenePoint({(cell.targetX-cell.base.x)*baseGroup.scale,0},baseGroup.rotation);
            cell.targetOffset={(1-cell.scale)*(base.x+bottom.x)+displacement.x,
                (1-cell.scale)*(base.y+bottom.y)+displacement.y};
        }
        auto row=std::find_if(rows_.begin(),rows_.end(),[&](const auto& value) { return value.group==groupIndex; });
        if (row==rows_.end()) { rows_.push_back({groupIndex});row=std::prev(rows_.end()); }
        row->members.clear();row->axis=rotateScenePoint({1,0},baseGroup.rotation);
        for (const auto& cell:cells_) {
            const auto& base=world.at(objects[cell.index].id);
            row->members.push_back({cell.index,{base.x,base.y},base.width*base.scale/2});
            row->recenter=row->recenter || cell.profile!=cells_.front().profile || cell.exit!=cells_.front().exit;
        }
        const auto edge=[&](const Member& member,bool right) {
            return member.center.x*row->axis.x+member.center.y*row->axis.y+(right?1:-1)*member.halfWidth;
        };
        row->center=(edge(row->members.front(),false)+edge(row->members.back(),true))/2;
        // A component disabled during hover clears its contribution immediately.
        // Other members may still be interpolating, so restore the same center
        // invariant without restarting or duplicating their common tracks.
        const auto sampledEdge=[&](const Member& member,bool right) {
            const auto sample=access.hoverSample(member.index,false);
            return (sample.scale*member.center.x+sample.x)*row->axis.x+
                (sample.scale*member.center.y+sample.y)*row->axis.y+(right?1:-1)*member.halfWidth*sample.scale;
        };
        row->recenter=row->recenter || std::abs((sampledEdge(row->members.front(),false)+
            sampledEdge(row->members.back(),true))/2-row->center)>1e-9;
    }
    template<class Access> std::pair<double,bool> continuity(Clock::time_point now,bool resetting,Access access) {
        double limit=1;bool reconnect=false;
        for (const auto& cell:cells_) {
            limit=std::min(limit,access.hoverContinuity(cell.index,resetting?1:cell.scale,
                resetting?Point{}:cell.targetOffset,resetting?cell.exit:cell.profile,now));
            reconnect=reconnect || access.hoverRunning(cell.index);
        }
        return {limit,reconnect};
    }
    template<class Access> bool move(const Cell& cell,double scale,Point offset,TransitionProfile profile,
        Clock::time_point now,Access access,double velocityScale=1,bool reconnect=false) {
        if (!access.live(cell.index)) return false;
        const auto changed=access.moveHover(cell.index,scale,offset,profile,now,velocityScale,reconnect,scale==1?false:cell.entering);
        if (changed) access.changed(cell.index);
        access.refresh(cell.index);return changed;
    }
    template<class Access> bool restore(Clock::time_point now,bool immediate,Access access) {
        if (!group_ && !immediate) return false;
        bool changed=false;
        const auto [velocityScale,reconnect]=immediate?std::pair{1.0,false}:continuity(now,true,access);
        for (const auto& cell:cells_)
            changed=move(cell,1,{},immediate?TransitionProfile{}:cell.exit,now,access,velocityScale,reconnect) || changed;
        if (group_) if (const auto grid=grids_.find(*group_);grid!=grids_.end()) invalidateGrid(grid->second,access);
        group_.reset();focused_.reset();cells_.clear();return changed;
    }
    std::vector<Cell> cells_;
    std::vector<Row> rows_;
    std::map<std::size_t,Grid> grids_;
    std::optional<std::size_t> group_,focused_;
    SlotHoverLayoutSettings settings_;
    std::uint64_t layoutRevision_{},activityRevision_{},configurationRevision_{};
    bool dirty_{true};
};
}
