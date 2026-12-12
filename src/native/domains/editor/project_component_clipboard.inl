// Included in ProjectStatusPanel's private section. Only the copied typed
// properties are retained; source object lookup never participates in paste.
struct ComponentPropertiesSnapshot {
    ComponentType type;
    ComponentValue value;
    std::string scene;
    std::uint64_t epoch{};
};
std::optional<ComponentPropertiesSnapshot> componentPropertiesClipboard_;

static std::optional<ComponentValue> snapshotComponentProperties(const SceneObject& object,ComponentType type) {
    const auto saved=saveObject(object);
    const auto capture=[](const auto& value) -> std::optional<ComponentValue> {
        if (!value) return {};
        return ComponentValue{*value};
    };
    switch (type) {
    case ComponentType::Image:return capture(saved.basic.image);
    case ComponentType::Text:return capture(saved.basic.text);
    case ComponentType::Rectangle:return capture(saved.basic.rectangle);
    case ComponentType::Outline:return capture(saved.basic.outline);
    case ComponentType::ClickAction:return capture(saved.basic.clickAction);
    case ComponentType::ChildSize:return capture(saved.basic.childSize);
    case ComponentType::EditExposure:return capture(saved.basic.editExposure);
    case ComponentType::HoverSend:return capture(saved.basic.hoverSend);
    case ComponentType::HoverReceive:return capture(saved.basic.hoverReceive);
    case ComponentType::Animation:return capture(saved.basic.animation);
    case ComponentType::InputGroup:return capture(saved.basic.inputGroup);
    case ComponentType::HoverFeedback:return capture(saved.basic.hoverFeedback);
    case ComponentType::AudioPlayback:return capture(saved.basic.audioPlayback);
    case ComponentType::ParticlePlayback:return capture(saved.basic.particlePlayback);
    case ComponentType::Slot:return capture(saved.custom.slot);
    case ComponentType::Item:return capture(saved.custom.item);
    case ComponentType::ObjectGroup:return capture(saved.custom.objectGroup);
    case ComponentType::SlotPresentation:return capture(saved.custom.slotPresentation);
    case ComponentType::IndicatorBar:return capture(saved.custom.indicatorBar);
    case ComponentType::Clock:return capture(saved.custom.clock);
    case ComponentType::ClockText:return capture(saved.custom.clockText);
    default:return {};
    }
}

void rememberComponentProperties(ComponentType type,ComponentValue value,const FieldTarget& source) {
    componentPropertiesClipboard_=ComponentPropertiesSnapshot{type,std::move(value),source.sceneId,source.epoch};
}

bool hasComponentProperties(ComponentType type) const {
    return componentPropertiesClipboard_ && componentPropertiesClipboard_->type==type;
}

std::optional<ProjectEditComponent> copiedComponentProperties(ComponentType type,double width,double height) const {
    if (!hasComponentProperties(type)) return {};
    auto value=componentPropertiesClipboard_->value;
    // Component dimensions are mirrors of the destination's common object box.
    if (auto* image=std::get_if<SavedImage>(&value)) { image->width=width;image->height=height; }
    if (auto* rectangle=std::get_if<RectangleComponent>(&value)) { rectangle->width=width;rectangle->height=height; }
    if (auto* text=std::get_if<TextComponent>(&value)) { text->width=width;text->height=height; }
    return ProjectEditComponent{type,ComponentOperation::Update,std::move(value)};
}

static bool componentPropertiesReferenceScene(const ComponentValue& value) {
    return std::visit([](const auto& component) {
        using T=std::decay_t<decltype(component)>;
        if constexpr (std::is_same_v<T,OutlineComponent>)
            return false;
        else if constexpr (std::is_same_v<T,LaunchAction>)
            return component.type==LaunchType::Object || component.type==LaunchType::DetailScene;
        else if constexpr (std::is_same_v<T,ChildSizeComponent>) return component.childId!=0;
        else if constexpr (std::is_same_v<T,HoverSendComponent>) return !component.targetIds.empty();
        else if constexpr (std::is_same_v<T,ObjectGroupComponent>) return component.templateId!=0 || !component.cells.empty();
        else if constexpr (std::is_same_v<T,SlotPresentationComponent>) return component.sourceGroupId.has_value();
        else if constexpr (std::is_same_v<T,ItemComponent>) return component.tooltip &&
            (component.tooltip->displayObjectId || component.tooltip->textObjectId);
        else if constexpr (std::is_same_v<T,IndicatorBarComponent>) return !component.cells.empty();
        else return false;
    },value);
}

ComponentClipboardActions makeComponentClipboardActions(ComponentType type) {
    const auto scene=document_.scene;const auto epoch=document_.epoch;const auto targets=document_.targets;
    const auto primary=document_.object?document_.object->id:0;
    const auto current=[this,scene,epoch,targets,primary,type] {
        return visible_ && objectCommandsEnabled_ && !packPlacementOnly_ && editHandler_ && !pendingSelection_ &&
            document_.object && document_.object->id==primary && document_.scene==scene && document_.epoch==epoch &&
            document_.targets==targets && !targets.empty() && document_.commonComponents.contains(type);
    };
    ComponentClipboardActions actions;
    if (targets.size()>1) {actions.copyLabel=L"기준 속성 복사";actions.pasteLabel=L"속성 일괄 붙여넣기";}
    actions.copy=[this,current,type]() -> std::wstring {
        if (!current()) return L"장면 또는 선택이 변경되었습니다. 상세 설정을 다시 여세요.";
        auto value=snapshotComponentProperties(*document_.object,type);
        if (!value) return L"복사할 컴포넌트가 없습니다.";
        rememberComponentProperties(type,std::move(*value),FieldTarget{document_.scene,document_.generation,document_.epoch,document_.object->id});
        setText(hint_,L"컴포넌트 속성 복사됨");return {};
    };
    actions.canPaste=[this,current,type,scene,epoch] {
        return current() && hasComponentProperties(type) &&
            ((componentPropertiesClipboard_->scene==scene && componentPropertiesClipboard_->epoch==epoch) ||
                !componentPropertiesReferenceScene(componentPropertiesClipboard_->value));
    };
    actions.paste=[this,current,type,scene,epoch,targets]() -> std::wstring {
        if (!current()) return L"장면 또는 선택이 변경되었습니다. 상세 설정을 다시 여세요.";
        auto edit=copiedComponentProperties(type,document_.object->object.width,document_.object->object.height);
        if (!edit) return L"같은 종류의 컴포넌트 속성을 먼저 복사하세요.";
        if ((componentPropertiesClipboard_->scene!=scene || componentPropertiesClipboard_->epoch!=epoch) &&
            componentPropertiesReferenceScene(edit->value)) return L"객체 연결이 포함된 속성은 같은 장면에서 붙여넣으세요.";
        std::optional<std::int32_t> minimumUpdate;
        if (const auto* bar=std::get_if<IndicatorBarComponent>(&edit->value);bar && bar->source!=IndicatorBarSource::Manual) {
            const auto minimum=bar->source==IndicatorBarSource::Cpu || bar->source==IndicatorBarSource::Gpu?1000:1;
            if (document_.minimumUpdateMs<minimum) {
                minimumUpdate=promptProjectUpdateMs(GetParent(tree_),L"자동 표시 막대의 갱신 간격을 지정하세요.",minimum);
                if (!minimumUpdate) return {};
                if (!current()) return L"장면 또는 선택이 변경되었습니다. 상세 설정을 다시 여세요.";
            }
        }
        const FieldTarget context{scene,document_.generation,epoch,0};
        const auto result=editHandler_(ProjectEditRequest{targets,
            ProjectBatchComponentEdit{BatchPasteComponentProperties{type,std::move(edit->value),minimumUpdate}},context},scene,context.generation);
        if (FAILED(result.code) || result.phase==ProjectEditPhase::Rejected)
            return result.message.empty()?L"컴포넌트 속성을 붙여넣지 못했습니다.":result.message;
        setText(hint_,result.durable?L"컴포넌트 속성 붙여넣음 · 저장됨":L"컴포넌트 속성 붙여넣음 · 저장 결과는 상단 상태 확인");
        return {};
    };
    return actions;
}

template<class RegisterAction,class Current>
void appendComponentClipboardActions(HMENU menu,const SceneObject& clicked,bool enabled,
    const RegisterAction& registerAction,const Current& current) {
    for (int index=0;index<GetMenuItemCount(menu);++index) {
        const auto popup=GetSubMenu(menu,index);
        if (!popup) continue;
        const auto length=GetMenuStringW(menu,index,nullptr,0,MF_BYPOSITION);
        std::wstring label(static_cast<std::size_t>(length)+1,L'\0');
        label.resize(GetMenuStringW(menu,index,label.data(),static_cast<int>(label.size()),MF_BYPOSITION));
        const auto descriptor=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),
            [&](const auto& entry) { return label==entry.name && hasComponent(clicked,entry.type); });
        if (descriptor==componentDescriptors.end()) continue;
        const auto type=descriptor->type;
        const auto clipboard=makeComponentClipboardActions(type);
        const auto copy=registerAction([current,clipboard]() -> std::wstring {
            if (!current()) return L"장면 또는 선택이 변경되었습니다. 객체 메뉴를 다시 여세요.";
            return clipboard.copy();
        });
        const auto paste=registerAction([current,clipboard]() -> std::wstring {
            if (!current()) return L"장면 또는 선택이 변경되었습니다. 객체 메뉴를 다시 여세요.";
            return clipboard.paste();
        });
        InsertMenuW(popup,1,MF_BYPOSITION|MF_STRING|(enabled?MF_ENABLED:MF_GRAYED),copy,L"속성 복사");
        InsertMenuW(popup,2,MF_BYPOSITION|MF_STRING|(enabled && clipboard.canPaste()?MF_ENABLED:MF_GRAYED),paste,L"속성 붙여넣기");
    }
}
