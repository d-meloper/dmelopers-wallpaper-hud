#include "production_support.hpp"
#include "gpu_reference.hpp"

using namespace rect_production;
namespace {
struct Case {
    const char* name;double width,height,percent,dpi,ratio,rotation,offsetX,offsetY;float opacity;
    ImageFilterMode filter;bool factory;double centerX{160};
};
const std::vector<Case> cases{
    {"fraction-0064",64,64,.1,96,1,0,0,0,1,ImageFilterMode::Smooth,false},
    {"fraction-0128",64,64,.2,96,1,0,0,0,1,ImageFilterMode::Nearest,false},
    {"fractional-bounds-phase",64.5,32.75,2,96,1,0,.37,.23,1,ImageFilterMode::Smooth,false},
    {"half-opacity-rotated-seams",100,50,2,96,1,17.25,.37,.23,.5f,ImageFilterMode::Smooth,false},
    {"dpi144-rotation",80,50,2,144,.8,45.5,.25,.17,1,ImageFilterMode::Smooth,true},
    {"whole-effect-scale-up",40,20,2,96,3,7.25,.31,.19,1,ImageFilterMode::Smooth,true},
    {"strong-minification",1000,500,32,96,.05,23.5,.23,.41,1,ImageFilterMode::Smooth,false},
    {"kernel-chain-past49",170,180,30,96,.6,0,.13,.29,1,ImageFilterMode::Smooth,false},
    {"bounds100x50",100,50,2,96,.75,0,0,0,1,ImageFilterMode::Smooth,true},
    {"bounds200x50",200,50,2,96,.75,0,0,0,1,ImageFilterMode::Smooth,true},
    {"body-outside-ink-visible",40,20,32,96,1,0,0,0,1,ImageFilterMode::Smooth,true,-22}
};
struct Reference {
    unsigned width{},height{},padding{};double radius{},phaseX{},phaseY{};
    std::vector<std::uint8_t> pixels;
};
std::vector<Reference> references() {
    // The independent oracle device is destroyed before renderer+capture exist.
    // Only CPU values escape, keeping the simultaneously owned D3D count at2.
    rect_reference::GpuReference gpu;std::vector<Reference> result;
    for(const auto& test:cases){
        const auto stable=test.dpi/96,w=test.width*stable,h=test.height*stable;
        const auto left=-w/2,top=-h/2;
        const auto px=left-std::floor(left),py=top-std::floor(top);
        const auto radius=std::min(w,h)*(test.percent/100);
        auto full=gpu.draw({px,py,px+w,py+h},radius,0x60c0ff);
        result.push_back({full.width,full.height,full.padding,radius,px,py,std::move(full.bytes)});
    }
    return result;
}
void run(HWND window,const std::filesystem::path& output) {
    const auto fullReferences=references();json observations=json::array();
    {
        RenderingSystem renderer(nullptr,true);hr(renderer.initialize(window));
        auto capture=std::make_unique<rect_fixture::OwnedCapture>(window);
        for(unsigned index=0;index<cases.size();++index){
            const auto& test=cases[index];const auto& full=fullReferences[index];
            const auto factor=test.dpi/96,stable=factor,w=test.width*stable,h=test.height*stable;
            const auto cx=test.centerX+test.offsetX,cy=200+test.offsetY;
            const BoundsRect local{-test.width/2,-test.height/2,test.width/2,test.height/2};
            RenderItem actual{};
            if(test.factory){
                auto object=SceneObject::create(77);auto world=object.object;
                world.active=true;world.x=cx/factor;world.y=(height-cy)/factor;world.scale=test.ratio;world.rotation=test.rotation;
                // The original production viewport/actual geometry stays640x400;
                // only the harness canvas adds a Surface reference at +640.
                const Screen screen{{0,0,640,int(height)},test.dpi};
                const auto values=rectangularOutlineItems(object,world,screen,{0x60c0ff,test.percent},local,stable);
                check(values.size()==1,"live shared rectangular factory emits one logical item");
                if(values.size()!=1)throw E_UNEXPECTED;actual=values.front();
            }else{
                actual.id=77;actual.part=1;actual.outline=OutlineStyle{0x60c0ff,test.percent};
                actual.rectMask=RectMaskDescriptor{local,stable};actual.geometry.window={0,0,640,int(height)};
                actual.geometry.left=(cx-w*test.ratio/2)/factor;actual.geometry.top=(cy-h*test.ratio/2)/factor;
                actual.geometry.right=(cx+w*test.ratio/2)/factor;actual.geometry.bottom=(cy+h*test.ratio/2)/factor;
                actual.geometry.rotation=test.rotation;actual.geometry.pivotPixels={cx,cy};
            }
            actual.opacity=test.opacity;actual.baseOpacity=1;actual.filterMode=test.filter;
            const auto originX=cx-w*test.ratio/2-full.phaseX*test.ratio;
            const auto originY=cy-h*test.ratio/2-full.phaseY*test.ratio;
            auto swap=quad(80,image(full.width,full.height,full.pixels),swapOffset+originX-full.padding*test.ratio,
                originY-full.padding*test.ratio,full.width*test.ratio,full.height*test.ratio,test.dpi);
            auto surface=quad(81,image(full.width,full.height,full.pixels,true),surfaceOffset+originX-full.padding*test.ratio,
                originY-full.padding*test.ratio,full.width*test.ratio,full.height*test.ratio,test.dpi);
            for(auto* reference:{&swap,&surface}){
                reference->geometry.rotation=test.rotation;
                reference->geometry.pivotPixels={cx+(reference==&swap?swapOffset:surfaceOffset),cy};
                reference->opacity=test.opacity;reference->filterMode=test.filter;
            }
            const unsigned marker=0xe0+index;
            std::vector<RenderItem> draw{background(test.dpi),swap,surface,actual,label(marker,test.dpi)};
            hr(renderer.drawScene(draw,{0,0,int(width),int(height)},test.dpi));
            const auto paint=renderer.rectOutlinePaint(window,77,1);
            check(paint && paint->raster && paint->pixels && paint->fullPixels,
                "opt-in observer returns actual production full GPU output and bounded ink source");
            if(!paint || !paint->raster || !paint->pixels || !paint->fullPixels)throw E_UNEXPECTED;
            check(paint->raster->spec.dilation.radiusExact==full.radius,"short-axis radius and DPI are applied once");
            check(paint->frameGeneration && paint->auxGeneration && paint->deviceGeneration &&
                paint->fullWidth==paint->fullPixels->width && paint->fullHeight==paint->fullPixels->height,
                "published frame generation and extent agree with observed production pixels");
            const auto& bytes=paint->fullPixels->bgra;
            check(paint->fullPixels->width==full.width && paint->fullPixels->height==full.height && bytes.size()==full.pixels.size(),
                "production full extent equals independent full-source GPU extent");
            unsigned rawMaximum{},rawWrong{};
            if(bytes.size()==full.pixels.size())for(std::size_t p=0;p<bytes.size();p+=4){
                unsigned error{};for(unsigned c=0;c<4;++c)error=std::max(error,unsigned(std::abs(int(bytes[p+c])-int(full.pixels[p+c]))));
                rawMaximum=std::max(rawMaximum,error);rawWrong+=error>1;
            }else rawWrong=1;
            check(rawWrong==0,"actual production full GPU RGBA matches independent morphology/color at tolerance1");
            save(output/(std::string(test.name)+"-production-full.bgra"),bytes);
            save(output/(std::string(test.name)+"-full-reference.bgra"),full.pixels);
            const auto prepared=renderer.rectOutlineCounters();
            hr(renderer.drawScene(draw,{0,0,int(width),int(height)},test.dpi));
            const auto warm=renderer.rectOutlineCounters();
            check(samePreparation(prepared,warm),"identical warm production draw performs no bake/upload/span copy/surface creation");
            check(warm.liveSurfaces==1 && warm.childVisuals==0 && warm.fullNominalBytes>=std::size_t(full.width)*full.height*4,
                "one production output owns one unique size-proportional full backing and no compact native patches");
            hr(DwmFlush());const bool current=capture->read(marker,width,height);check(current,"fresh production frame has current per-case marker");
            json swapResult,surfaceResult,referenceResult;unsigned opaqueWrong{};
            if(current){
                const auto first=test.centerX<0?0u:8u,last=test.centerX<0?40u:312u;
                swapResult=compare(capture->pixels,0,swapOffset,first,last);
                surfaceResult=compare(capture->pixels,0,surfaceOffset,first,last);
                referenceResult=compare(capture->pixels,swapOffset,surfaceOffset,first,last);
                check(swapResult["wrongPixels"]==0,"production native output matches original Swap reference at unchanged tolerance2");
                check(surfaceResult["wrongPixels"]==0,"production native output matches Surface reference at unchanged tolerance2");
                check(referenceResult["wrongPixels"]==0,"independent reference backings agree at unchanged tolerance2");
                for(unsigned y=16;y<height;++y)for(unsigned x=first;x<last;++x)
                    opaqueWrong+=capture->pixels[(std::size_t(y)*width+x)*4+3]!=255;
                check(opaqueWrong==0,"WGC comparison measures opaque-background BGR, not direct surface alpha");
                save(output/(std::string(test.name)+"-frame.bgra"),capture->pixels);
            }
            observations.push_back({{"case",test.name},{"sourceW",test.width},{"sourceH",test.height},
                {"dpi",test.dpi},{"hostDpi",GetDpiForWindow(window)},{"ratio",test.ratio},{"rotation",test.rotation},
                {"offset",{test.offsetX,test.offsetY}},{"opacity",test.opacity},{"filter",int(test.filter)},
                {"factory",test.factory},{"marker",marker},{"markerMatched",current},
                {"rawMaximumRgbaError",rawMaximum},{"rawWrongPixels",rawWrong},
                {"nativeSwap",swapResult},{"nativeSurface",surfaceResult},{"referencePair",referenceResult},
                {"fullExtent",{paint->fullWidth,paint->fullHeight}},{"domainFirst",{paint->domainFirstX,paint->domainFirstY}},
                {"frameGeneration",paint->frameGeneration},{"auxGeneration",paint->auxGeneration},
                {"deviceGeneration",paint->deviceGeneration},{"warm",counters(warm)}});
            const std::vector<RenderItem> off{draw.front(),draw.back()};
            hr(renderer.drawScene(off,{0,0,int(width),int(height)},test.dpi));
            const auto released=renderer.rectOutlineCounters();
            check(released.liveSurfaces==0 && released.childVisuals==0 && !renderer.rectOutlinePaint(window,77,1),
                "last Rect owner removal releases native output while CPU observer remains held");
        }
        // Exactly one real capture destructor. No explicit close followed by a
        // second destructor close on a closed pool.
        capture.reset();renderer.forgetWindow(window);
        check(renderer.presentationVisuals().empty(),"production host release clears retained registry");
    }
    report(output/"production-native-result.json",{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},
        {"canvas",{width,height}},{"actualAndOriginalSwapPositionsPreserved",true},{"surfaceReferenceTranslation",surfaceOffset},
        {"tolerances",{{"actualFullRgba",1},{"bothNativeBgr",2}}},{"cases",observations},
        {"referenceDeviceRetiredBeforeRendererAndCapture",true},{"maximumAppOwnedLiveD3D",2},
        {"rendererAndCaptureScopeCompleted",true},{"scope","actual public production renderer and live shared factory, original11 conditions; opt-in full GPU readback instrumentation, no performance claim"}});
}
}
int wmain(int argc,wchar_t** argv){return program(argc,argv,L"owned production Rect quality",run);}
