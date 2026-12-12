#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

// An intentionally slow oracle. It never factors a max window into 1D maxima,
// selects a peak, or constructs the product implementation's compact cuts.
namespace rect_reference {
struct Box { double left,top,right,bottom; };
inline std::uint8_t quantize(double value) {
    return static_cast<std::uint8_t>(std::floor(std::clamp(value,0.0,1.0)*255.0+0.5));
}
inline std::uint8_t pixel(const Box& box,std::int64_t x,std::int64_t y) {
    double x0=double(x),x1=x0+1,y0=double(y),y1=y0+1;
    if (x0<box.left) x0=box.left;
    if (x1>box.right) x1=box.right;
    if (y0<box.top) y0=box.top;
    if (y1>box.bottom) y1=box.bottom;
    if (x1<=x0 || y1<=y0) return 0;
    return quantize((x1-x0)*(y1-y0));
}
inline std::uint8_t dilated(const Box& box,std::int64_t x,std::int64_t y,unsigned radius) {
    if (radius>128) throw std::runtime_error("slow reference radius bound exceeded");
    std::uint8_t maximum{};
    const auto n=std::int64_t(radius);
    for (auto row=y-n;row<=y+n;++row)
        for (auto column=x-n;column<=x+n;++column) {
            maximum=std::max(maximum,pixel(box,column,row));
            if (maximum==255) return maximum;
        }
    return maximum;
}
template<class Get> double linear(double x,double y,Get get) {
    const auto x0=std::int64_t(std::floor(x-0.5)),y0=std::int64_t(std::floor(y-0.5));
    const auto tx=x-0.5-double(x0),ty=y-0.5-double(y0);
    return (1-tx)*(1-ty)*get(x0,y0)+tx*(1-ty)*get(x0+1,y0)+
        (1-tx)*ty*get(x0,y0+1)+tx*ty*get(x0+1,y0+1);
}
// This is an ideal arithmetic reference, not a promise about D2D's choice of
// intermediate texture precision. The native fixture also uses the actual GPU
// common recipe and records its output independently.
inline double ring(std::uint8_t source,std::uint8_t lower,std::uint8_t upper,float fraction) {
    const float a=float(source)/255,lo=float(lower)/255,hi=float(upper)/255;
    return std::clamp((1-fraction)*lo+fraction*hi-a,0.0f,1.0f);
}
}
