#include "native/domains/rendering/renderer.hpp"
#include "native/domains/rendering/image_display_cache.hpp"
#include "native/domains/scene/image_input_coverage.hpp"
#include "native/domains/rendering/image_pixel_placement.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#include "native/domains/rendering/monitor_playback_frames.hpp"
#include "native/domains/editor/object_editor_composed_preview.hpp"
#include "native/domains/scene/scene_object.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

namespace {
int failures{};
void check(bool condition,const char* name) {
    if (!condition) { ++failures;std::cerr<<"FAIL: "<<name<<'\n'; }
}

struct InkBounds {
    unsigned left{UINT_MAX},right{},top{UINT_MAX},bottom{},pixels{};
    unsigned width() const { return pixels?right-left+1:0; }
    unsigned height() const { return pixels?bottom-top+1:0; }
};
InkBounds inkBounds(const hud::ImageDetailsPreviewPixels& image,unsigned channel) {
    InkBounds bounds;
    for (unsigned y=0;y<image.height;++y) for (unsigned x=0;x<image.width;++x) {
        const auto* pixel=image.premultipliedBgra.data()+(std::size_t(y)*image.width+x)*4;
        if (pixel[channel]<150 || pixel[(channel+1)%3]>100 || pixel[(channel+2)%3]>100) continue;
        bounds.left=std::min(bounds.left,x); bounds.right=std::max(bounds.right,x);
        bounds.top=std::min(bounds.top,y); bounds.bottom=std::max(bounds.bottom,y);
        ++bounds.pixels;
    }
    return bounds;
}

void checkDisplayTiers() {
    using namespace hud;
    const auto image=[](unsigned width,unsigned height,unsigned sourceWidth,unsigned sourceHeight) {
        auto result=std::make_shared<DecodedImage>();
        result->width=width;result->height=height;result->stride=width*4;
        result->sourceWidth=sourceWidth;result->sourceHeight=sourceHeight;result->sourceKey="fixture original";
        result->pixels.resize(std::size_t(result->stride)*height,255);
        for (unsigned y=0;y<height;++y)
            result->pixels[std::size_t(y)*result->stride+3]=0;
        return result;
    };
    const auto square=image(128,128,10240,10240);
    check(imageDisplayTier(*square,{128,128,1})==128 && imageDisplayTier(*square,{128.01,128,1})==256 &&
        imageDisplayTier(*square,{256,256,1})==256 && imageDisplayTier(*square,{256,256.01,1})==2000,
        "display tier uses the smallest physical-pixel boundary including fractional layouts");
    const auto base=image(128,32,10240,2580),medium=image(256,65,10240,2580);
    check(imageDisplayTier(*base,{80,40,1})==256 && imageDisplayTier(*image(120,30,120,30),{900,600,1})==120,
        "tier selection considers both axes and does not request an upscaled original");

    const Screen screen{{0,0,640,480},96};
    const Screen highDpi{{0,0,1280,960},192};
    auto object=SceneObject::createItem(29);
    object.object=Object{.x=180,.y=180,.width=88,.height=64};
    object.basic.image->image=base;
    object.basic.image->shadow.enabled=true;
    object.basic.outline.emplace().enabled=true;
    object.basic.outline->resolved={0x00ff00,2};
    const auto accepted=RenderingSystem::imageRasterBasis(object,object.object,screen,ImageFit::Contain);
    const auto higher=RenderingSystem::imageRasterBasis(object,object.object,highDpi,ImageFit::Contain);
    check(usesImageDisplayTiers(object) && accepted.width==88 && std::abs(accepted.height-2580.0*88/10240)<1e-8 &&
        higher.width==2*accepted.width && imageDisplayTier(*base,higher)==256,
        "accepted slot fit uses original proportions and the monitor's physical density");

    RenderCompositionCache cache;
    std::vector<RenderItem> items;
    std::vector<Geometry> placements;
    const auto compose=[&](const ImageDisplayRaster& raster) {
        items.clear();placements.clear();
        cache.append(object,object.object,object.object,screen,{},true,1,true,true,items,placements,
            1,{}, {},false,nullptr,ImageFit::Contain,raster);
    };
    compose({base,{}});
    check(items.size()==2,"tiered composition has an image and a shadow");
    if (items.size()!=2) return;
    const auto originalPaint=imagePixelPlacement(items[1],96);
    const auto originalShadow=imageShadowRaster(items[0],originalPaint.rasterX,originalPaint.rasterY,2048);
    object.object.width=220;
    object.object.rotation=30;
    compose({base,accepted});
    const auto movingPaint=imagePixelPlacement(items[1],96);
    const auto movingShadow=imageShadowRaster(items[0],movingPaint.rasterX,movingPaint.rasterY,2048);
    check(movingPaint.scaleX>originalPaint.scaleX && items[1].geometry.rotation==30 &&
        movingPaint.rasterX==originalPaint.rasterX && movingPaint.rasterY==originalPaint.rasterY &&
        movingPaint.radius==originalPaint.radius && originalShadow && movingShadow &&
        movingShadow->effectScale==originalShadow->effectScale && movingShadow->width==originalShadow->width &&
        movingShadow->height==originalShadow->height,"transform moves and scales paint while outline and shadow backing stay fixed");
    compose({medium,{}});
    check(items[0].image==medium && items[1].image==medium && items[1].imageSource.lock()==base &&
        imageBodyPixels(*items[1].image).has_value() && imagePixelPlacement(items[1],96).rasterX!=originalPaint.rasterX,
        "settled body, shadow and alpha use one chosen raster with the original logical identity");
    const auto alphaBody=pixelGeometry(10,10,266,75,screen);
    const auto pixels=imageBodyPixels(*medium);
    check(alphaBody && pixels && !imageBodyCoversPoint(*object.basic.image,*medium,*pixels,*alphaBody,screen,{10,20},1,0) &&
        imageBodyCoversPoint(*object.basic.image,*medium,*pixels,*alphaBody,screen,{11,20},1,0),
        "point input samples the transparent and opaque pixels of the selected raster");
    const auto recompositions=cache.recompositions();
    compose({medium,{}});
    check(cache.recompositions()==recompositions,"an unchanged selected raster retains its scene composition");
    object.basic.image->pixelGrid=16;
    check(!usesImageDisplayTiers(object),"a static pixel grid bypasses display tiers");
    object.basic.image->pixelGrid=0;
    object.basic.image->nineSlice.enabled=true;
    check(!usesImageDisplayTiers(object),"nine-slice retains its original-pixel source");
    object.basic.image->nineSlice.enabled=false;
    medium->atlas.emplace_back();
    object.basic.image->image=medium;
    check(!usesImageDisplayTiers(object),"GIF atlas sources bypass display tiers even before playback can advance");
}

void checkDisplayDemand() {
    using namespace hud;
    const auto make=[](unsigned side) {
        auto image=std::make_shared<DecodedImage>();
        image->width=image->height=side;
        image->sourceWidth=image->sourceHeight=10240;
        image->sourceKey=std::string(32,'s');
        return image;
    };
    const auto base=make(128);
    const auto medium=make(256);
    ImageDisplayCache cache;
    unsigned calculations{};
    const auto project=[&](double width,bool nearest=false) {
        const auto choice=cache.project({1,1},base,nearest,[&] {
            return ImageDisplayCache::SizeInputs{width,width,1,1,96,1,ImageFit::Contain,false};
        },[&] { ++calculations; return ImageRasterBasis{width,width,1}; });
        cache.commit();
        return choice;
    };
    cache.begin(1,false);
    check(project(100).image==base && !cache.nextRequest(),"small accepted projection uses its existing 128 pixels");
    cache.begin(1,true);
    const auto frozen=project(500);
    check(frozen.image==base && frozen.frozenBasis==ImageRasterBasis{100,100,1} &&
        calculations==1 && !cache.nextRequest(),"pointer preview retains the old level and never evaluates its resizing demand");
    cache.begin(1,false);
    check(project(200).image==base && calculations==2,"acceptance keeps the old image while the actual tier is prepared");
    const auto wanted=cache.nextRequest();
    check(wanted && wanted->side==256 && !wanted->nearest && !cache.nextRequest(),"admit one 256 request for the settled sizing");
    if (!wanted) return;
    check(!cache.complete(2,*wanted,medium) && cache.complete(1,*wanted,medium),"retire a stale result and accept the current one");
    cache.begin(1,false);
    check(project(200).image==medium && calculations==2 && !cache.nextRequest(),"completed pixels refresh without recalculating physical size");
    cache.begin(1,false);
    project(200,true);
    const auto nearest=cache.nextRequest();
    check(nearest && nearest->side==256 && nearest->nearest,"Nearest has its own requested pixels at the same tier");
    cache.begin(1,false);
    check(project(4000).image==medium,"use a ready 256 fallback for a larger accepted layout");
    const auto large=cache.nextRequest();
    check(large && large->side==2000,"the physical 4K view is capped at the largest tier");
}

void checkDisplayDemandAfterPartialStop() {
    using namespace hud;
    const auto make=[](char source,unsigned side) {
        auto image=std::make_shared<DecodedImage>();
        image->sourceKey=std::string(32,source);
        image->sourceWidth=image->sourceHeight=4096;
        image->width=image->height=side;
        image->stride=side*4;
        image->pixels.resize(std::size_t(image->stride)*side);
        return image;
    };
    ImageDisplayCache cache;
    const auto project=[&](ImageDisplayCache::ViewKey key,const auto& source) {
        return cache.project(key,source,false,[] {
            return ImageDisplayCache::SizeInputs{512,512,1,1,96,1,ImageFit::Contain,false};
        },[] { return ImageRasterBasis{512,512,1}; }).image;
    };
    std::array<std::shared_ptr<DecodedImage>,8> sources;
    std::array<std::weak_ptr<const DecodedImage>,8> variants;
    const ImageDisplayCache::ViewKey sharedView{1,9},newView{10,10};
    cache.begin(1,false);
    for (std::size_t i=0;i<sources.size();++i) {
        sources[i]=make(static_cast<char>('a'+i),128);
        project({i+1,i+1},sources[i]);
    }
    project(sharedView,sources.front());
    cache.commit();
    for (std::size_t i=0;i<sources.size();++i) {
        const auto request=cache.nextRequest();
        check(request && request->source==sources[i] && request->side==2000,"fill the cache with eight live tiers");
        if (!request || request->source!=sources[i]) return;
        auto raster=make(sources[i]->sourceKey.front(),2000);
        variants[i]=raster;
        check(cache.complete(1,*request,std::move(raster)),"admit each tier inside the budget");
    }

    const auto newSource=make('z',128),newRaster=make('z',2000);
    cache.begin(1,false);
    for (std::size_t i=0;i<sources.size();++i) project({i+1,i+1},sources[i]);
    project(sharedView,sources.front());
    project(newView,newSource);
    cache.commit();
    const auto overBudget=cache.nextRequest();
    check(overBudget && !cache.complete(1,*overBudget,newRaster),"the ninth tier waits while all eight tiers are live");

    cache.begin(1,false);
    const auto shared=project(sharedView,sources.front());
    project(newView,newSource);
    cache.commit();
    cache.discardInactiveVariants();
    check(shared==variants.front().lock() && shared!=sources.front(),"partial stop preserves a tier shared with a live view");
    check(std::all_of(variants.begin()+1,variants.end(),[](const auto& variant) { return variant.expired(); }),
        "partial stop drops tiers used only by stopped views");
    const auto afterStop=cache.nextRequest();
    check(afterStop && cache.complete(1,*afterStop,newRaster),"the new tier fits after partial stop releases the budget");

    cache.begin(1,false);
    check(project(sharedView,sources.front())==shared && project(newView,newSource)==newRaster,
        "both live views select their prepared tiers after partial stop");
}

void checkMonitorPlaybackShadowProjection() {
    using namespace hud;
    const PixelRect left{0,0,200,300},right{200,0,400,300};
    Screen screen{{0,0,400,300},96};
    screen.monitors={{L"left",left,left,96,1,true},{L"right",right,right,96,1,false}};

    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=32;
    image->stride=128;
    image->pixels.resize(4096,255);
    RenderItem body;
    body.id=1;
    body.image=image;
    body.geometry=Geometry{PixelRect{210,80,242,112},0,0,32,32};
    body.filterMode=ImageFilterMode::Nearest;
    auto shadow=body;
    shadow.part=imageShadowPart;
    shadow.shadow.enabled=true;
    shadow.shadow.opacity=1;
    shadow.shadow.blur=0;
    shadow.shadow.distance=32;
    shadow.shadowRasterScale=1;
    check(shadow.shadow.setAngle(180),"the shadow points across the monitor seam");

    const DesktopPlaybackPolicy policy;
    MonitorPlaybackFrames<1> frames;
    const MonitorPlaybackFrames<1>::Layers source{{{shadow,body}}};
    const auto projected=frames.project(policy,screen,source);
    const auto includes=[&](unsigned part,PixelRect clip) {
        return std::ranges::any_of(projected.front(),[&](const auto& item) {
            return item.part==part && item.viewportClip==clip;
        });
    };
    check(includes(imageShadowPart,left) && !includes(0,left) && includes(0,right),
        "monitor projection keeps a crossing shadow even where its image body does not paint");
}

void checkImageDetailsPreview() {
    using namespace hud;
    Renderer renderer;
    const auto opened=renderer.initialize(nullptr);
    check(SUCCEEDED(opened),"image details can initialize its renderer without a desktop target or profile");
    if (FAILED(opened)) return;
    const auto commits=renderer.compositionCommits();
    const auto image=std::make_shared<DecodedImage>();
    image->width=20; image->height=10; image->stride=80; image->pixels.resize(800);
    for (std::size_t offset=0;offset<image->pixels.size();offset+=4) image->pixels[offset]=image->pixels[offset+3]=255;
    auto object=SceneObject::createItem(30);
    object.object=Object{.x=200,.y=150,.width=88,.height=64};
    object.basic.image->image=image;
    object.basic.image->filterMode=ImageFilterMode::Nearest;
    auto& shadow=object.basic.image->shadow;
    shadow.enabled=true;shadow.color=0xff0000;shadow.opacity=1;shadow.blur=0;shadow.distance=22;shadow.angle=0;
    object.basic.outline.emplace().enabled=true;
    object.basic.outline->resolved={0x00ff00,8};
    const Screen screen{{0,0,640,480},96};
    ObjectEditorComposedPreview snapshot;
    const auto compose=[&](const SceneObject& target,const ImageStylePreview* style=nullptr,bool alias=false) {
        std::vector<RenderItem> items;
        std::vector<Geometry> placements;
        RenderingSystem::composeObject(target,target.object,target.object,screen,{},true,1,items,placements,
            1,{}, {},false,style,ImageFit::Contain);
        ImageDetailsPreviewPixels result;
        check(items.size()==2,"image details receives the scene image and its paired shadow");
        if (items.size()!=2) return result;
        if (alias) for (auto& item:items) { item.id=31;item.part+=linkedSlotAliasPart; }
        snapshot.source=target.image();
        snapshot.paintId=items[1].id;
        snapshot.imagePart=items[1].part;
        const auto retained=image.use_count();
        const auto layers=std::span(&items,1);
        check(snapshot.record(layers,nullptr,96),"changed paint advances the detail revision");
        check(!snapshot.record(layers,nullptr,96) && image.use_count()==retained,
            "identical paint is free of readback invalidation and the preview does not own its decoded source");
        const auto frame=snapshot.frame(0);
        check(frame && frame->shadow && SUCCEEDED(renderer.renderImageDetailsPreview(frame->image,&*frame->shadow,96,result)),
            "image details paints the captured native image and shadow");
        return result;
    };

    const auto both=compose(object);
    const auto blue=inkBounds(both,0),green=inkBounds(both,1),red=inkBounds(both,2);
    check(blue.pixels && green.pixels && red.pixels && red.right>blue.right &&
        blue.width()>blue.height()*1.8 && blue.width()<blue.height()*2.2,
        "the fitted image, its outline and its offset shadow are visible in the same frame");

    ImageStylePreview pending;
    pending.shadow=shadow;
    pending.shadow->angle=90;
    const auto changing=compose(object,&pending);
    const auto movingRed=inkBounds(changing,2),changingBlue=inkBounds(changing,0);
    check(movingRed.pixels && movingRed.bottom>changingBlue.bottom && inkBounds(changing,1).pixels,
        "an in-progress shadow moves with the accepted outline still visible");
    check(changingBlue.left==blue.left && changingBlue.right==blue.right &&
        changingBlue.top==blue.top && changingBlue.bottom==blue.bottom,
        "a shadow edit keeps the preview image position and size fixed");
    check(compose(object).premultipliedBgra==both.premultipliedBgra,
        "canceling restores the complete accepted image and effects");

    auto selectedAlias=object;
    selectedAlias.object.rotation=90;
    const auto linked=compose(selectedAlias,nullptr,true);
    const auto linkedBlue=inkBounds(linked,0);
    check(linkedBlue.pixels && linkedBlue.height()>linkedBlue.width()*1.8 && inkBounds(linked,1).pixels && inkBounds(linked,2).pixels,
        "a linked Slot placement uses its own paint transform and preserves both effects");
    check(snapshot.record({},nullptr,96) && !snapshot.frame(0),
        "retiring the current appearance clears its layer descriptors");

    ObjectEditorComposedPreview gridPreview;
    gridPreview.paintId=object.id;
    gridPreview.source=image;
    std::array<std::vector<RenderItem>,1> layers;
    std::vector<Geometry> placements;
    RenderingSystem::composeObject(object,object.object,object.object,screen,{},true,1,layers[0],placements);
    if (layers[0].size()==2) {
        auto& primary=layers[0][1];
        check(gridPreview.ownsSourcePaint(primary) && gridPreview.record(layers,nullptr,96) &&
            gridPreview.frame(0) && gridPreview.frame(0)->image.image==image,"grid off captures the original scene paint");
        for (const auto side:{16u,64u}) {
            auto raster=std::make_shared<DecodedImage>();
            raster->width=raster->height=side; raster->stride=4*side;
            raster->pixels.resize(side*raster->stride);
            for (std::size_t at=0;at<raster->pixels.size();at+=4)
                raster->pixels[at]=raster->pixels[at+3]=255;
            primary.image=raster;
            check(gridPreview.record(layers,raster.get(),96) && !gridPreview.record(layers,raster.get(),96),
                "grid 16/64 captures the submitted raster and original shadow once");
            const auto captured=gridPreview.frame(0);
            ImageDetailsPreviewPixels frame;
            check(captured && captured->image.image==raster && captured->shadow && captured->shadow->image==image &&
                SUCCEEDED(renderer.renderImageDetailsPreview(captured->image,&*captured->shadow,96,frame)) &&
                inkBounds(frame,0).pixels && inkBounds(frame,1).pixels && inkBounds(frame,2).pixels,
                "grid 16/64 raster, outline and original shadow produce pixels together");
        }
        primary.image=image;
        check(!gridPreview.frame(0) && gridPreview.record(layers,nullptr,96),
            "detail capture releases the old raster with the last scene owner");

        const auto raster=std::make_shared<DecodedImage>(*image);
        layers[0][0].imageSource=image;
        layers[0][0].image=raster;
        check(gridPreview.record(layers,nullptr,96) && !gridPreview.record(layers,nullptr,96) &&
            gridPreview.frame(0) && gridPreview.frame(0)->shadow && gridPreview.frame(0)->shadow->image==raster,
            "an effect-only display raster change advances the revision and uses the exact submitted raster");

        auto animated=std::make_shared<DecodedImage>();
        animated->width=animated->height=2; animated->stride=8;
        animated->frames={{0,0,0,50},{0,2,0,50}};
        animated->frameEndsMs={50,100}; animated->durationMs=100;
        auto& atlas=animated->atlas.emplace_back(AtlasPage{4,2,16,std::vector<std::uint8_t>(32)});
        for (unsigned at=0;at<atlas.pixels.size();at+=4) {
            atlas.pixels[at+(at%16<8?0:1)]=255;
            atlas.pixels[at+3]=255;
        }
        auto animatedObject=object;
        animatedObject.basic.image->image=animated;
        animatedObject.basic.outline.reset();
        std::vector<RenderItem> animatedParts;
        std::vector<Geometry> animatedPlacements;
        RenderingSystem::composeObject(animatedObject,animatedObject.object,animatedObject.object,screen,{},true,1,
            animatedParts,animatedPlacements,1,{}, {},false,nullptr,ImageFit::Contain);
        check(animatedParts.size()==2,"compose the GIF and shadow using the GIF's own dimensions");
        if (animatedParts.size()==2) {
            auto& animatedShadow=animatedParts[0];
            auto& animatedBody=animatedParts[1];
            for (unsigned index=0;index<2;++index) {
                animatedBody.frame=animatedShadow.frame=index;
                ImageDetailsPreviewPixels frame;
                check(SUCCEEDED(renderer.renderImageDetailsPreview(animatedBody,&animatedShadow,96,frame)) &&
                    inkBounds(frame,index).pixels && !inkBounds(frame,1-index).pixels && inkBounds(frame,2).pixels,
                    "selected GIF atlas frame and its shadow are both rendered");
            }
        }
    } else check(false,"the grid preview fixture composes its primary and shadow");

    const auto skin=std::make_shared<DecodedImage>(*image);
    for (unsigned y=0;y<skin->height;++y) for (unsigned x=0;x<skin->width;++x) {
        if (x>=4 && x<skin->width-4 && y>=2 && y<skin->height-2) continue;
        auto* pixel=skin->pixels.data()+y*skin->stride+4*x;
        pixel[0]=0;pixel[1]=255;
    }
    auto slot=object;
    slot.basic.image->image=skin;
    slot.basic.image->nineSlice={.enabled=true,.left=4,.top=2,.right=4,.bottom=2};
    slot.basic.outline.reset();
    ObjectEditorComposedPreview densityView;
    densityView.paintId=slot.id; densityView.source=skin;
    RenderCompositionCache cache;
    const auto paintDensity=[&](const ImageStylePreview* preview=nullptr) {
        layers[0].clear();placements.clear();
        cache.append(slot,slot.object,slot.object,screen,{},true,1,true,true,layers[0],placements,
            1,{}, {},false,preview);
        densityView.record(layers,nullptr,96);
        const auto paint=densityView.frame(0);
        ImageDetailsPreviewPixels pixels;
        check(paint && paint->shadow && SUCCEEDED(renderer.renderImageDetailsPreview(paint->image,&*paint->shadow,96,pixels)),
            "the same captured frame renders nine-slice and its paired shadow");
        return pixels;
    };
    const auto baseDensity=paintDensity();
    ImageStylePreview density;
    density.nineSlice=slot.basic.image->nineSlice;
    density.nineSlice->borderDensity=0.5;
    const auto thick=paintDensity(&density);
    density.nineSlice->borderDensity=2;
    const auto thin=paintDensity(&density);
    check(inkBounds(thick,0).width()<inkBounds(baseDensity,0).width() &&
        inkBounds(baseDensity,0).width()<inkBounds(thin,0).width(),
        "the native preview follows the full border-density range while reusing scene compositions");
    check(paintDensity().premultipliedBgra==baseDensity.premultipliedBgra,
        "canceling a border-density gesture restores the original composed pixels");
    check(renderer.compositionCommits()==commits && renderer.resourceCounts().imageAssets==0,
        "offscreen readback never registers or draws desktop visuals");
}

void checkImageColorFill() {
    using namespace hud;
    Renderer renderer;
    const auto opened=renderer.initialize(nullptr);
    check(SUCCEEDED(opened),"image color fill can initialize the offscreen renderer");
    if (FAILED(opened)) return;
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=2;
    image->stride=8;
    image->pixels={0,0,128,128,0,0,128,128,0,0,128,128,0,0,128,128};
    auto object=SceneObject::createImage(1);
    object.object=Object{.x=100,.y=100,.width=32,.height=32};
    object.basic.image->image=image;
    object.basic.image->filterMode=ImageFilterMode::Nearest;
    const Screen screen{{0,0,640,480},96};
    RenderCompositionCache cache;
    const auto render=[&](const ImageStylePreview* style=nullptr) {
        std::vector<RenderItem> items;
        std::vector<Geometry> placements;
        cache.append(object,object.object,object.object,screen,{},true,1,true,true,items,placements,
            1,{}, {},false,style,ImageFit::Contain);
        ImageDetailsPreviewPixels frame;
        check(items.size()==1 && SUCCEEDED(renderer.renderImageDetailsPreview(items.front(),nullptr,96,frame)),
            "apply the production fill through scene composition and offscreen image raster readback");
        return frame;
    };
    const auto hasCenterPixel=[](const ImageDetailsPreviewPixels& frame,std::array<std::uint8_t,4> expected) {
        if (!frame.width || !frame.height) return false;
        const auto center=(std::size_t(frame.height/2)*frame.width+frame.width/2)*4;
        return std::ranges::equal(expected,std::span(frame.premultipliedBgra).subspan(center,4));
    };
    const auto original=render();
    check(hasCenterPixel(original,{0,0,128,128}),"read the original premultiplied half-transparent red");
    object.basic.image->colorFill={true,0x0000ff,0};
    const auto zero=render();
    check(zero.premultipliedBgra==original.premultipliedBgra,"0% fill preserves every source pixel");
    ImageStylePreview pending;
    pending.colorFill=ImageColorFill{true,0x0000ff,50};
    const auto middle=render(&pending);
    check(hasCenterPixel(middle,{64,0,64,128}),"50% preview blends premultiplied red and blue and preserves alpha");
    check(render().premultipliedBgra==zero.premultipliedBgra,"dropping the preview restores the accepted fill");
    object.basic.image->colorFill={true,0x0000ff,100};
    const auto full=render();
    check(hasCenterPixel(full,{128,0,0,128}),"100% accepted fill replaces RGB and preserves alpha");
    const auto sameAlpha=[&](const ImageDetailsPreviewPixels& filled) {
        if (filled.width!=original.width || filled.height!=original.height ||
            filled.premultipliedBgra.size()!=original.premultipliedBgra.size()) return false;
        for (std::size_t i=3;i<filled.premultipliedBgra.size();i+=4)
            if (filled.premultipliedBgra[i]!=original.premultipliedBgra[i]) return false;
        return true;
    };
    check(sameAlpha(middle) && sameAlpha(full),"preview and accepted fill preserve the full raster alpha footprint");
}
}

int main() {
    using namespace hud;
    checkDisplayTiers();
    checkDisplayDemand();
    checkDisplayDemandAfterPartialStop();
    checkMonitorPlaybackShadowProjection();
    auto object=SceneObject::createImage(1);
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=1;image->stride=4;image->pixels={255,255,255,255};
    object.basic.image->image=image;
    const Screen screen{{0,0,640,480},96};
    Geometry geometry;
    geometry.window={0,0,64,64};geometry.left=0;geometry.top=0;geometry.right=64;geometry.bottom=64;
    RenderCompositionCache cache;
    auto display=object.object;
    auto world=object.object;
    std::vector<RenderItem> items;
    std::vector<Geometry> placements;
    const auto compose=[&](bool reuse,float opacity=1.0f) {
        items.clear();placements.clear();
        cache.append(object,display,world,screen,geometry,false,opacity,true,reuse,items,placements);
    };
    compose(false);
    check(cache.recompositions()==1 && cache.reuses()==0 && items.size()==1 && placements.size()==1,
        "initial static composition");
    compose(true);
    check(cache.recompositions()==1 && cache.reuses()==1 && items.size()==1 && placements.size()==1,
        "GIF-only frame reuses static composition");
    display.x=8;
    compose(true);
    check(cache.recompositions()==2 && cache.reuses()==1,"changed display invalidates cache");
    geometry.window.right=72;
    compose(true);
    check(cache.recompositions()==3 && cache.reuses()==1,"changed geometry invalidates cache");
    compose(true,0.5f);
    check(cache.recompositions()==3 && cache.reuses()==2 && items.front().opacity==0.5f &&
        items.front().baseOpacity==1.0f,"opacity-only frame reuses unit-alpha composition");
    auto replacement=std::make_shared<DecodedImage>();
    replacement->width=replacement->height=1;replacement->stride=4;
    replacement->pixels={255,255,255,255};
    object.basic.image->image=replacement;
    compose(true,0.5f);
    check(cache.recompositions()==4 && cache.reuses()==2 && items.front().image==replacement,
        "changed raster source invalidates cache");
    cache.clear();
    compose(true);
    check(cache.recompositions()==5 && cache.reuses()==2,"event synchronization clears cache");
    compose(true,0.0f);
    check(cache.recompositions()==5 && cache.reuses()==3 && items.size()==1 && items.front().opacity==0 &&
        items.front().baseOpacity==1.0f,"zero runtime alpha retains admitted content without division");
    compose(true,0.75f);
    check(cache.recompositions()==5 && cache.reuses()==4 && items.front().opacity==0.75f,
        "reentry from zero alpha restores the requested factor once");

    auto adjusted=object;
    adjusted.object.width=108;
    adjusted.object.height=116;
    adjusted.basic.image->offsetX=14;
    adjusted.basic.image->offsetY=20;
    adjusted.basic.image->scale=1.2;
    auto itemDisplay=adjusted.object;
    itemDisplay.scale=1.5*1.38;
    itemDisplay.rotation=30;
    const Screen itemScreen{{0,0,640,480},144};
    const auto frame=imageVisualFrame(adjusted,itemDisplay,itemScreen,1.38);
    const auto paint=imageVisualGeometry(adjusted,itemDisplay,itemScreen,1.38);
    const auto approximatelyEqual=[](double a,double b) { return std::abs(a-b)<0.0001; };
    const double renderFactor=itemScreen.renderFactor();
    check(frame && paint && approximatelyEqual(frame->size.x/frame->offsetScale,108*1.38) &&
        approximatelyEqual(frame->size.y/frame->offsetScale,116*1.38) && frame->rotation==30 &&
        approximatelyEqual((paint->right-paint->left)*renderFactor,frame->size.x*1.2) &&
        approximatelyEqual(paint->window.left+(paint->left+paint->right)*renderFactor/2-frame->centre.x,14*frame->offsetScale) &&
        approximatelyEqual(paint->window.top+(paint->top+paint->bottom)*renderFactor/2-frame->centre.y,-20*frame->offsetScale),
        "preview frame normalizes object bounds and Slot scale against the native offset unit");

    RenderCompositionCache adjustmentCache;
    const auto composeAdjustment=[&](double scale,bool stable) {
        adjusted.basic.image->scale=scale;
        items.clear();placements.clear();
        adjustmentCache.append(adjusted,adjusted.object,adjusted.object,screen,{},true,
            1.0f,true,true,items,placements,1,{},std::nullopt,stable);
        return items.empty()?ImagePixelPlacement{}:imagePixelPlacement(items.front(),96);
    };
    const auto smaller=composeAdjustment(0.75,true);
    const auto larger=composeAdjustment(1.25,true);
    const auto released=composeAdjustment(1.25,false);
    check(smaller.rasterX==108 && smaller.rasterY==116 &&
        larger.rasterX==smaller.rasterX && larger.rasterY==smaller.rasterY &&
        smaller.scaleX==81 && larger.scaleX==135,
        "image scale drag changes paint geometry and reuses the same backing raster dimensions");
    check(larger.scaleX==released.scaleX && released.rasterX==135 && released.rasterY==145 &&
        adjustmentCache.recompositions()==3,
        "releasing an unchanged final value switches from preview backing to exact density");

    ImageScalePreview scalePreview;
    constexpr std::array<ObjectId,2> previewObjects{1,7};
    constexpr std::uint64_t editorVersion=3;
    scalePreview.synchronize(std::span<const ObjectId>(previewObjects),editorVersion);
    const auto beforePlayback=composeAdjustment(1.25,scalePreview.contains(adjusted.id));
    const auto beforeReuse=adjustmentCache.reuses();
    scalePreview.synchronize(std::nullopt,editorVersion);
    const auto playback=composeAdjustment(1.25,scalePreview.contains(adjusted.id));
    check(playback.rasterX==beforePlayback.rasterX && playback.rasterY==beforePlayback.rasterY &&
        playback.scaleX==135 && adjustmentCache.reuses()==beforeReuse+1 && !scalePreview.contains(3),
        "an interleaved playback refresh keeps the preview backing only for its image consumers");
    scalePreview.synchronize(std::span<const ObjectId>{},editorVersion);
    check(!scalePreview.pending() && composeAdjustment(1.25,scalePreview.contains(adjusted.id)).rasterX==135,
        "an explicit settlement restores exact backing after a playback refresh");
    scalePreview.synchronize(std::span<const ObjectId>(previewObjects),editorVersion);
    scalePreview.synchronize(std::nullopt,editorVersion+1);
    check(!scalePreview.pending(),"a new editor target drops the old preview raster selection");
    scalePreview.synchronize(std::span<const ObjectId>(previewObjects),editorVersion);
    scalePreview.synchronize(std::nullopt,std::nullopt);
    check(!scalePreview.pending(),"ending or replacing the editor drops its preview raster selection");

    auto mixed=object;mixed.id=2;
    mixed.basic.rectangle=RectangleComponent{64,64,0x778899,0.25,false};
    mixed.basic.image->shadow.enabled=true;mixed.basic.image->shadow.opacity=0.3;
    mixed.basic.text.emplace();mixed.basic.text->content=L"retained text";mixed.basic.text->opacity=0.35;
    auto prepared=std::make_shared<PreparedText>();
    prepared->value=*mixed.basic.text;prepared->width=40;prepared->height=20;
    mixed.preparedText=prepared;mixed.textWidth=40;mixed.textHeight=20;
    RenderCompositionCache mixedCache;
    const auto mixedCompose=[&](float opacity,bool reuse) {
        items.clear();placements.clear();
        mixedCache.append(mixed,display,world,screen,geometry,false,opacity,true,reuse,items,placements);
    };
    mixedCompose(0.2f,false);
    check(items.size()==4,"combined rectangle, image, image shadow and text retain separate parts");
    for (const auto& item:items) {
        const auto local=item.part==5?0.25f:1.0f;
        check(item.baseOpacity==local && std::abs(item.opacity-local*0.2f)<0.000001f,
            "component-local alpha is separate from the presentation multiplier");
    }
    mixedCompose(0.6f,true);
    check(mixedCache.recompositions()==1 && mixedCache.reuses()==1,
        "mixed visual parts reuse one composition when runtime alpha changes");
    for (const auto& item:items) {
        const auto local=item.part==5?0.25f:1.0f;
        check(std::abs(item.opacity-local*0.6f)<0.000001f,"local alpha is not squared on reuse");
        if (item.text) check(item.text==prepared && item.text->value.opacity==0.35,
            "text raster alpha and PreparedText ownership stay unchanged");
        if (shadowImagePart(item.part)) check(item.shadow.opacity==0.3,
            "image shadow local alpha remains in the cached raster definition");
    }

    auto shadowed=object;
    shadowed.basic.image->shadow.enabled=true;
    auto shadowGeometry=geometry;
    shadowGeometry.window={128,128,192,192};
    items.clear();placements.clear();
    RenderingSystem::composeObject(shadowed,display,world,screen,shadowGeometry,false,1.0f,items,placements);
    check(items.size()==2 && items.front().part==imageShadowPart && placements.size()==1 &&
        placements.front().window.right>shadowGeometry.window.right,
        "a loaded shadow contributes its own placement bounds");

    auto cleared=shadowed;cleared.id=3;cleared.basic.image->image.reset();
    RenderingSystem::composeObject(cleared,display,world,screen,geometry,false,1.0f,items,placements);
    check(items.size()==2 && placements.size()==2 && placements.back().window==geometry.window,
        "clearing an image preserves its placement without borrowing the previous object's shadow");
    items.clear();placements.clear();
    RenderingSystem::composeObject(cleared,display,world,screen,geometry,false,1.0f,items,placements);
    check(items.empty() && placements.size()==1 && placements.front().window==geometry.window,
        "a retained shadow setting works without image pixels or any preceding render items");

    RenderCompositionCache outlineCache;
    const auto withOutline=[&](const ImageStylePreview* preview) {
        items.clear();placements.clear();
        outlineCache.append(object,display,world,screen,geometry,false,1.0f,true,true,items,placements,1,{}, {},false,preview);
        return items.empty()?std::optional<OutlineStyle>{}:items.back().outline;
    };
    const auto acceptedOutline=withOutline(nullptr);
    ImageStylePreview preview;
    const OutlineStyle first{0xdaddee,4.5},second{0xdaddee,8};
    preview.outline=ImageStylePreview::Outline{true,first};
    check(withOutline(&preview)==first && withOutline(&preview)==first && outlineCache.reuses()==1,
        "an unchanged outline preview reuses its render composition");
    preview.outline->style=second;
    check(withOutline(&preview)==second && withOutline(nullptr)==acceptedOutline,
        "outline preview updates and cancellation restore the correct cached composition");

    checkImageDetailsPreview();
    checkImageColorFill();

    std::cout<<(failures?"FAIL":"PASS")<<": render composition cache\n";
    return failures?1:0;
}
