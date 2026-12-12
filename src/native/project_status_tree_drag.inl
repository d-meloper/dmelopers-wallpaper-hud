// Included in ProjectStatusPanel's private section. The native edit handler
// owns reparenting, transform preservation, reference checks, persistence and Undo.
struct TreeDrag {
    FieldTarget source;
    POINT origin{};
    std::optional<ObjectId> parent;
    bool started{};
    bool dropAllowed{};
};
std::optional<TreeDrag> treeDrag_;
struct TreeDropTarget { bool allowed{};std::optional<ObjectId> parent; };

void cancelTreeDrag() {
    if (!treeDrag_) return;
    treeDrag_.reset();
    if (tree_ && IsWindow(tree_)) {
        TreeView_SelectDropTarget(tree_,nullptr);
        if (GetCapture()==tree_) ReleaseCapture();
    }
    SetCursor(LoadCursorW(nullptr,IDC_ARROW));
    setText(hint_,defaultHint);
}

void armTreeDrag(HTREEITEM item,POINT point) {
    cancelTreeDrag();
    if (!visible_ || !objectCommandsEnabled_ || packPlacementOnly_ || !editHandler_ ||
        updating_ || nameDraft_ || draft_ || document_.scene.empty()) return;
    const auto found=std::find_if(items_.begin(),items_.end(),[&](const auto& entry) { return entry.second==item; });
    if (found==items_.end()) return;
    treeDrag_=TreeDrag{{document_.scene,document_.generation,document_.epoch,found->first},point};
    SetCapture(tree_);
    if (GetCapture()!=tree_) cancelTreeDrag();
}

TreeDropTarget treeDropTarget(POINT point) const {
    if (!treeDrag_) return {};
    RECT client{};GetClientRect(tree_,&client);
    if (!PtInRect(&client,point)) return {};
    TVHITTESTINFO hit{};hit.pt=point;TreeView_HitTest(tree_,&hit);
    if (!hit.hItem || !(hit.flags&(TVHT_ONITEM|TVHT_ONITEMBUTTON|TVHT_ONITEMINDENT))) return {true,{}};
    const auto found=std::find_if(items_.begin(),items_.end(),[&](const auto& entry) { return entry.second==hit.hItem; });
    if (found==items_.end()) return {};
    const auto parent=found->first;
    auto ancestor=parent;
    for (std::size_t hops=0;hops<=rows_.size();++hops) {
        if (ancestor==treeDrag_->source.objectId) return {};
        const auto row=std::find_if(rows_.begin(),rows_.end(),[&](const Row& value) { return value.id==ancestor; });
        if (row==rows_.end()) return {};
        if (!row->parent) return {true,parent};
        ancestor=*row->parent;
    }
    return {};
}

void moveTreeDrag(POINT point) {
    if (!treeDrag_) return;
    if (!visible_ || !objectCommandsEnabled_ || packPlacementOnly_ ||
        document_.scene!=treeDrag_->source.sceneId || document_.epoch!=treeDrag_->source.epoch ||
        document_.generation!=treeDrag_->source.generation) { cancelTreeDrag();return; }
    if (!treeDrag_->started) {
        const auto dx=point.x-treeDrag_->origin.x,dy=point.y-treeDrag_->origin.y;
        if (dx>-GetSystemMetrics(SM_CXDRAG) && dx<GetSystemMetrics(SM_CXDRAG) &&
            dy>-GetSystemMetrics(SM_CYDRAG) && dy<GetSystemMetrics(SM_CYDRAG)) return;
        treeDrag_->started=true;
        setText(hint_,L"부모로 지정할 객체에 놓으세요 · Esc 취소");
    }
    const auto drop=treeDropTarget(point);
    treeDrag_->parent=drop.parent;
    treeDrag_->dropAllowed=drop.allowed;
    const auto target=treeDrag_->parent?items_.find(*treeDrag_->parent):items_.end();
    TreeView_SelectDropTarget(tree_,target==items_.end()?nullptr:target->second);
    SetCursor(LoadCursorW(nullptr,treeDrag_->dropAllowed?IDC_ARROW:IDC_NO));
    if (drop.allowed) setText(hint_,drop.parent?L"부모로 지정할 객체에 놓으세요 · Esc 취소":L"빈 공간에 놓으면 부모 연결 해제 · Esc 취소");
}

void dropTreeDrag(POINT point) {
    if (!treeDrag_) return;
    moveTreeDrag(point);
    if (!treeDrag_) return;
    const auto drag=*treeDrag_;
    cancelTreeDrag();
    if (!drag.started || !drag.dropAllowed || !visible_ || !objectCommandsEnabled_ || packPlacementOnly_ ||
        !editHandler_ || document_.scene!=drag.source.sceneId || document_.epoch!=drag.source.epoch ||
        document_.generation!=drag.source.generation || !items_.contains(drag.source.objectId) ||
        (drag.parent && !items_.contains(*drag.parent))) return;
    const ProjectEditRequest request{{drag.source.objectId},
        ProjectPatchProperty{Field::Parents,drag.parent?std::vector<ObjectId>{*drag.parent}:std::vector<ObjectId>{}},drag.source};
    const auto result=editHandler_(request,drag.source.sceneId,drag.source.generation);
    if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected) {
        setText(hint_,result.message.empty()?L"부모 연결을 변경하지 못했습니다.":result.message);return;
    }
    if (drag.parent) if (const auto parent=items_.find(*drag.parent);parent!=items_.end()) TreeView_Expand(tree_,parent->second,TVE_EXPAND);
    if (const auto source=items_.find(drag.source.objectId);source!=items_.end()) TreeView_EnsureVisible(tree_,source->second);
    setText(hint_,result.durable?L"부모 연결 변경 · 저장됨":L"부모 연결 변경 · 저장 결과는 상단 상태 확인");
}
