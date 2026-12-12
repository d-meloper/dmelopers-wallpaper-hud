#include "native/domains/editor/group_outline.hpp"
#include "native/domains/rendering/presentation_frame_cache.hpp"
#include "retained_geometry_excerpt.hpp"
#include <iostream>

namespace {
using namespace hud;
unsigned checks{},failures{};
void check(bool value,const char* text){++checks;if(!value){++failures;std::cerr<<"FAIL "<<text<<'\n';}}
struct Expected {double left,top,right,bottom;Point pivot;std::optional<PixelRect> visible;};
// Independently project the raw local body and all four expanded corners.
// Do not call retainedPresentationGeometry/rotatedPixelGeometry for this oracle.
Expected expected(const RectMaskDescriptor& mask,const OutlineStyle& style,const Object& pose,const Screen& screen) {
    const auto factor=screen.layoutFactor(),s=pose.scale*factor;
    const auto& b=mask.unclippedLocalBounds;
    const Point pivot{screen.pixels.left+pose.x*factor,screen.pixels.bottom-pose.y*factor};
    Expected value{pivot.x+b.left*s,pivot.y-b.bottom*s,pivot.x+b.right*s,pivot.y-b.top*s,pivot,{}};
    const auto radius=std::min(b.width(),b.height())*mask.stablePixelsPerLocalUnit*(style.width/100);
    const auto padding=(std::ceil(radius)+2)*s/mask.stablePixelsPerLocalUnit;
    const auto radians=pose.rotation*3.14159265358979323846/180;
    const auto cosine=std::cos(radians),sine=std::sin(radians);
    double l=std::numeric_limits<double>::infinity(),t=l,r=-l,d=-l;
    for(const auto x:{value.left-padding,value.right+padding})for(const auto y:{value.top-padding,value.bottom+padding}) {
        const auto dx=x-pivot.x,dy=y-pivot.y;
        const auto px=pivot.x+cosine*dx-sine*dy,py=pivot.y+sine*dx+cosine*dy;
        l=std::min(l,px);r=std::max(r,px);t=std::min(t,py);d=std::max(d,py);
    }
    const auto clip=screen.desktopBounds();
    if(l<clip.right && t<clip.bottom && r>clip.left && d>clip.top)
        value.visible=PixelRect{int(std::floor(std::max(l,double(clip.left)))),int(std::floor(std::max(t,double(clip.top)))),
            int(std::ceil(std::min(r,double(clip.right)))),int(std::ceil(std::min(d,double(clip.bottom))))};
    return value;
}
bool sameWindow(PixelRect a,PixelRect b){return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;}
Object poseAt(double cx,double cy,double scale,double rotation,const Screen& screen) {
    Object p;p.active=true;p.x=(cx-screen.pixels.left)/screen.layoutFactor();p.y=(screen.pixels.bottom-cy)/screen.layoutFactor();
    p.scale=scale;p.rotation=rotation;return p;
}
void sequence(double dpi,unsigned part,bool negativeOrigin) {
    const PixelRect monitor=negativeOrigin?PixelRect{-640,-400,0,0}:PixelRect{0,0,640,400};
    Screen screen{monitor,dpi};screen.layoutScale=1.125;
    const auto x=double(monitor.left),y=double(monitor.top);
    auto object=SceneObject::create(77);const auto base=poseAt(x+200,y+200,1,0,screen);
    const BoundsRect bounds{-50,-25,50,25};const OutlineStyle style{0x60c0ff,32};
    auto produced=rectangularMaskOutlineItems(object,base,screen,style,bounds,screen.layoutFactor());
    check(produced.size()==1,"staged factory supplies one held logical record");if(produced.empty())return;
    auto item=produced.front();item.part=part;auto previous=base;
    const std::array<Object,6> poses{base,poseAt(x+300.13,y+180.37,3,27.5,screen),
        poseAt(x-200,y+200,3,0,screen),poseAt(x-1200,y+180.2,3,13,screen),
        poseAt(x-52,y+200,1,0,screen),poseAt(x+330.17,y+210.19,.05,-31.25,screen)};
    for(const auto& current:poses) {
        PresentationVisualBinding binding;binding.baseScale=previous.scale;binding.baseRotation=previous.rotation;
        binding.renderFactor=screen.renderFactor();binding.layoutFactor=screen.layoutFactor();
        binding.originX=screen.pixels.left;binding.originY=screen.pixels.bottom;
        const auto oldPivot=screen.toPixels({previous.x,previous.y});
        binding.baseCenter={(oldPivot.x-monitor.left)/binding.renderFactor,(oldPivot.y-monitor.top)/binding.renderFactor};
        const auto before=item.geometry;const auto want=expected(*item.rectMask,*item.outline,current,screen);
        const auto result=hud::retainedPresentationGeometry(item,binding,current,screen);
        check(bool(result),"valid held pose retains admission even wholly outside");if(!result)continue;
        const auto unit=screen.renderFactor();
        const double actual[]{result->window.left+result->left*unit,result->window.top+result->top*unit,
            result->window.left+result->right*unit,result->window.top+result->bottom*unit};
        // Geometry may encode an equivalent displaced pivot (notably an
        // initially unrotated pixelGeometry has pivot=0). Compare visible
        // transformed corners, rather than demanding one internal encoding.
        const auto ar=result->rotation*3.14159265358979323846/180,er=current.rotation*3.14159265358979323846/180;
        for(unsigned iy=0;iy<2;++iy)for(unsigned ix=0;ix<2;++ix) {
            const auto ax=actual[ix?2:0]-result->pivotPixels.x,ay=actual[iy?3:1]-result->pivotPixels.y;
            const auto ex=(ix?want.right:want.left)-want.pivot.x,ey=(iy?want.bottom:want.top)-want.pivot.y;
            const auto px=result->pivotPixels.x+std::cos(ar)*ax-std::sin(ar)*ay;
            const auto py=result->pivotPixels.y+std::sin(ar)*ax+std::cos(ar)*ay;
            const auto qx=want.pivot.x+std::cos(er)*ex-std::sin(er)*ey;
            const auto qy=want.pivot.y+std::sin(er)*ex+std::cos(er)*ey;
            check(std::abs(px-qx)<1e-8 && std::abs(py-qy)<1e-8,"held current body corners preserve original object rotation origin");
        }
        check(std::abs(result->rotation-current.rotation)<1e-8,"held rotation advances exactly once");
        check(want.visible?sameWindow(result->window,*want.visible):sameWindow(result->window,before.window),
            "visible ink gets fresh expanded admission; wholly outside retains only old host reservation");
        item.geometry=*result;previous=current;
    }
}
}
int main(){
    for(const auto dpi:{96.0,144.0})for(const auto part:{1u,17u})for(const bool negative:{false,true})sequence(dpi,part,negative);
    std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
