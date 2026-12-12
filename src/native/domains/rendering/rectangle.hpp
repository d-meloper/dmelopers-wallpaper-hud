#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "renderer.hpp"

namespace hud {
// One 1x1 atlas pixel is shared by every live rectangle of the same color.
// Geometry and opacity stay on composition visuals; no full-size image is made.
inline std::shared_ptr<const DecodedImage> rectanglePixel(std::uint32_t rgb) {
    static std::map<std::uint32_t,std::weak_ptr<const DecodedImage>> cache;
    std::erase_if(cache,[](const auto& entry) { return entry.second.expired(); });
    if (const auto found=cache.find(rgb);found!=cache.end()) if (const auto image=found->second.lock()) return image;
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=1; image->stride=4;
    image->atlas.push_back({1,1,4,{std::uint8_t(rgb&255),std::uint8_t((rgb>>8)&255),std::uint8_t((rgb>>16)&255),255}});
    image->frames.push_back({0,0,0,0});
    cache[rgb]=image;
    return image;
}
inline std::optional<RenderItem> rectangleRenderItem(const SceneObject& object,const Object& world,
    const Screen& screen,float opacity=1.0f,unsigned part=5) {
    if (!object.basic.rectangle || !object.componentEnabled(ComponentType::Rectangle) ||
        opacity<=0 || object.basic.rectangle->opacity<=0) return {};
    const auto placement=objectGeometry(object,world,screen);
    if (!placement) return {};
    RenderItem result{object.id,rectanglePixel(object.basic.rectangle->color),*placement,
        0,world.loadOrder,std::nullopt,part,opacity*static_cast<float>(object.basic.rectangle->opacity)};
    result.sortingLayer=world.sortingLayer;
    return result;
}
}
