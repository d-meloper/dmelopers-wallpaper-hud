// Included inside ProjectStatusPanel. Both native details and projected fields
// use this one description of the common feedback and Item-only options.
    static void appendHoverFeedbackDetails(std::wostringstream& out,Document& document,const HoverFeedbackComponent& feedback) {
        out<<L"\r\n\r\n마우스 강조\r\n\r\n호버\r\n호버 크기 변경: ";
        flag(out,document,Field::HoverFeedbackScaleEnabled,L"호버 크기 변경",feedback.scaleEnabled);
        out<<L"\r\n호버 배율: ";
        value(out,document,Field::HoverFeedbackScale,L"호버 배율 (1=원래 크기)",feedback.scale);
        const auto profile=[&](const wchar_t* label,const TransitionProfile& transition,Field ease,Field delay,Field duration) {
            out<<L"\r\n"<<label<<L" 곡선: ";
            const auto title=std::wstring(label)+L" 곡선 (0 Off, 1 Linear, 2 Ease In, 3 Ease Out, 4 Ease In Out, 5 Smoothstep, 6 Ease In Back, 7 Ease Out Back)";
            value(out,document,ease,title.c_str(),std::wstring(easeNames[static_cast<unsigned>(transition.ease)]),
                std::to_wstring(static_cast<unsigned>(transition.ease)));
            out<<L"\r\n"<<label<<L" 대기 (ms): ";value(out,document,delay,L"대기 시간 (ms, 0 이상)",transition.delayMs);
            out<<L"\r\n"<<label<<L" 지속 (ms): ";value(out,document,duration,L"지속 시간 (ms, 0 이상)",transition.durationMs);
        };
        profile(L"진입",feedback.enter,Field::HoverFeedbackEnterEase,Field::HoverFeedbackEnterDelay,Field::HoverFeedbackEnterDuration);
        profile(L"이탈",feedback.exit,Field::HoverFeedbackExitEase,Field::HoverFeedbackExitDelay,Field::HoverFeedbackExitDuration);
        out<<L"\r\n크기 변경 기준점 (가로): ";
        const std::wstring x=feedback.pivotX==0?L"왼쪽":feedback.pivotX==2?L"오른쪽":L"가운데";
        value(out,document,Field::HoverFeedbackPivotX,L"크기 변경 기준점 가로 (왼쪽/가운데/오른쪽)",x,x);
        out<<L"\r\n크기 변경 기준점 (세로): ";
        const std::wstring y=feedback.pivotY==0?L"위":feedback.pivotY==2?L"아래":L"가운데";
        value(out,document,Field::HoverFeedbackPivotY,L"크기 변경 기준점 세로 (위/가운데/아래)",y,y);
        out<<L"\r\n호버 아웃라인: ";
        flag(out,document,Field::HoverFeedbackOutlineEnabled,L"호버 아웃라인",feedback.outlineEnabled);
        std::wostringstream color;color<<L'#'<<std::uppercase<<std::hex<<std::setw(6)<<std::setfill(L'0')<<feedback.outlineStyle.color;
        out<<L"\r\n호버 아웃라인 색상: ";
        value(out,document,Field::HoverFeedbackOutlineColor,L"호버 아웃라인 색상 (#RRGGBB)",color.str(),color.str());
        out<<L"\r\n호버 아웃라인 굵기 (%): ";
        value(out,document,Field::HoverFeedbackOutlineWidth,L"호버 아웃라인 굵기 (짧은 변 대비 0.1~32%, 소수 입력 가능)",feedback.outlineStyle.width);
        out<<L"\r\n호버가 끝나면 기존 Outline 표시와 설정으로 돌아갑니다. Outline이 없어도 작동합니다.";
        out<<L"\r\n묶음 행 강조가 관리하는 슬롯은 행 강조가 확대를 담당합니다.";
        out<<L"\r\n\r\n눌림\r\n눌림 효과: ";
        flag(out,document,Field::HoverFeedbackPressEnabled,L"눌림 효과",feedback.pressEnabled);
        out<<L"\r\n눌림 배율: ";
        value(out,document,Field::HoverFeedbackPressScale,L"눌림 배율 (0 초과, 1 이하)",feedback.pressScale);
        profile(L"눌림",feedback.press,Field::HoverFeedbackPressEase,Field::HoverFeedbackPressDelay,Field::HoverFeedbackPressDuration);
        out<<L"\r\n마우스 왼쪽 버튼을 놓을 때까지 눌린 크기를 유지합니다.";
        out<<L"\r\n\r\n클릭 반동\r\n클릭 반동: ";
        flag(out,document,Field::HoverFeedbackClickEnabled,L"클릭 반동",feedback.clickEnabled);
        out<<L"\r\n클릭 반동 배율: ";
        value(out,document,Field::HoverFeedbackClickScale,L"클릭 반동 배율 (1 이상)",feedback.clickScale);
        profile(L"반동 확대",feedback.clickExpand,Field::HoverFeedbackClickExpandEase,Field::HoverFeedbackClickExpandDelay,Field::HoverFeedbackClickExpandDuration);
        profile(L"반동 복귀",feedback.clickReturn,Field::HoverFeedbackClickReturnEase,Field::HoverFeedbackClickReturnDelay,Field::HoverFeedbackClickReturnDuration);
        out<<L"\r\n눌림과 클릭 반동 배율은 현재 호버 또는 묶음 행 강조 크기에 곱해집니다.";
        out<<L"\r\n정상적인 왼쪽 클릭을 마쳤을 때만 반동을 재생합니다. 취소·바깥에서 놓기·드래그에는 반동 없이 복귀합니다.";
    }
    static void appendItemTooltipDetails(std::wostringstream& out,Document& document,const ItemComponent& item) {
        const auto tooltip=item.tooltip.value_or(ItemTooltipOptions{});
        out<<L"\r\n툴팁 표시: ";flag(out,document,Field::ItemTooltipEnabled,L"툴팁 표시",tooltip.enabled);
        out<<L"\r\n설명 객체 ID: ";
        value(out,document,Field::ItemTooltipDisplayId,L"설명 객체 ID (0=연결 없음)",tooltip.displayObjectId);
        out<<L"\r\n이름 표시 Text ID: ";
        value(out,document,Field::ItemTooltipTextId,L"이름 표시 Text ID (설명 객체 자신 또는 자식 Text)",tooltip.textObjectId);
        out<<L"\r\n설명 객체를 먼저 선택한 뒤 그 안에서 이름을 표시할 Text를 선택하세요.";
        out<<L"\r\n가로 오프셋 (DIP): ";value(out,document,Field::ItemTooltipOffsetX,L"가로 오프셋 (DIP)",tooltip.offsetX);
        out<<L"\r\n세로 추가 간격 (DIP): ";value(out,document,Field::ItemTooltipOffsetY,L"세로 추가 간격 (양수=위, 음수=아래)",tooltip.offsetY);
        out<<L"\r\n화면 여백 (DIP): ";value(out,document,Field::ItemTooltipMargin,L"화면 여백 (DIP, 0 이상)",tooltip.margin);
    }
