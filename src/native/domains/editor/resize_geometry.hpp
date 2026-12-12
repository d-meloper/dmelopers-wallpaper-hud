#pragma once

#include "core/object.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <utility>

namespace hud {
// The selection frame and its unit axes use physical screen coordinates.
struct SceneResizeFrame {
    Point center;
    Point xAxis{1,0},yAxis{0,1};
    double width{},height{};
    bool aggregate{};

    bool operator==(const SceneResizeFrame& other) const {
        return center.x==other.center.x && center.y==other.center.y &&
            xAxis.x==other.xAxis.x && xAxis.y==other.xAxis.y && yAxis.x==other.yAxis.x && yAxis.y==other.yAxis.y &&
            width==other.width && height==other.height && aggregate==other.aggregate;
    }
};

struct SceneResizeHandle {
    int x{},y{};
    bool corner() const { return x!=0 && y!=0; }
    bool operator==(const SceneResizeHandle&) const = default;
};

struct SceneResizeAvailability {
    bool corners{},horizontal{},vertical{};
    bool allows(SceneResizeHandle handle) const {
        if (handle.x < -1 || handle.x>1 || handle.y < -1 || handle.y>1) return false;
        if (handle.corner()) return corners;
        return handle.x?horizontal:handle.y && vertical;
    }
    bool operator==(const SceneResizeAvailability&) const = default;
};

inline Point sceneResizeHandlePoint(const SceneResizeFrame& frame,SceneResizeHandle handle) {
    const auto x=handle.x*frame.width/2;
    const auto y=handle.y*frame.height/2;
    return {frame.center.x+x*frame.xAxis.x+y*frame.yAxis.x,frame.center.y+x*frame.xAxis.y+y*frame.yAxis.y};
}
}

namespace hud::resize_geometry {
using Size=std::pair<double,double>;

inline bool valid(Size size) {
    return std::isfinite(size.first) && std::isfinite(size.second) && size.first>0 && size.second>0;
}

// The axis that reaches the scaled reference bounds determines the size.
// Normalizing the ratio keeps comparisons safe for large numeric inputs.
inline bool usesWidth(Size reference,Size ratio) {
    const auto largest=std::max(ratio.first,ratio.second);
    const auto width=(ratio.first/largest)/reference.first;
    const auto height=(ratio.second/largest)/reference.second;
    if (width==height) return reference.first>=reference.second;
    return width>height;
}

inline double scaleFor(Size actual,Size reference,Size ratio) {
    if (!valid(actual) || !valid(reference) || !valid(ratio)) return std::numeric_limits<double>::quiet_NaN();
    if (actual==Size{1,1} && actual!=reference) return 0;
    return usesWidth(reference,ratio)?actual.first/reference.first:actual.second/reference.second;
}

inline std::optional<Size> scaledSize(Size reference,Size ratio,double scale) {
    if (!valid(reference) || !valid(ratio) || !std::isfinite(scale) || scale<0) return {};
    if (scale==0) return Size{1,1};
    Size size;
    if (usesWidth(reference,ratio)) {
        size.first=reference.first*scale;
        size.second=size.first*(ratio.second/ratio.first);
    } else {
        size.second=reference.second*scale;
        size.first=size.second*(ratio.first/ratio.second);
    }
    if (!std::isfinite(size.first) || !std::isfinite(size.second)) return {};
    return Size{wholeObjectSize(std::max(1.0,size.first)),wholeObjectSize(std::max(1.0,size.second))};
}

inline std::optional<Size> sizeForArea(Size current,Size source) {
    if (!valid(current) || !valid(source)) return {};
    const auto scale=(std::sqrt(current.first)/std::sqrt(source.first))*
        (std::sqrt(current.second)/std::sqrt(source.second));
    return scaledSize(source,source,scale);
}

// The slider uses the default object's area. The two axes follow the
// current ratio even when it differs from the authored default ratio.
inline double scaleForAreaReference(Size actual,Size reference) {
    if (!valid(actual) || !valid(reference)) return std::numeric_limits<double>::quiet_NaN();
    if (actual==Size{1,1} && actual!=reference) return 0;
    return (std::sqrt(actual.first)/std::sqrt(reference.first))*
        (std::sqrt(actual.second)/std::sqrt(reference.second));
}

inline std::optional<Size> scaledSizeForAreaReference(Size reference,Size ratio,double scale) {
    if (!valid(reference) || !valid(ratio) || !std::isfinite(scale) || scale<0) return {};
    if (scale==0) return Size{1,1};
    const auto unit=std::sqrt(reference.first)*std::sqrt(reference.second)*scale;
    const auto aspect=std::sqrt(ratio.first)/std::sqrt(ratio.second);
    const auto width=unit*aspect,height=unit/aspect;
    if (!std::isfinite(width) || !std::isfinite(height)) return {};
    return Size{wholeObjectSize(std::max(1.0,width)),wholeObjectSize(std::max(1.0,height))};
}
}
