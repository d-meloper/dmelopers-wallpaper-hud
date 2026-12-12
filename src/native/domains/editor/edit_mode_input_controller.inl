// Included after Probe's declaration.
const SceneSnapshot* Probe::editGroupSnapshot() const {
    const auto* snapshot=editModePresentationSnapshot_?editModePresentationSnapshot_:sceneHistory_.acceptedSnapshot().get();
    return editMode_ && snapshot && snapshot->header().sceneId==workspaceSceneId_ &&
        snapshot->generation()==workspaceGeneration_ && !snapshot->editModeEdits().groups.empty()?snapshot:nullptr;
}

std::optional<edit_mode::EditGroupId> Probe::editGroupForObject(ObjectId id) const {
    const auto* snapshot=editGroupSnapshot();
    if (!snapshot) return {};
    const auto unit=snapshot->editGroupIndex().outer(editGroupDragAnchor(id));
    if (const auto* group=std::get_if<edit_mode::EditGroupId>(&unit)) return *group;
    return {};
}

ObjectId Probe::editGroupDragAnchor(ObjectId member) const {
    const auto* snapshot=editGroupSnapshot();
    if (!snapshot || snapshot->editGroupIndex().parent(member)) return member;
    const auto& index=snapshot->editGroupIndex();
    const auto& graph=sceneManager_.graph();
    const auto parent=graph.parent(member);
    if (!parent) return member;
    auto cell=member;
    const auto* parentObject=sceneManager_.find(*parent);
    if (parentObject && parentObject->slot() && parentObject->componentEnabled(ComponentType::Slot)) {
        const auto* item=sceneManager_.find(member);
        if (item && item->item() && item->componentEnabled(ComponentType::Item)) cell=*parent;
    }
    if (index.parent(cell)) return cell;
    const auto grid=graph.parent(cell);
    if (!grid || !index.parent(*grid)) return member;
    const auto& objects=sceneManager_.objects();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    const auto* owner=sceneManager_.find(*grid);
    if (owner && owner->componentEnabled(ComponentType::ObjectGroup) &&
        (publicObjectGroupOf(objects,graph,indices,cell)==grid || managedSlotGroup(objects,graph,indices,cell)==grid))
        return *grid;
    return member;
}

ObjectId Probe::editSelectionDragOwner(ObjectId member,PublicObjectGroupCellCache& cellCache) const {
    if (!editMode_) return member;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    return publicObjectGroupInputOwner(objects,graph,indices,member,&cellCache).value_or(member);
}

std::set<ObjectId> Probe::editGroupSelection(ObjectId id) const {
    const auto group=editGroupForObject(id);
    if (!group) return {id};
    const auto* snapshot=editGroupSnapshot();
    return snapshot->editGroupIndex().leaves(snapshot->editModeEdits().groups,*group);
}

std::set<ObjectId> Probe::expandEditGroupSelection(const std::set<ObjectId>& ids) const {
    const auto* snapshot=editGroupSnapshot();
    if (!snapshot) return ids;
    std::set<ObjectId> anchors;
    for (const auto id:ids) anchors.insert(editGroupDragAnchor(id));
    return edit_mode::outerEditSelection(snapshot->editModeEdits().groups,snapshot->editGroupIndex(),anchors);
}

template<class Visitor> void Probe::visitPublicGroupGaps(Visitor&& visit) const {
    if (!editMode_) return;
    const auto objects=sceneManager_.objects();
    sceneCache_.visitPreparedGroupInputGeometry([&](std::size_t index,const Geometry& bounds) {
        const auto& group=objects[index];
        if (!selectablePublicPrefabPointerGroup(group) || !sceneCache_.active(index) ||
            !presentation_.present(index) || !presentation_.inputEnabled(index) || presentation_.opacity(index)<=0 ||
            !objectAcceptsPointer(group.object,PointerTarget::LeftClick) || !editExposed(group.id)) return;
        const auto paint=sceneCache_.preparedPaintOrder(objects,index);
        if (!paint.pose) return;
        constexpr double gapPaddingDip=24;
        const auto* monitor=screen_.monitor(paint.pose->monitorId);
        const auto padding=gapPaddingDip*(monitor?monitor->dpi/96.0:screen_.factor());
        const auto factor=screen_.renderFactor();
        if (const auto expanded=rotatedPixelGeometry(
            bounds.window.left+bounds.left*factor-padding, bounds.window.top+bounds.top*factor-padding,
            bounds.window.left+bounds.right*factor+padding, bounds.window.top+bounds.bottom*factor+padding,
            screen_,bounds.rotation,bounds.pivotPixels))
            visit(group.id,*expanded,paint);
    });
}

std::optional<ObjectId> Probe::emptyPublicGroupGapAt(Point point) const {
    std::optional<ObjectId> target;
    unsigned priority{};
    EditorPaintOrder order;
    visitPublicGroupGaps([&](ObjectId id,const Geometry& bounds,const ScenePaintOrder& paint) {
        if (!containsGeometry(bounds,point,screen_)) return;
        const auto candidatePriority=presentationPriority(*paint.pose);
        const auto candidateOrder=editorPaintOrder(paint);
        if (!target || priority<candidatePriority ||
            (priority==candidatePriority && sortingLess(order,candidateOrder))) {
            target=id;
            priority=candidatePriority;
            order=candidateOrder;
        }
    });
    if (!target || hitSceneResizeHandle(point)) return {};
    std::set<ObjectId> ignored;
    const auto backdrop=liveDetailSceneRegistry().backdrop;
    // The active detail shell is the background for this affordance. Keep
    // normal backdrop input and every real covering surface on its own route.
    if (isDetailSceneBackdrop(backdrop)) ignored.insert(backdrop);
    const auto query=preparePointerQuery(ignored.empty()?nullptr:&ignored);
    InputSystem::PresentedHit surface;
    bool covered=false;
    if (hitEditInput(point,surface,&covered,&query) || covered || capturesPointer(point,&query)) return {};
    return target;
}

bool Probe::completePublicGroupGapClick(Point point) {
    const auto& gesture=leftPointerSelection_;
    const auto& click=gesture.publicGroupGap;
    if (!click) return false;
    if (!pointerGestureCurrent(gesture) || exceedsPointerDragThreshold(click->origin,point,gesture.dragThreshold))
        return true;
    if (emptyPublicGroupGapAt(point)==click->group)
        changeSelection({click->group},click->group,true,true,true,MultiSelectionIds::ExactExposed);
    return true;
}

std::optional<PublicObjectGroupClickSelection> Probe::preparePublicGroupClick(ObjectId surface,ObjectId admitted) const {
    const auto objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& indices=sceneCache_.hierarchy(objects,graph).indices;
    return publicObjectGroupClickSelection(objects,graph,indices,surface,admitted);
}

bool Probe::completePublicGroupClick(std::optional<ObjectId> clicked,std::optional<ObjectId> releasedSurface) {
    const auto& gesture=leftPointerSelection_;
    const auto& click=gesture.publicGroupClick;
    if (!click) return false;
    const auto target=click->target;
    if (clicked!=target || !pointerGestureCurrent(gesture) || releasedSurface!=click->surface ||
        preparePublicGroupClick(click->surface,target)!=click || (editMode_ && !editExposed(target))) return true;
    if (!gesture.modifier) {
        if (selectionManager_.ids().size()!=1 || !hasSelection() || selected().id!=target)
            changeSelection({target},target,true,true,true,MultiSelectionIds::ExactExposed);
        return true;
    }
    auto ids=selectionManager_.ids();
    ids.erase(click->group);
    const bool remove=ids.erase(target)>0;
    if (!remove) ids.insert(target);
    changeSelection(std::move(ids),remove?std::nullopt:std::optional(target),true,true,true,MultiSelectionIds::ExactExposed);
    return true;
}

bool Probe::completeEditGroupClick(std::optional<ObjectId> member,Point point,std::optional<ObjectId> surface) {
    const auto& gesture=leftPointerSelection_;
    const auto& click=gesture.editGroupClick;
    if (!click) return false;
    if (member && pointerGestureCurrent(gesture) && !exceedsPointerDragThreshold(click->point,point,gesture.dragThreshold) &&
        editExposed(*member) && editGroupForObject(*member)==click->group && editGroupForObject(click->anchor)==click->group) {
        if (const auto& bundle=click->bundle) {
            if (bundle->surface==surface && bundle->target==*member && editGroupDragAnchor(*member)==bundle->group &&
                preparePublicGroupClick(bundle->surface,*member)==bundle)
                changeSelection({*member},member,true,true,true,MultiSelectionIds::ExactExposed);
            return true;
        }
        if (click->pressedMember) {
            if (click->pressedMember==member)
                changeSelection({*member},member,true,true,true);
            return true;
        }
        auto ids=editGroupSelection(click->anchor);
        if (ids!=selectionManager_.ids() || !hasSelection() || selected().id!=click->anchor)
            changeSelection(std::move(ids),click->anchor,true,true,true);
    }
    return true;
}

void Probe::updateEditGroupSurfaces(const TransformMap& world,const SceneHierarchy& hierarchy,
    const std::array<std::vector<RenderItem>,sceneSurfaceCount>& painted) {
    editGroupSurfaces_.clear();
    const auto* snapshot=editGroupSnapshot();
    if (!snapshot) return;
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& groups=snapshot->editModeEdits().groups;
    const auto& index=snapshot->editGroupIndex();
    const auto& selectionBounds=sceneCache_.selectionBounds(objects,graph,screen_);
    const auto include=[](PixelRect& into,const PixelRect& next) {
        into={std::min(into.left,next.left),std::min(into.top,next.top),
            std::max(into.right,next.right),std::max(into.bottom,next.bottom)};
    };
    const auto higher=[](const EditGroupSurface& a,const EditGroupSurface& b) {
        return a.priority==b.priority?sortingLess(a.outline.order,b.outline.order):a.priority<b.priority;
    };
    std::map<std::pair<unsigned,ObjectId>,std::pair<PixelRect,EditorPaintOrder>> paintBounds;
    for (unsigned surface=0;surface<painted.size();++surface) for (const auto& item:painted[surface]) {
        if (item.opacity<=0) continue;
        const EditorPaintOrder order{item.sortingLayer,item.loadOrder,item.slotDepth};
        const auto [it,fresh]=paintBounds.try_emplace({surface,item.id},item.geometry.window,order);
        if (fresh) continue;
        include(it->second.first,item.geometry.window);
        if (sortingLess(it->second.second,order)) it->second.second=order;
    }
    for (const auto& id:index.bottomUp()) {
        std::optional<EditGroupSurface> groupSurface;
        const auto add=[&](EditGroupSurface next) {
            if (groupSurface) {
                include(next.outline.bounds,groupSurface->outline.bounds);
                if (higher(next,*groupSurface)) {
                    groupSurface->outline.bounds=next.outline.bounds;
                    return;
                }
            }
            groupSurface=std::move(next);
        };
        for (const auto& member:groups.at(id).members) {
            const auto* objectId=std::get_if<ObjectId>(&member);
            if (!objectId) {
                if (const auto child=editGroupSurfaces_.find(std::get<edit_mode::EditGroupId>(member));child!=editGroupSurfaces_.end())
                    add(child->second);
                continue;
            }
            const auto location=hierarchy.indices.find(*objectId);
            if (location==hierarchy.indices.end()) continue;
            const auto objectIndex=location->second;
            if (!world.at(*objectId).active || !presentation_.present(objectIndex) || presentation_.opacity(objectIndex)<=0) continue;
            const auto paint=scenePaintOrder(objects,hierarchy,world,objectIndex);
            const auto& pose=*paint.pose;
            const auto surface=sceneSurface(pose);
            auto bounds=selectionBounds[objectIndex];
            auto order=editorPaintOrder(paint);
            const auto addPaint=[&](ObjectId paintedId) {
                const auto found=paintBounds.find({surface,paintedId});
                if (found==paintBounds.end()) return;
                if (bounds) include(*bounds,found->second.first); else bounds=found->second.first;
                if (sortingLess(order,found->second.second)) order=found->second.second;
            };
            addPaint(*objectId);
            if (objects[objectIndex].slot() && objects[objectIndex].componentEnabled(ComponentType::Slot))
                if (const auto item=activeSlotItem(objects,graph,hierarchy.indices,*objectId)) addPaint(*item);
            if (const auto* grid=objects[objectIndex].slotGroup();grid && objects[objectIndex].componentEnabled(ComponentType::ObjectGroup))
                for (const auto& [_,cell]:grid->cells) {
                    addPaint(cell);
                    if (const auto item=activeSlotItem(objects,graph,hierarchy.indices,cell)) addPaint(*item);
                }
            if (bounds && bounds->width()>0 && bounds->height()>0)
                add({*objectId,{*bounds,surface,order},presentationPriority(pose)});
        }
        if (groupSurface) editGroupSurfaces_.emplace(id,std::move(*groupSurface));
    }
    for (const auto& [id,surface]:editGroupSurfaces_) if (!index.parent(id)) {
        desktopSurfaces_.addInputRegion(surface.outline.surface,surface.outline.bounds);
    }
}

std::optional<ObjectId> Probe::hitEditGroupGap(Point point,const InputSystem::PresentedHit* objectHit) const {
    if (editGroupSurfaces_.empty()) return {};
    const auto* snapshot=editGroupSnapshot();
    if (!snapshot) return {};
    const auto& index=snapshot->editGroupIndex();
    auto best=editGroupSurfaces_.end();
    for (auto entry=editGroupSurfaces_.begin();entry!=editGroupSurfaces_.end();++entry) {
        const auto& [id,value]=*entry;
        const auto& rect=value.outline.bounds;
        if (point.x<rect.left || point.x>=rect.right || point.y<rect.top || point.y>=rect.bottom || index.parent(id)) continue;
        if (best==editGroupSurfaces_.end() || best->second.priority<value.priority ||
            (best->second.priority==value.priority && sortingLess(best->second.outline.order,value.outline.order))) best=entry;
    }
    if (best==editGroupSurfaces_.end()) return {};
    const auto& [id,body]=*best;
    if (objectHit) {
        const auto& objects=sceneManager_.objects();
        const auto physical=objects[objectHit->physical].id;
        const auto paint=sceneCache_.preparedPaintOrder(objects,objectHit->physical);
        if (!paint.pose) return {};
        const auto priority=presentationPriority(*paint.pose);
        const auto order=editorPaintOrder(paint);
        // The rectangular body sits at the group's display order, with its
        // own visible members still available as individual input targets.
        if (priority>body.priority || (priority==body.priority && !sortingLess(order,body.outline.order)) ||
            editGroupForObject(physical)==id || (objectHit->target!=objectHit->physical &&
                editGroupForObject(objects[objectHit->target].id)==id)) return {};
    }
    return body.anchor;
}

bool Probe::hitMultiSelectionGap(Point point) const {
    if (!editingMode() || selectionManager_.marqueeActive() || !selectionUiVisible()) return false;
    const auto& bounds=editorRenderCache_.multiSelectionBounds();
    return bounds && point.x>=bounds->left && point.x<bounds->right &&
        point.y>=bounds->top && point.y<bounds->bottom;
}

std::optional<ObjectId> Probe::multiSelectionDragAnchor() const {
    if (!instanceMoveAllowed()) return {};
    PublicObjectGroupCellCache cellCache;
    const auto pick=[&](ObjectId member) -> std::optional<ObjectId> {
        const auto* pose=sceneCache_.preparedDisplayPose(member);
        if (!pose || !pose->active) return {};
        const auto anchor=editGroupDragAnchor(editSelectionDragOwner(member,cellCache));
        return canMoveObject(anchor)?std::optional(anchor):std::nullopt;
    };
    if (hasSelection()) if (const auto anchor=pick(selected().id)) return anchor;
    for (const auto id:selectionManager_.ids()) if (const auto anchor=pick(id)) return anchor;
    return {};
}

namespace {
PixelRect marqueeIntersection(PixelRect a,PixelRect b) {
    return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};
}

bool marqueeTouchesDisplay(const Screen& screen,PixelRect area,HRGN shape=nullptr) {
    const auto desktop=screen.desktopBounds();
    area=marqueeIntersection(area,desktop);
    if (area.width()<=0 || area.height()<=0) return false;
    const auto touches=[&](PixelRect viewport) {
        const auto overlap=marqueeIntersection(area,viewport);
        if (overlap.width()<=0 || overlap.height()<=0) return false;
        const RECT rect{overlap.left,overlap.top,overlap.right,overlap.bottom};
        return !shape || RectInRegion(shape,&rect);
    };
    if (screen.monitors.empty()) return touches(desktop);
    return std::ranges::any_of(screen.monitors,[&](const auto& monitor) { return touches(monitor.pixels); });
}

struct MarqueeSurface {
    enum class Kind { Object, GroupGap, Blocker };
    PixelRect bounds;
    EditorPaintOrder order;
    unsigned priority{};
    Kind kind{Kind::Object};
    std::optional<ObjectId> target,member;
    std::optional<std::size_t> rotatedGeometry;
};

std::optional<HRGN> marqueePolygonRegion(const Geometry& geometry,PixelRect bounds,double factor) {
    auto polygon=geometryPolygon(geometry,factor);
    polygon.clip(bounds.left,bounds.top,bounds.right,bounds.bottom);
    if (polygon.count<3) return HRGN{};
    std::array<POINT,8> points{};
    for (std::size_t i=0;i<polygon.count;++i)
        points[i]={std::lround(polygon.vertices[i].x),std::lround(polygon.vertices[i].y)};
    const auto mask=CreatePolygonRgn(points.data(),static_cast<int>(polygon.count),WINDING);
    if (!mask) return {};
    return mask;
}

std::optional<bool> marqueeShapeTouchesDisplay(const Screen& screen,PixelRect area,const Geometry* rotated) {
    if (!marqueeTouchesDisplay(screen,area)) return false;
    if (!rotated) return true;
    const auto mask=marqueePolygonRegion(*rotated,area,screen.renderFactor());
    if (!mask) return {};
    if (!*mask) return false;
    const bool intersects=marqueeTouchesDisplay(screen,area,*mask);
    DeleteObject(*mask);
    return intersects;
}

struct MarqueeVisibility { bool presented{},withinArea{}; };

struct MarqueeRegions {
    HRGN remaining{},blocker{};
    bool ready{};
    explicit MarqueeRegions(const Screen& screen,PixelRect desktop,std::span<const PixelRect> exclusions={}):
        remaining(CreateRectRgn(0,0,0,0)),blocker(CreateRectRgn(0,0,0,0)) {
        if (!remaining || !blocker) return;
        if (screen.monitors.empty()) {
            if (!SetRectRgn(remaining,desktop.left,desktop.top,desktop.right,desktop.bottom)) return;
        } else {
            // The virtual desktop bounding rectangle can include gaps between monitors.
            for (const auto& monitor:screen.monitors) {
                const auto r=marqueeIntersection(desktop,monitor.pixels);
                if (r.width()<=0 || r.height()<=0) continue;
                if (!SetRectRgn(blocker,r.left,r.top,r.right,r.bottom) ||
                    CombineRgn(remaining,remaining,blocker,RGN_OR)==ERROR) return;
            }
        }
        for (const auto& hole:exclusions)
            if (intersects(hole) && !subtract(hole,nullptr,1)) return;
        ready=true;
    }
    ~MarqueeRegions() { if (remaining) DeleteObject(remaining); if (blocker) DeleteObject(blocker); }

    bool intersects(PixelRect r) const {
        const RECT rect{r.left,r.top,r.right,r.bottom};
        return r.width()>0 && r.height()>0 && RectInRegion(remaining,&rect);
    }
    std::optional<MarqueeVisibility> visibility(PixelRect bounds,PixelRect area,const Geometry* rotated,double factor) const {
        if (!intersects(bounds)) return MarqueeVisibility{};
        if (!rotated) return MarqueeVisibility{true,intersects(area)};
        const auto mask=marqueePolygonRegion(*rotated,bounds,factor);
        if (!mask) return {};
        if (!*mask) return MarqueeVisibility{};
        const auto result=CombineRgn(*mask,remaining,*mask,RGN_AND);
        const RECT rect{area.left,area.top,area.right,area.bottom};
        const bool withinArea=area.width()>0 && area.height()>0 && RectInRegion(*mask,&rect);
        DeleteObject(*mask);
        if (result==ERROR) return {};
        return MarqueeVisibility{result!=NULLREGION,withinArea};
    }
    bool subtract(PixelRect r,const Geometry* rotated,double factor) {
        if (!rotated) return SetRectRgn(blocker,r.left,r.top,r.right,r.bottom) &&
            CombineRgn(remaining,remaining,blocker,RGN_DIFF)!=ERROR;
        const auto mask=marqueePolygonRegion(*rotated,r,factor);
        if (!mask) return false;
        if (!*mask) return true;
        const bool applied=CombineRgn(remaining,remaining,*mask,RGN_DIFF)!=ERROR;
        DeleteObject(*mask);
        return applied;
    }
};

template<class ReplacesHorizontalCrop>
bool marqueeBlockerHasOutput(const SceneObject& object,ReplacesHorizontalCrop&& replacesHorizontalCrop) {
    const auto& basic=object.basic;
    const auto& image=basic.image;
    return (image && object.componentEnabled(ComponentType::Image) && image->image && image->scale>0 &&
            (isMissingResourceImage(*image->image) || (image->cropTop+image->cropBottom<1 &&
                (image->cropLeft+image->cropRight<1 || replacesHorizontalCrop())))) ||
        (basic.text && object.componentEnabled(ComponentType::Text) && object.preparedText && textHasVisiblePaint(*basic.text)) ||
        (basic.rectangle && object.componentEnabled(ComponentType::Rectangle) && basic.rectangle->opacity>0);
}
}

std::optional<std::set<ObjectId>> Probe::marqueeSelection(PixelRect area,const TransformMap& world) {
    const auto& objects=sceneManager_.objects();
    const auto& graph=sceneManager_.graph();
    const auto& hierarchy=sceneCache_.hierarchy(objects,graph);
    const auto& desktop=screen_.desktopBounds();
    const auto exclusions=editorAppbarExclusions();
    const auto renderFactor=screen_.renderFactor();
    std::optional<MarqueeRegions> availableDisplay;
    const auto touchesDisplay=[&](PixelRect area,const Geometry* rotated)->std::optional<bool> {
        const bool reachesExclusion=std::ranges::any_of(exclusions,[&](PixelRect hole) {
            const auto overlap=marqueeIntersection(area,hole);
            return overlap.width()>0 && overlap.height()>0;
        });
        if (!reachesExclusion) return marqueeShapeTouchesDisplay(screen_,area,rotated);
        if (!availableDisplay) availableDisplay.emplace(screen_,desktop,exclusions);
        if (!availableDisplay->ready) return {};
        const auto visibility=availableDisplay->visibility(area,area,rotated,renderFactor);
        return visibility?std::optional(visibility->withinArea):std::nullopt;
    };
    const auto blockerHasOutput=[&](const SceneObject& object,ObjectId surface) {
        return marqueeBlockerHasOutput(object,[&] {
            const auto& bars=sceneCache_.indicatorBarIndices(objects,graph);
            return std::ranges::any_of(bars,[&](std::size_t index) {
                const auto& bar=*objects[index].custom.indicatorBar;
                return indicatorBarConfigured(bar,hierarchy.indices) &&
                    std::ranges::any_of(bar.cells,[&](const auto& cell) { return cell.filledImageId==surface; });
            });
        });
    };
    std::vector<MarqueeSurface> surfaces;
    std::vector<Geometry> rotatedSurfaces;
    const auto rememberRotation=[&](MarqueeSurface& surface,const Geometry& geometry) {
        if (std::remainder(geometry.rotation,360.0)==0) return;
        surface.rotatedGeometry=rotatedSurfaces.size();
        rotatedSurfaces.push_back(geometry);
    };
    const auto addBlocker=[&](const Geometry& geometry,ScenePaintOrder paint) {
        const auto bounds=marqueeIntersection(geometry.window,desktop);
        if (bounds.width()<=0 || bounds.height()<=0) return;
        MarqueeSurface surface{bounds,editorPaintOrder(paint),presentationPriority(*paint.pose),MarqueeSurface::Kind::Blocker};
        rememberRotation(surface,geometry);
        surfaces.push_back(std::move(surface));
    };
    const auto slots=sceneCache_.slotPresentation(objects,graph);
    const auto blocks=[this](const SceneObject& object) { return editMode_ && object.object.blockEditInput; };
    bool projectedItemBlockers=false;
    for (const auto index:sceneCache_.renderOrder(objects,graph,screen_)) {
        const auto& object=objects[index];
        if (!blocks(object) || !presentation_.present(index) || presentation_.opacity(index)<=0 ||
            !blockerHasOutput(object,object.id)) continue;
        const auto display=world.find(object.id);
        if (display==world.end() || !display->second.active) continue;
        if (activeItemSlot(objects,graph,hierarchy.indices,object.id)) {
            projectedItemBlockers=true;
            continue;
        }
        const auto pose=presentation_.inputTransform(index,display->second);
        const auto geometry=sceneCache_.inputGeometry(index,object,pose,screen_);
        if (geometry) addBlocker(*geometry,scenePaintOrder(objects,hierarchy,world,index));
    }
    const auto blocksThroughSlot=[&](ObjectId slot) {
        const auto item=activeSlotItem(objects,graph,hierarchy.indices,slot);
        return item && blocks(objects[hierarchy.indices.at(*item)]);
    };
    if (editMode_ && !projectedItemBlockers)
        projectedItemBlockers=std::ranges::any_of(slots->linkedSlots,[&](const auto& link) {
            return blocks(objects[hierarchy.indices.at(link.first)]) || blocksThroughSlot(link.second);
        }) ||
            std::ranges::any_of(slots->itemScales,[&](const auto& scale) { return blocksThroughSlot(scale.first); });
    const InputExclusionView ignored{nullptr,&presentation_,&hierarchy.indices};
    if (projectedItemBlockers) {
        // Item scale and aliases use the same projection as pointer input.
        InputSystem::visitPresentedTargets(objects,graph,sceneCache_,presentation_,screen_,&world,ignored,*slots,false,true,
            [&](InputSystem::PresentedHit hit,const Geometry& geometry) {
                const auto& body=objects[hit.bodySource];
                if (!InputSystem::editInputBlocked(hit,objects) || !blockerHasOutput(body,objects[hit.physical].id) ||
                    !activeItemSlot(objects,graph,hierarchy.indices,body.id)) return false;
                if (world.contains(objects[hit.physical].id))
                    addBlocker(geometry,scenePaintOrder(objects,hierarchy,world,hit.physical));
                return false;
            });
    }
    const bool hasBlockers=!surfaces.empty();
    const auto& original=selectionManager_.marqueeOriginal();
    std::set<ObjectId> picked;
    bool valid=true;
    const auto add=[&](MarqueeSurface surface,const Geometry* rotated=nullptr) {
        if (hasBlockers) surfaces.push_back(std::move(surface));
        else if (surface.target && valid) {
            const auto touches=touchesDisplay(marqueeIntersection(surface.bounds,area),rotated);
            if (!touches) valid=false;
            else if (*touches) picked.insert(*surface.target);
        }
    };
    const auto notBlocked=[&](ObjectId id) {
        const auto found=hierarchy.indices.find(id);
        return found!=hierarchy.indices.end() && !blocks(objects[found->second]);
    };
    PublicObjectGroupCellCache publicGroupCells;
    const auto publicGroupFor=[&](ObjectId id) {
        return publicObjectGroupSelectionOwner(objects,graph,hierarchy.indices,id,&publicGroupCells);
    };
    const auto rangeTarget=[&](ObjectId physical,ObjectId id) {
        return publicGroupFor(physical)==id?physical:id;
    };
    const auto addObject=[&](std::size_t index,const Geometry& geometry,std::optional<ObjectId> target,std::optional<ObjectId> member={}) {
        if (!target && !member) return;
        if (!hasBlockers) {
            const auto* rotated=std::remainder(geometry.rotation,360.0)!=0?&geometry:nullptr;
            add({geometry.window,{},0,MarqueeSurface::Kind::Object,target},rotated);
            return;
        }
        if (!world.contains(objects[index].id)) return;
        const auto paint=scenePaintOrder(objects,hierarchy,world,index);
        MarqueeSurface surface{geometry.window,editorPaintOrder(paint),presentationPriority(*paint.pose),
            MarqueeSurface::Kind::Object,target,member};
        rememberRotation(surface,geometry);
        add(std::move(surface));
    };

    if (editMode_) {
        InputSystem::visitPresentedTargets(objects,graph,sceneCache_,presentation_,screen_,&world,ignored,*slots,false,true,
            [&](InputSystem::PresentedHit hit,const Geometry& geometry) {
                const auto physical=editSelectionOwner(objects[hit.physical].id);
                const bool directManagedItem=selectsDirectSlotItem(objects[hit.physical]) && publicGroupFor(physical).has_value();
                const auto id=directManagedItem?physical:editSelectionOwner(objects[hit.target].id);
                if (InputSystem::editInputBlocked(hit,objects)) return false;
                const auto target=rangeTarget(physical,id);
                const bool selectable=notBlocked(id) && notBlocked(target) && editExposed(target) &&
                    InputSystem::hitAllowed(hit,objects,graph,hierarchy.indices,Hit::LeftClick);
                const auto member=hasBlockers && editExposed(physical)?std::optional(physical):std::nullopt;
                addObject(hit.physical,geometry,selectable?std::optional(target):std::nullopt,member);
                return false;
            });
        if (const auto* snapshot=editGroupSnapshot())
            for (const auto& [id,surface]:editGroupSurfaces_)
                if (!snapshot->editGroupIndex().parent(id))
                    add({surface.outline.bounds,surface.outline.order,surface.priority,MarqueeSurface::Kind::GroupGap,
                        surface.anchor});
    } else {
        const auto addDevelopmentObject=[&](std::size_t index,ObjectId id,const Geometry& geometry) {
            if (graphInputAllowed(objects,graph,hierarchy.indices,id,Hit::LeftClick)) {
                const auto target=rangeTarget(objects[index].id,id);
                addObject(index,geometry,target);
            }
        };
        const auto& geometry=sceneCache_.geometries(objects,graph,screen_);
        for (auto index:sceneCache_.visibleOrder(objects,graph,screen_)) {
            const auto owner=hierarchy.interactionOwners[index];
            if (!presentation_.present(index) || presentation_.opacity(index)<=0) continue;
            if (!slots->empty()) if (const auto slot=activeItemSlot(objects,graph,hierarchy.indices,objects[index].id);
                slot && (slots->sourceSlot(*slot) || slots->itemScale(*slot)!=1)) continue;
            addDevelopmentObject(index,objects[owner].id,*geometry[index]);
        }
        if (!slots->empty()) InputSystem::visitPresentedTargets(objects,graph,sceneCache_,presentation_,screen_,&world,ignored,*slots,false,true,
            [&](InputSystem::PresentedHit hit,const Geometry& projected) {
                const auto& body=objects[hit.bodySource];
                if (const auto slot=activeItemSlot(objects,graph,hierarchy.indices,body.id);
                    slot && (hit.physical!=hit.bodySource || slots->itemScale(*slot)!=1))
                    addDevelopmentObject(hit.physical,objects[hit.target].id,projected);
                return false;
            });
    }

    if (!valid) return {};
    std::set<ObjectId> visible;
    std::optional<std::set<ObjectId>> coveredPrevious;
    if (hasBlockers && !original.empty()) coveredPrevious.emplace();
    if (hasBlockers) {
        // Work front to back so only opted-in surfaces ahead of a candidate
        // remove area. One region also handles multiple overlapping blockers.
        std::stable_sort(surfaces.begin(),surfaces.end(),[](const auto& a,const auto& b) {
            if (a.priority!=b.priority) return a.priority>b.priority;
            if (sortingLess(b.order,a.order)) return true;
            if (sortingLess(a.order,b.order)) return false;
            return a.kind==MarqueeSurface::Kind::Blocker && b.kind!=MarqueeSurface::Kind::Blocker;
        });
        MarqueeRegions coverage(screen_,desktop,exclusions);
        if (!coverage.ready) return {};
        for (const auto& surface:surfaces) {
            const auto* rotated=surface.rotatedGeometry?&rotatedSurfaces[*surface.rotatedGeometry]:nullptr;
            if (surface.kind==MarqueeSurface::Kind::Blocker) {
                if (coverage.intersects(surface.bounds) && !coverage.subtract(surface.bounds,rotated,renderFactor)) return {};
                continue;
            }
            const auto visibility=coverage.visibility(surface.bounds,marqueeIntersection(surface.bounds,area),rotated,renderFactor);
            if (!visibility) return {};
            if (surface.kind==MarqueeSurface::Kind::Object) {
                auto bundle=editMode_ && coveredPrevious && surface.target?publicGroupFor(*surface.target):std::nullopt;
                if (bundle && !original.contains(*bundle)) bundle.reset();
                if (visibility->presented) {
                    if (surface.target) visible.insert(*surface.target);
                    if (surface.member) visible.insert(*surface.member);
                    if (bundle) visible.insert(*bundle);
                } else if (coveredPrevious) {
                    const bool priorTarget=surface.target && original.contains(*surface.target);
                    const bool priorMember=surface.member && original.contains(*surface.member);
                    if (priorTarget || priorMember || bundle) {
                        const auto onDisplay=touchesDisplay(marqueeIntersection(surface.bounds,desktop),rotated);
                        if (!onDisplay) return {};
                        if (*onDisplay) {
                            if (priorTarget) coveredPrevious->insert(*surface.target);
                            if (priorMember) coveredPrevious->insert(*surface.member);
                            if (bundle) coveredPrevious->insert(*bundle);
                        }
                    }
                }
            }
            if (surface.target && visibility->withinArea) picked.insert(*surface.target);
        }
    }
    auto ids=original;
    std::set<ObjectId> managedSelection;
    for (const auto id:picked) {
        const auto group=publicGroupFor(id);
        if (!group) ids.insert(id);
        else if (*group!=id) {
            ids.erase(*group);
            managedSelection.insert(id);
        }
    }
    for (auto entry=ids.begin();entry!=ids.end();) {
        const auto current=entry++;
        if (const auto group=publicGroupFor(*current);group) {
            if (*group==*current && (!editMode_ || !selectablePublicPrefabPointerGroup(objects[hierarchy.indices.at(*current)])))
                ids.erase(current);
            else managedSelection.insert(ids.extract(current));
        }
    }
    ids=editMode_?expandEditGroupSelection(ids):normalizeSlotSelection(objects,graph,ids);
    // A manual edit group's sibling can bring in a bundle root. Only an
    // original root retained for Ctrl-add belongs in the final selection.
    std::erase_if(ids,[&](ObjectId id) { return publicGroupFor(id)==id; });
    ids.merge(managedSelection);
    std::erase_if(ids,[&](ObjectId id) {
        if (!notBlocked(id) || (editMode_ && !editExposed(id))) return true;
        if (!hasBlockers || visible.contains(id)) return false;
        // Ctrl-add retains a previously selected object with no presented
        // surface. Only an actual surface fully masked by blockers is hidden.
        return !original.contains(id) || (coveredPrevious && coveredPrevious->contains(id));
    });
    return ids;
}
