#include "core/object.hpp"
#include "core/scene.hpp"
#include "native/number.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
int failures{};
void check(bool value, std::string_view name) {
    if (!value) { std::cerr << "FAIL: " << name << '\n'; ++failures; }
}
bool near(double a, double b) { return std::abs(a - b) < 1e-8; }
}

int main() {
    using namespace hud;
    const Screen screen{{0, 0, 1920, 1080}, 96};
    auto p = screen.toPixels({0, 0});
    check(near(p.x, 0) && near(p.y, 1080), "lower-left origin");
    p = screen.toPixels({1920, 1080});
    check(near(p.x, 1920) && near(p.y, 0), "upper-right maximum");
    check(Object::pivot.x == .5 && Object::pivot.y == .5, "constant centre pivot");
    auto g = geometry({960, 540, 1}, 200, 100, screen);
    check(g && g->window.left == 860 && g->window.top == 490 &&
          g->window.right == 1060 && g->window.bottom == 590, "source pixels are DIP at scale one");
    g = geometry({960, 540, 2}, 200, 100, screen);
    check(g && g->window.left == 760 && g->window.top == 440 &&
          g->window.right == 1160 && g->window.bottom == 640, "scale preserves centre and aspect");
    g = geometry({0, 0, 1}, 200, 100, screen);
    check(g && g->window.left == 0 && g->window.top == 1030 &&
          g->window.width() == 100 && g->window.height() == 50 &&
          near(g->left, -100) && near(g->bottom, 100), "lower-left crop keeps whole-image pivot");
    g = geometry({1920, 1080, 1}, 200, 100, screen);
    check(g && g->window.right == 1920 && g->window.top == 0 &&
          g->window.width() == 100 && near(g->top, -50), "upper-right crop stays on primary");
    const Screen hiDpi{{0, 0, 2880, 1620}, 144};
    g = geometry({960, 540, 1}, 200, 100, hiDpi);
    check(g && g->window.left == 1290 && g->window.top == 735 &&
          g->window.width() == 300 && g->window.height() == 150, "150 percent DPI physical extent");
    const Screen offset{{-400, -200, 1520, 880}, 96};
    p = offset.toLogical(offset.toPixels({25.125, 889.75}));
    check(near(p.x, 25.125) && near(p.y, 889.75), "signed native origin and fractional round trip");
    check(!geometry({0, 0, 0}, 1, 1, screen) &&
          !geometry({0, 0, -1}, 1, 1, screen) &&
          !geometry({0, 0, std::numeric_limits<double>::infinity()}, 1, 1, screen) &&
          !geometry({-1, 0, 1}, 1, 1, screen) &&
          !geometry({0, 1081, 1}, 1, 1, screen) &&
          !geometry({0, 0, 1}, 0, 1, screen), "invalid transform and empty bitmap rejection");

    DragGesture drag;
    drag.begin({400, 300, 2}, {500, 800}, screen, 8, 8);
    auto object = drag.move({504, 804});
    check(!drag.moved() && near(object.x, 400) && near(object.y, 300), "Windows drag rectangle before crossing");
    object = drag.move({510, 780});
    check(drag.moved() && near(object.x, 410) && near(object.y, 320) && object.scale == 2,
          "pointer offset preserved; upward movement increases Y");
    object = drag.cancel();
    check(!drag.active() && object.x == 400 && object.y == 300 && object.scale == 2,
          "cancel restores full start transform");
    drag.begin({400, 300, 1}, {500, 800}, screen, 8, 8);
    object = drag.move({10000, -10000});
    check(object.x == 9900 && object.y == 11100, "drag preserves a position beyond the screen edges");
    object = drag.move({510, 780});
    check(object.x == 410 && object.y == 320, "leaving and returning uses original grab point");
    object = drag.commit();
    check(!drag.active() && object.x == 410 && object.y == 320, "commit keeps successful drag");
    drag.begin({400, 300, 1}, {500, 800}, hiDpi, 12, 12);
    object = drag.move({530, 770});
    check(object.x == 420 && object.y == 320, "physical pointer delta converts to DIP");
    const Screen fractional{{0, 0, 2560, 1440}, 168};
    const auto rightEdge = editableNumber(fractional.width());
    const auto upperEdge = editableNumber(fractional.height());
    check(geometry({std::wcstod(rightEdge.c_str(), nullptr),
                    std::wcstod(upperEdge.c_str(), nullptr), 1},20,20,fractional).has_value(),
          "175 percent DPI boundary survives input field round trip");
    const Geometry slots[]{Geometry{{10,20,30,40},0,0,20,20}, Geometry{{60,20,80,40},0,0,20,20}};
    const auto bounds = sceneBounds(slots);
    check(bounds && *bounds == PixelRect{10,20,80,40}, "bounded shared scene union");
    check(contains(slots[0].window,{20,30}) && !contains(slots[0].window,{45,30}) &&
          !contains(slots[1].window,{45,30}), "slot gap is outside object input rectangles");
    check(!sceneBounds({}), "empty scene has no visible bounds");
    std::cout << (failures ? "FAILED" : "PASS") << ": object geometry and drag contract (21 checks)\n";
    return failures ? 1 : 0;
}
