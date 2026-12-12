#include "native/domains/rendering/presentation_frame_cache.hpp"
#include <iostream>

int main() {
    using namespace hud;
    unsigned failures{};
    const auto check=[&](bool pass,const char* name) { if (!pass) { ++failures;std::cerr<<name<<'\n'; } };
    std::vector<SceneObject> objects{SceneObject::create(1),SceneObject::create(2),SceneObject::create(3)};
    ObjectGraph graph;for (const auto& object:objects) graph.add(object.id);graph.connect(1,2);
    objects[0].basic.animation=AnimationComponent{};
    objects[0].basic.animation->release={Ease::Linear,0,500};
    SceneCache cache;ScenePresentation presentation;
    const auto now=ScenePresentation::Clock::time_point{};
    auto world=cache.world(objects,graph);
    presentation.synchronize(objects,graph,cache,*world,{},now);
    PresentationFrameCache frames;
    std::array<std::vector<RenderItem>,1> items;
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=1;image->stride=4;image->pixels={255,255,255,255};
    std::weak_ptr<const DecodedImage> retained=image;
    RenderItem item{};item.id=2;item.image=image;item.frame=7;item.baseOpacity=0.5f;item.opacity=0.5f;
    item.displayCropRight=0.25;
    items[0].push_back(item);
    item.id=3;items[0].push_back(item);
    frames.capture("scene-a",objects,cache.hierarchy(objects,graph),presentation,items,[](auto,auto) { return 0.75f; });
    check(frames.parts(1,2).size()==1 && frames.parts(2,3).empty(),"cache retains only animation-capable subtree");
    check(frames.parts(1,99).empty(),"object identity prevents stale index reuse");
    presentation.beginRelease(1,objects[0].basic.animation->release,now);
    objects[0].object.active=false;cache.invalidateObject(1);world=cache.world(objects,graph);
    presentation.synchronize(objects,graph,cache,*world,{},now);
    items[0][0].frame=9;items[0][0].displayCropRight=0.75;
    frames.capture("scene-a",objects,cache.hierarchy(objects,graph),presentation,items,[](auto,auto) { return 0.25f; });
    const auto held=frames.parts(1,2);
    check(held.size()==1 && held[0].item.frame==7 && held[0].item.displayCropRight==0.25 &&
        held[0].externalOpacity==0.75f,"held frame/value/reference multiplier are frozen");
    items[0].clear();item.image.reset();image.reset();
    check(!retained.expired(),"held draw descriptor owns its shared image reference");
    presentation.advance(now+std::chrono::milliseconds(500));
    frames.capture("scene-a",objects,cache.hierarchy(objects,graph),presentation,items,[](auto,auto) { return 1.0f; });
    check(frames.parts(1,2).empty() && retained.expired(),"release completion drops final retained resource owner");
    objects[0].object.active=true;cache.invalidateObject(1);world=cache.world(objects,graph);
    presentation.synchronize(objects,graph,cache,*world,{},now+std::chrono::milliseconds(501));
    item.id=2;item.image=std::make_shared<DecodedImage>();items[0].push_back(item);
    frames.capture("scene-a",objects,cache.hierarchy(objects,graph),presentation,items,[](auto,auto) { return 1.0f; });
    frames.clear();
    check(frames.parts(1,2).empty(),"scene reset releases held descriptors");
    std::cout<<(failures?"FAIL":"PASS")<<": presentation frame cache\n";
    return failures?1:0;
}
