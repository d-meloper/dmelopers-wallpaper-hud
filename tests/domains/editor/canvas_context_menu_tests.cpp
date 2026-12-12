#include "native/hud_context_menu.hpp"
#include "native/domains/editor/edit_mode_shortcuts.hpp"

#include <algorithm>
#include <iostream>

namespace {
void check(bool passed,const char* description,int& failures) {
    if (passed) return;
    std::cerr<<description<<'\n';
    ++failures;
}

bool inside(const RECT& outer,const RECT& inner) {
    return inner.left>=outer.left && inner.top>=outer.top && inner.right<=outer.right && inner.bottom<=outer.bottom;
}

void editModePopupShortcuts(int& failures) {
    using namespace hud::edit_mode;
    using hud::canvas_menu::ShortcutResult;
    using Action=ShortcutResult::Action;
    MSG key{};
    key.message=WM_KEYDOWN;
    for (const auto& binding:shortcuts) {
        key.wParam=binding.key;
        const ShortcutKeys modifiers{binding.modifiers!=ShortcutModifiers::None,
            binding.modifiers==ShortcutModifiers::ControlAlt};
        const auto invoke=popupShortcut(key,modifiers);
        check(invoke.action==Action::Close && popupShortcutBinding(invoke.command)==&binding &&
            findShortcut(key,modifiers)==&binding,"a popup returns the same registered binding as the canvas",failures);
        key.lParam=LPARAM(1)<<30;
        check(popupShortcut(key,modifiers).action==Action::Consume && repeatedShortcutKey(key),
            "a repeated shortcut drives neither popup dismissal nor an object command",failures);
        key.lParam=0;
    }
    key.wParam='X';
    const auto cut=popupShortcut(key,{true});
    const auto* cutBinding=popupShortcutBinding(cut.command);
    check(cut.action==Action::Close && cutBinding && cutBinding->action==MenuAction::Cut &&
        popupShortcut(key,{}).action==Action::Pass,"only Ctrl+X requests a cut",failures);
    key.wParam=VK_ESCAPE;
    check(popupShortcut(key,{}).action==Action::Pass,
        "Escape stays in the native popup's existing dismiss handler",failures);
    key.wParam=VK_MENU;
    key.message=WM_SYSKEYDOWN;
    check(popupShortcut(key,{}).action==Action::Consume,"pressing Alt leaves time for Ctrl+Alt",failures);
    key.message=WM_SYSKEYUP;
    const auto alt=popupShortcut(key,{});
    check(alt.action==Action::Close && alt.command==0 && !popupShortcutBinding(1),
        "an Alt tap dismisses without selecting a row or invoking a shortcut",failures);
}

void sceneHistoryShortcuts(int& failures) {
    using namespace hud::edit_mode;
    using Action=hud::canvas_menu::ShortcutResult::Action;
    MSG key{};
    key.message=WM_KEYDOWN;
    key.wParam='Z';
    check(historyShortcut(key,{true,false,false})==HistoryDirection::Undo &&
        historyShortcut(key,{true,false,true})==HistoryDirection::Redo,
        "Ctrl+Z and Ctrl+Shift+Z represent the two scene history directions",failures);
    check(!historyShortcut(key,{}) && !historyShortcut(key,{false,false,true}) &&
        !historyShortcut(key,{true,true,false}) && !historyShortcut(key,{true,true,true}),
        "plain, Shift-only and Alt-modified Z do not own scene history",failures);
    check(!findShortcut(key,{true,false,false}) && popupShortcut(key,{true,false,false}).action==Action::Pass,
        "scene history is owned by the focused scene and does not invoke or dismiss the popup",failures);
    key.lParam=LPARAM(1)<<30;
    check(repeatedShortcutKey(key) && historyShortcut(key,{true,false,true})==HistoryDirection::Redo,
        "a held history chord still matches so the focus owner can consume its repeat",failures);
    key.message=WM_KEYUP;
    check(!historyShortcut(key,{true,false,true}),"history is never requested on key release",failures);
    key.message=WM_SYSKEYDOWN;
    check(!historyShortcut(key,{true,false,false}),"system key input stays with its existing owner",failures);
    key.message=WM_KEYDOWN;
    key.wParam='C';
    check(!historyShortcut(key,{true,false,false}) && findShortcut(key,{true,false,false}),
        "the history recognizer leaves existing canvas shortcuts in their command table",failures);
}

void popupRowActions(int& failures) {
    using namespace hud::canvas_menu;
    using detail::rowEnabled;
    for (const auto kind:{Kind::Header,Kind::Separator,Kind::SectionGap}) {
        const Item decoration{kind,L"Decoration",{},Icon::None,42,true};
        check(!rowEnabled(decoration),"decorations are skipped by pointer and keyboard action selection",failures);
    }
    const Item command{Kind::Command,L"Object",{},Icon::Add,42,true};
    auto disabled=command;
    disabled.enabled=false;
    auto noCommand=command;
    noCommand.command=0;
    const Item submenu{Kind::Submenu,L"Add object",{},Icon::Add,0,true,{command}};
    auto emptySubmenu=submenu;
    emptySubmenu.children.clear();
    check(rowEnabled(command) && !rowEnabled(disabled) && !rowEnabled(noCommand) &&
        rowEnabled(submenu) && !rowEnabled(emptySubmenu),
        "only enabled commands with an ID and enabled nonempty submenus can be selected",failures);
}

void popupViewport(int& failures) {
    using namespace hud::canvas_menu;
    using namespace detail;
    const Item command{Kind::Command,L"Object",{},Icon::Add,42,true};
    const std::vector<Item> commands(24,command);
    std::vector<Item> sections{{Kind::Header,L"Asset"}, {Kind::Separator}};
    sections.insert(sections.end(),9,command);
    sections.insert(sections.end(),{{Kind::SectionGap}, {Kind::Header,L"Saved objects"}, {Kind::Separator}});
    const auto firstSavedObject=sections.size();
    sections.insert(sections.end(),13,command);
    const auto scaledMenu=std::span(commands).first(14);
    check(!viewport(scaledMenu,800,96).scrollable && viewport(scaledMenu,800,144).scrollable,
        "the same physical work area fits fewer menu rows at higher display scaling",failures);
    for (const UINT dpi:{96u,144u,192u}) {
        const auto normalRow=rowPixels(Kind::Command,dpi);
        const auto commandHeight=static_cast<LONG>(commands.size())*normalRow;
        const auto workHeight=commandHeight+5*normalRow;
        const auto empty=viewport({},workHeight,dpi);
        const auto emptyRows=visibleRows({},0,empty.contentHeight,dpi);
        check(!empty.scrollable && emptyRows.first==0 && emptyRows.last==0,
            "an empty popup has no scroll range or visible rows",failures);

        const auto roomy=viewport(commands,workHeight,dpi);
        const auto exact=viewport(commands,roomy.height,dpi);
        const auto exactRows=visibleRows(commands,0,exact.contentHeight,dpi);
        check(!roomy.scrollable && !exact.scrollable && exact.arrowHeight==0 &&
            exact.contentHeight==commandHeight && exactRows.first==0 && exactRows.last==commands.size(),
            "all commands appear without scroll arrows when the complete menu fits, including an exact fit",failures);

        const auto overflow=viewport(commands,exact.height-1,dpi);
        const auto initial=visibleRows(commands,0,overflow.contentHeight,dpi);
        const auto scrolled=visibleRows(commands,1,overflow.contentHeight,dpi);
        const auto end=visibleRows(commands,commands.size(),overflow.contentHeight,dpi);
        check(overflow.scrollable && overflow.arrowHeight>0 && overflow.height==exact.height-1 &&
            overflow.contentHeight+2*overflow.arrowHeight+2*overflow.inset==overflow.height &&
            initial.first==0 && initial.last==commands.size()-1 && scrolled.first==1 &&
            scrolled.last==commands.size() && end.first==scrolled.first && end.last==scrolled.last,
            "one pixel of overflow reserves scroll arrows and leaves the last command reachable",failures);

        const RECT tallWork{-1600,-240,0,-240+workHeight};
        const SIZE tallMenu{320,roomy.height};
        const POINT nearBottom{-500,tallWork.bottom-2};
        const RECT nearBottomRow{-800,tallWork.bottom-normalRow,-540,tallWork.bottom};
        const auto raisedRoot=placePopup(tallWork,tallMenu,nearBottom);
        const auto raisedSubmenu=placePopup(tallWork,tallMenu,nearBottom,&nearBottomRow);
        check(inside(tallWork,raisedRoot) && inside(tallWork,raisedSubmenu) &&
            raisedRoot.top<nearBottom.y && raisedSubmenu.top<nearBottomRow.top,
            "a menu that fits can move up near the bottom of the work area, including beside its parent row",failures);

        const auto rangeHeight=[&](RowRange rows) {
            LONG height=0;
            for (auto i=rows.first;i<rows.last;++i) height+=rowPixels(sections[i].kind,dpi);
            return height;
        };
        const auto mixedHeight=rangeHeight({0,sections.size()})+2*roomy.inset;
        const auto allSections=viewport(sections,mixedHeight,dpi);
        check(!allSections.scrollable && allSections.height==mixedHeight &&
            visibleRows(sections,0,allSections.contentHeight,dpi).last==sections.size(),
            "section decorations contribute their own rendered heights when the whole menu fits",failures);

        const auto smallWorkHeight=rangeHeight({0,firstSavedObject+4})+2*roomy.inset;
        const auto mixed=viewport(sections,smallWorkHeight,dpi);
        const auto capacity=mixed.contentHeight;
        const auto first=visibleRows(sections,0,mixed.contentHeight,dpi);
        const auto next=visibleRows(sections,first.last,mixed.contentHeight,dpi);
        const auto finish=visibleRows(sections,sections.size(),mixed.contentHeight,dpi);
        check(mixed.scrollable && mixed.height==smallWorkHeight && first.first==0 &&
            first.last>=firstSavedObject && first.last<sections.size() &&
            rangeHeight(first)<=capacity && rangeHeight(first)+rowPixels(sections[first.last].kind,dpi)>capacity,
            "headers, separators and section gaps use the same height budget as commands",failures);
        check(next.first>first.first && next.last>first.last && rangeHeight(next)<=capacity &&
            finish.last==sections.size() && rangeHeight(finish)<=capacity && rowEnabled(sections[finish.last-1]),
            "paging past grouped content and reaching the final saved command use the shared row range",failures);

        const auto tinyHeight=std::max(1L,normalRow/2);
        const auto tiny=viewport(commands,tinyHeight,dpi);
        const auto tinyFirst=visibleRows(commands,0,tiny.contentHeight,dpi);
        const auto tinyEnd=visibleRows(commands,commands.size(),tiny.contentHeight,dpi);
        const RECT work{-30,-100,-18,-100+tinyHeight};
        const auto smallPopup=placePopup(work,{work.right-work.left,tiny.height},{work.right-1,work.bottom-1});
        check(tiny.scrollable && tiny.height<=tinyHeight && tiny.contentHeight>0 && tiny.arrowHeight==0 &&
            tinyFirst.first==0 && tinyFirst.last==1 && tinyEnd.first==commands.size()-1 &&
            tinyEnd.last==commands.size() && inside(work,smallPopup),
            "a work area shorter than a row keeps a clipped target accessible and confines the popup",failures);
        const auto tinyTitle=visibleRows(sections,0,tiny.contentHeight,dpi);
        const auto tinyRule=visibleRows(sections,tinyTitle.last,tiny.contentHeight,dpi);
        const auto tinyObject=visibleRows(sections,tinyRule.last,tiny.contentHeight,dpi);
        check(tinyTitle.first==0 && tinyRule.first==1 && tinyObject.first==2 &&
            !rowEnabled(sections[tinyTitle.first]) && !rowEnabled(sections[tinyRule.first]) &&
            rowEnabled(sections[tinyObject.first]),
            "paging advances through a decoration-only view to a selectable object on a tiny monitor",failures);
    }
}
}

int main() {
    using namespace hud::canvas_menu::detail;
    int failures=0;
    for (const LONG dpi:{96L,144L,192L}) {
        const RECT work{-1920,-240,0,840};
        const SIZE size{MulDiv(300,dpi,96),MulDiv(330,dpi,96)};
        const auto edge=placePopup(work,size,{-3,838});
        check(inside(work,edge) && edge.right-edge.left==size.cx && edge.bottom-edge.top==size.cy,
            "a root popup stays in the negative-origin monitor work area at each DPI",failures);
        const RECT leftRow{-1790,20,-1500,58};
        const RECT rightRow{-370,20,-10,58};
        const auto right=placePopup(work,size,{leftRow.right,leftRow.top},&leftRow);
        const auto left=placePopup(work,size,{rightRow.right,rightRow.top},&rightRow);
        check(inside(work,right) && right.left>=leftRow.right,
            "a submenu opens to the right of its row when it fits",failures);
        check(inside(work,left) && left.right<=rightRow.left,
            "a submenu opens to the left when only that side fits",failures);
    }
    const auto hover=rowUpdate(2,2);
    check(!hover.changed,"repeated motion on the same row changes nothing",failures);
    const auto cross=rowUpdate(2,7);
    check(cross.changed && cross.previous==2 && cross.next==7,
        "crossing rows identifies just the previous and next rows",failures);
    const auto leave=rowUpdate(7,noRow);
    check(leave.changed && leave.previous==7 && leave.next==noRow,
        "leaving the rows invalidates only the previous row",failures);
    check(submenuHoverDelayMs==150,"the mouse submenu delay stays separate from keyboard-open",failures);
    editModePopupShortcuts(failures);
    sceneHistoryShortcuts(failures);
    popupRowActions(failures);
    popupViewport(failures);
    return failures?1:0;
}
