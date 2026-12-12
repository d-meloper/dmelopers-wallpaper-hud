#pragma once

#include "object.hpp"

namespace hud {
// A scene owns its authoring viewport. Display changes never rewrite that
// viewport or the objects' local transforms, so repeated fitting cannot drift.
struct ResponsiveLayout {
    double referenceWidth{1920};
    double referenceHeight{1080};

    bool valid() const {
        return std::isfinite(referenceWidth) && referenceWidth>0 &&
            std::isfinite(referenceHeight) && referenceHeight>0;
    }
    static ResponsiveLayout capture(const Screen& screen) {
        return {screen.pixels.width()/screen.factor(),screen.pixels.height()/screen.factor()};
    }
    double fitScale(double width,double height) const {
        return std::min(std::max(width,height)/std::max(referenceWidth,referenceHeight),
            std::min(width,height)/std::min(referenceWidth,referenceHeight));
    }
    std::optional<Screen> resolve(Screen screen) const {
        if (!valid() || screen.pixels.width()<=0 || screen.pixels.height()<=0 ||
            !std::isfinite(screen.dpi) || screen.dpi<=0) return {};
        // Resolution fitting belongs to the whole scene. Use the primary
        // viewport's DIPs and compare long/short sides so rotation alone does
        // not shrink it. Every monitor shares this scale; only its real DPI
        // changes when an object crosses screens, preserving its DIP size.
        const auto width=screen.pixels.width()/screen.factor();
        const auto height=screen.pixels.height()/screen.factor();
        screen.layoutScale=fitScale(width,height);
        if (!std::isfinite(screen.layoutScale) || screen.layoutScale<=0 ||
            !std::isfinite(screen.width()) || !std::isfinite(screen.height())) return {};
        for (auto& monitor:screen.monitors) {
            if (monitor.pixels.width()<=0 || monitor.pixels.height()<=0 || !std::isfinite(monitor.dpi) || monitor.dpi<=0) return {};
            monitor.layoutScale=screen.layoutScale;
        }
        return screen;
    }
};
}
