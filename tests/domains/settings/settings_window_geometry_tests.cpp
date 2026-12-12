#include "native/domains/settings/settings_window_geometry.hpp"

#include <array>
#include <iostream>

namespace {
int failures{};

void check(bool condition,const char* message) {
    if (condition) return;
    ++failures;
    std::cerr<<"FAIL: "<<message<<'\n';
}

bool sameSize(SIZE left,SIZE right) {
    return left.cx==right.cx && left.cy==right.cy;
}

bool samePosition(POINT left,POINT right) {
    return left.x==right.x && left.y==right.y;
}
}

int main() {
    using namespace hud::settings_window_geometry;

    constexpr std::array<UINT,4> dpis{96,120,144,192};
    constexpr std::array<SIZE,4> expected{{{432,680},{540,850},{648,1020},{864,1360}}};
    for (std::size_t i=0;i<dpis.size();++i) {
        check(sameSize(editorWindowSize(editorMaxHeightDip,dpis[i]),expected[i]),
            "the editor keeps the original logical size on each monitor");
    }
    const auto resizedHeight=editorHeightDip(765,144);
    check(resizedHeight==510 && sameSize(editorWindowSize(resizedHeight,120),{540,638}),
        "a manual height is converted once before being scaled to the next monitor");
    check(sameSize(editorWindowSize(resizedHeight,192,700),{864,700}),
        "only the height is temporarily capped by the monitor work area");
    check(sameSize(editorWindowSize(resizedHeight,144),{648,765}),
        "returning to a larger work area restores the uncapped preferred height");
    check(sameSize(editorWindowSize(editorMinHeightDip,192,650),{864,650}),
        "the work area can override the normal minimum height");
    check(editorHeightDip(100,96)==editorMinHeightDip && editorHeightDip(900,96)==editorMaxHeightDip,
        "manual height preferences remain within the original logical limits");

    constexpr RECT primaryWork{0,0,1920,1040};
    const auto editor=editorWindowSize(editorMaxHeightDip,96);
    check(samePosition(workAreaPosition({100,100},editor,primaryWork),{100,100}),
        "an already accessible position does not move");
    check(samePosition(workAreaPosition({1800,950},editor,primaryWork),{1488,360}),
        "a window that fits is positioned entirely inside the work area");
    constexpr RECT primaryAfterDisconnect{0,0,1280,660};
    const auto restored=editorWindowSize(editorMaxHeightDip,144,660);
    const auto restoredPosition=workAreaPosition({-1600,-180},restored,primaryAfterDisconnect);
    check(samePosition(restoredPosition,{0,0}),"removed monitor placement moves onto the current work area");
    constexpr RECT smallWork{-740,-80,-340,540};
    const auto oversizedPosition=workAreaPosition({-620,110},editorWindowSize(680,96,620),smallWork);
    check(samePosition(oversizedPosition,{-740,-80}),
        "a window larger than the work area retains an accessible top-left corner");
    if (failures==0) std::cout<<"PASS: logical editor dimensions, height restoration and work-area positioning\n";
    return failures ? 1 : 0;
}
