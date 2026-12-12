// One candidate-only control. The original gate, backing control and effect
// control remain unchanged and keep their recorded failures.
#define wmain original_native_gate_entry
#include "native.cpp"
#undef wmain

namespace single_raster {
using Microsoft::WRL::ComPtr;
constexpr unsigned fullWidth=1324,fullHeight=824,padding=162,marker=0xc5;
constexpr std::uint64_t fullBytes=std::uint64_t(fullWidth)*fullHeight*4;
// Conservative nominal bound: candidate + its temporary readback + reference
// source + reference Surface + two SwapChain buffers, plus background/marker
// and capture's two frames + one readback. Driver/atlas/DWM allocations differ.
constexpr std::uint64_t planeBound=6*fullBytes+4ull*hostWidth*hostHeight*4+2500+32;
static_assert(planeBound<=32ull*1024*1024);

struct Comparison {unsigned wrong{},maximum{};json first=json::array();};
Comparison compareNative(const std::vector<std::uint8_t>& pixels,unsigned aShift,unsigned bShift) {
    Comparison result;
    for(unsigned y=144;y<256;++y)for(unsigned x=96;x<224;++x) {
        bool wrong=false;
        for(unsigned c=0;c<3;++c) {
            const unsigned a=pixels[(std::size_t(y)*hostWidth+x+aShift)*4+c];
            const unsigned b=pixels[(std::size_t(y)*hostWidth+x+bShift)*4+c];
            const auto error=a>b?a-b:b-a;result.maximum=std::max(result.maximum,error);wrong|=error>2;
        }
        if(wrong && result.first.size()<32)result.first.push_back({{"x",x},{"y",y},
            {"aB",pixels[(std::size_t(y)*hostWidth+x+aShift)*4]},
            {"bB",pixels[(std::size_t(y)*hostWidth+x+bShift)*4]}});
        result.wrong+=wrong;
    }
    return result;
}
json comparisonJson(const Comparison& value) {
    return {{"wrongPixels",value.wrong},{"maximumBgrError",value.maximum},{"firstWrong",value.first}};
}
json matrixJson(const D2D1_MATRIX_3X2_F& m) {return {m._11,m._12,m._21,m._22,m._31,m._32};}

struct Prepared {
    RectOutlineRaster raster;
    RectOutlinePixels pixels;
    D2D1_MATRIX_3X2_F parent{},surfaceReference{},swapReference{};
    RectOutlineCounters before{},retired{};
};

Prepared prepareCommonPixels(HWND window,const std::vector<std::uint8_t>& original) {
    // All app-owned native resources in this renderer die before the fixture's
    // D3D device or its capture device is created. Only CPU copies escape.
    RenderingSystem renderer;hr(renderer.initialize(window));
    constexpr double cx=160.23,cy=200.41,width=1000,height=500,ratio=.05;
    const double left=cx-width*ratio/2,top=cy-height*ratio/2;
    auto actual=RenderItem{};actual.id=77;actual.part=1;actual.outline=OutlineStyle{0x60c0ff,32};
    actual.rectMask=RectMaskDescriptor{{-500,-250,500,250},1};actual.geometry.window={0,0,640,400};
    actual.geometry.left=left;actual.geometry.top=top;actual.geometry.right=cx+width*ratio/2;
    actual.geometry.bottom=cy+height*ratio/2;actual.geometry.rotation=23.5;
    actual.geometry.pivotPixels={cx,cy};actual.filterMode=ImageFilterMode::Smooth;
    auto atlas=std::make_shared<DecodedImage>();atlas->width=fullWidth;atlas->height=fullHeight;atlas->stride=fullWidth*4;
    atlas->atlas.push_back({fullWidth,fullHeight,fullWidth*4,original});atlas->frames.push_back({0,0,0,0});
    auto surface=quad(81,atlas,160+left-padding*ratio,top-padding*ratio,fullWidth*ratio,fullHeight*ratio);
    surface.geometry.rotation=23.5;surface.geometry.pivotPixels={cx+160,cy};
    auto swap=quad(80,image(fullWidth,fullHeight,original),320+left-padding*ratio,top-padding*ratio,fullWidth*ratio,fullHeight*ratio);
    swap.geometry.rotation=23.5;swap.geometry.pivotPixels={cx+320,cy};
    const std::array<RenderItem,3> items{swap,surface,actual};hr(renderer.drawScene(items,{0,0,640,400},96));
    const auto paint=renderer.rectOutlinePaint(window,77,1);
    check(paint && paint->raster && paint->pixels,"candidate consumes actual common GPU compact pixels");
    if(!paint || !paint->raster || !paint->pixels)throw E_UNEXPECTED;
    Prepared result{*paint->raster,*paint->pixels};
    unsigned parents{},surfaces{},swaps{};
    for(const auto& view:renderer.presentationVisuals()) {
        if(view.objectId==77 && view.part==1){result.parent=view.baseTransform;++parents;}
        if(view.objectId==81){result.surfaceReference=view.baseTransform;++surfaces;}
        if(view.objectId==80){result.swapReference=view.baseTransform;++swaps;}
    }
    check(parents==1 && surfaces==1 && swaps==1,"all three original submitted parent matrices are copied without correction");
    check(renderer.opacityLoopBindings().empty() && !renderer.particleEffectActive(),"source fixture has no autonomous/native playback binding");
    if(parents!=1 || surfaces!=1 || swaps!=1)throw E_UNEXPECTED;
    result.before=renderer.rectOutlineCounters();
    hr(renderer.drawScene({}, {0,0,640,400},96));result.retired=renderer.rectOutlineCounters();
    check(result.retired.liveSurfaces==0 && result.retired.childVisuals==0,"source renderer retires all Rect native owners before device handoff");
    renderer.forgetWindow(window);
    return result;
}

class FinalDevice {
    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGIFactory2> factory_;
    ComPtr<ID2D1DeviceContext> context_;
    ComPtr<IDCompositionDevice> composition_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> root_;
public:
    unsigned surfaceCreates{},surfaceWrites{},spanBlits{},bitmapUploads{},commits{},contents{};
    explicit FinalDevice(HWND window) {
        hr(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&d3d_,nullptr,nullptr));
        ComPtr<IDXGIDevice> dxgi;hr(d3d_.As(&dxgi));ComPtr<IDXGIAdapter> adapter;hr(dxgi->GetAdapter(&adapter));
        hr(adapter->GetParent(IID_PPV_ARGS(&factory_)));
        ComPtr<ID2D1Factory1> d2dFactory;hr(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,d2dFactory.GetAddressOf()));
        ComPtr<ID2D1Device> device;hr(d2dFactory->CreateDevice(dxgi.Get(),&device));
        hr(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context_));
        context_->SetDpi(96,96);
        check(context_->GetMaximumBitmapSize()>=fullWidth && context_->GetMaximumBitmapSize()>=fullHeight,
            "candidate exact full raster fits the actual D2D device");
        if(context_->GetMaximumBitmapSize()<fullWidth || context_->GetMaximumBitmapSize()<fullHeight)throw D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
        hr(DCompositionCreateDevice(dxgi.Get(),IID_PPV_ARGS(&composition_)));
        hr(composition_->CreateTargetForHwnd(window,TRUE,&target_));
        hr(composition_->CreateVisual(&root_));hr(root_->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD));
        hr(root_->SetClip(D2D1::RectF(0,0,float(hostWidth),float(hostHeight))));
    }
    ~FinalDevice() {if(target_){target_->SetRoot(nullptr);if(composition_)composition_->Commit();}}
    ComPtr<ID2D1Bitmap1> bitmap(unsigned width,unsigned height,const std::uint8_t* bytes,unsigned stride) {
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        ComPtr<ID2D1Bitmap1> result;hr(context_->CreateBitmap(D2D1::SizeU(width,height),bytes,stride,&properties,&result));
        ++bitmapUploads;return result;
    }
    template<class Draw> ComPtr<IDCompositionSurface> surface(unsigned width,unsigned height,Draw draw,
        std::vector<std::uint8_t>* readback=nullptr) {
        if(!width || !height || width>fullWidth || height>fullHeight)throw E_INVALIDARG;
        ComPtr<IDCompositionSurface> result;hr(composition_->CreateSurface(width,height,
            DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&result));++surfaceCreates;
        ComPtr<IDXGISurface> update;POINT offset{};hr(result->BeginDraw(nullptr,IID_PPV_ARGS(&update),&offset));
        struct Finish {IDCompositionSurface* surface;ID2D1DeviceContext* context;bool done{};
            ~Finish(){context->SetTarget(nullptr);context->SetTransform(D2D1::Matrix3x2F::Identity());if(!done)surface->EndDraw();}
        } finish{result.Get(),context_.Get()};
        const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
        const auto targetProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
        ComPtr<ID2D1Bitmap1> target;hr(context_->CreateBitmapFromDxgiSurface(update.Get(),&targetProperties,&target));
        context_->SetTarget(target.Get());context_->SetDpi(96,96);
        context_->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
        context_->BeginDraw();context_->PushAxisAlignedClip(D2D1::RectF(0,0,float(width),float(height)),D2D1_ANTIALIAS_MODE_ALIASED);
        context_->Clear(D2D1::ColorF(0,0,0,0));draw(context_.Get());context_->PopAxisAlignedClip();
        hr(context_->EndDraw());context_->SetTarget(nullptr);++surfaceWrites;
        // Consume the temporary update target only before this SAME surface
        // EndDraw. A later BeginDraw is not a read of old surface contents.
        if(readback) {
            const auto size=target->GetPixelSize();
            if(offset.x<0 || offset.y<0 || std::uint64_t(offset.x)+width>size.width ||
                std::uint64_t(offset.y)+height>size.height)throw E_UNEXPECTED;
            const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
            ComPtr<ID2D1Bitmap1> cpu;hr(context_->CreateBitmap(D2D1::SizeU(width,height),nullptr,0,&properties,&cpu));
            const D2D1_RECT_U region{unsigned(offset.x),unsigned(offset.y),unsigned(offset.x)+width,unsigned(offset.y)+height};
            hr(cpu->CopyFromBitmap(nullptr,target.Get(),&region));D2D1_MAPPED_RECT mapped{};hr(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped));
            readback->resize(std::size_t(width)*height*4);
            for(unsigned y=0;y<height;++y)std::memcpy(readback->data()+std::size_t(y)*width*4,mapped.bits+std::size_t(y)*mapped.pitch,width*4);
            hr(cpu->Unmap());
        }
        const auto end=result->EndDraw();finish.done=true;hr(end);return result;
    }
    ComPtr<IDXGISwapChain1> swapChain(ID2D1Bitmap1* source) {
        DXGI_SWAP_CHAIN_DESC1 desc{};desc.Width=fullWidth;desc.Height=fullHeight;desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count=1;desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.BufferCount=2;
        desc.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;desc.Scaling=DXGI_SCALING_STRETCH;desc.AlphaMode=DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain1> result;hr(factory_->CreateSwapChainForComposition(d3d_.Get(),&desc,nullptr,&result));
        ComPtr<IDXGISurface> backbuffer;hr(result->GetBuffer(0,IID_PPV_ARGS(&backbuffer)));
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        ComPtr<ID2D1Bitmap1> target;hr(context_->CreateBitmapFromDxgiSurface(backbuffer.Get(),&properties,&target));
        context_->SetTarget(target.Get());context_->SetTransform(D2D1::Matrix3x2F::Identity());context_->BeginDraw();
        context_->Clear(D2D1::ColorF(0,0,0,0));context_->DrawBitmap(source,D2D1::RectF(0,0,float(fullWidth),float(fullHeight)),
            1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        const auto end=context_->EndDraw();context_->SetTarget(nullptr);hr(end);hr(result->Present(1,0));return result;
    }
    void attach(IUnknown* content,const D2D1_MATRIX_3X2_F& parent,const D2D1_MATRIX_3X2_F& sourceToGrid,
        unsigned width,unsigned height,bool referenceClip,bool linear=true) {
        ComPtr<IDCompositionVisual> handle,imageClip,imageVisual;
        hr(composition_->CreateVisual(&handle));hr(composition_->CreateVisual(&imageClip));hr(composition_->CreateVisual(&imageVisual));
        hr(handle->SetTransform(parent));hr(handle->SetBorderMode(DCOMPOSITION_BORDER_MODE_INHERIT));
        hr(handle->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
        hr(imageVisual->SetBitmapInterpolationMode(linear?DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:
            DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
        hr(imageVisual->SetTransform(sourceToGrid));hr(imageVisual->SetContent(content));
        // References retain the original ordinary image's two full-source
        // clips. The candidate has no child core/source-ROI clipping at all.
        if(referenceClip) {hr(handle->SetClip(D2D1::RectF(0,0,float(width),float(height))));
            hr(imageClip->SetClip(D2D1::RectF(0,0,float(width),float(height))));}
        hr(imageClip->AddVisual(imageVisual.Get(),TRUE,nullptr));hr(handle->AddVisual(imageClip.Get(),TRUE,nullptr));
        // Match renderer sibling order: null-reference FALSE adds above the
        // existing siblings, so the first opaque background stays underneath.
        hr(root_->AddVisual(handle.Get(),FALSE,nullptr));++contents;
    }
    void publish() {hr(target_->SetRoot(root_.Get()));hr(composition_->Commit());++commits;}
    void retire() {hr(target_->SetRoot(nullptr));hr(composition_->Commit());++commits;root_.Reset();}
};

void run(HWND window,const std::filesystem::path& output,const std::filesystem::path& referencePath) {
    if(std::filesystem::file_size(referencePath)!=fullBytes)throw E_INVALIDARG;
    std::ifstream input(referencePath,std::ios::binary);input.exceptions(std::ios::failbit|std::ios::badbit);
    std::vector<std::uint8_t> original(static_cast<std::size_t>(fullBytes));
    input.read(reinterpret_cast<char*>(original.data()),std::streamsize(original.size()));
    const Prepared prepared=prepareCommonPixels(window,original);
    // The returned Prepared contains values only. The source renderer's device,
    // target, surface, assets and child COM references have left their scope.
    check(prepared.raster.spec.width==1000 && prepared.raster.spec.height==500 &&
        prepared.raster.spec.dilation.radiusExact==160 && prepared.pixels.width<=25 && prepared.pixels.height<=25,
        "original strong-case dimensions/radius and compact bound are unchanged");
    const auto validAxis=[](const RectOutlineAxis& axis,std::int64_t length) {
        std::int64_t end=-std::int64_t(padding);
        for(unsigned i=0;i<axis.spanCount;++i) {const auto& span=axis.spans[i];
            if(span.destinationBegin!=end || span.destinationEnd<=end || span.sourceEnd<=span.sourceBegin ||
                span.sourceEnd>axis.compactSize)return false;end=span.destinationEnd;}
        return end==length+padding && axis.spanCount<=17 && axis.compactSize<=25;
    };
    const bool axesValid=validAxis(prepared.raster.x,1000) && validAxis(prepared.raster.y,500);
    check(axesValid,"integer spans cover exact original padded extent once without overlaps or gaps");
    if(!axesValid)throw E_UNEXPECTED;
    unsigned rawCompactMaximum{},rawCompactWrong{};
    for(unsigned y=0;y<prepared.pixels.height;++y)for(unsigned x=0;x<prepared.pixels.width;++x) {
        const auto sx=prepared.raster.x.sampleIndices[x]+padding,sy=prepared.raster.y.sampleIndices[y]+padding;bool wrong=false;
        if(sx<0 || sy<0 || sx>=fullWidth || sy>=fullHeight)throw E_UNEXPECTED;
        for(unsigned c=0;c<4;++c){const unsigned a=prepared.pixels.bgra[(y*25+x)*4+c];
            const unsigned b=original[(std::size_t(sy)*fullWidth+std::size_t(sx))*4+c];
            const auto error=a>b?a-b:b-a;rawCompactMaximum=std::max(rawCompactMaximum,error);wrong|=error>1;}
        rawCompactWrong+=wrong;
    }
    check(rawCompactWrong==0,"actual common GPU compact source equals original full GPU samples at tolerance1");
    save(output/"compact.bgra",prepared.pixels.bgra);
    FinalDevice device(window);
    auto compactSource=device.bitmap(25,25,prepared.pixels.bgra.data(),25*4);
    std::vector<std::uint8_t> candidatePixels;
    auto candidate=device.surface(fullWidth,fullHeight,[&](ID2D1DeviceContext* context) {
        for(unsigned y=0;y<prepared.raster.y.spanCount;++y)for(unsigned x=0;x<prepared.raster.x.spanCount;++x) {
            const auto& xs=prepared.raster.x.spans[x];const auto& ys=prepared.raster.y.spans[y];
            const auto dest=D2D1::RectF(float(xs.destinationBegin+padding),float(ys.destinationBegin+padding),
                float(xs.destinationEnd+padding),float(ys.destinationEnd+padding));
            const auto source=D2D1::RectF(float(xs.sourceBegin),float(ys.sourceBegin),float(xs.sourceEnd),float(ys.sourceEnd));
            context->DrawBitmap(compactSource.Get(),dest,1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,source);++device.spanBlits;
        }
    },&candidatePixels);
    unsigned fullMaximum{},fullWrong{};
    for(std::size_t i=0;i<candidatePixels.size();i+=4) {bool wrong=false;for(unsigned c=0;c<4;++c) {
        const unsigned a=candidatePixels[i+c],b=original[i+c];const auto error=a>b?a-b:b-a;
        fullMaximum=std::max(fullMaximum,error);wrong|=error>1;}fullWrong+=wrong;}
    check(candidatePixels.size()==original.size() && fullWrong==0,"candidate full GPU raster equals preserved original full GPU raster at tolerance1");
    save(output/"candidate-full.bgra",candidatePixels);
    auto referenceSource=device.bitmap(fullWidth,fullHeight,original.data(),fullWidth*4);
    auto surfaceReference=device.surface(fullWidth,fullHeight,[&](ID2D1DeviceContext* context) {
        context->DrawBitmap(referenceSource.Get(),D2D1::RectF(0,0,float(fullWidth),float(fullHeight)),1,
            D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    });
    auto swapReference=device.swapChain(referenceSource.Get());
    std::vector<std::uint8_t> black(std::size_t(hostWidth)*hostHeight*4);
    for(std::size_t i=3;i<black.size();i+=4)black[i]=255;
    auto blackSource=device.bitmap(hostWidth,hostHeight,black.data(),hostWidth*4);
    auto background=device.surface(hostWidth,hostHeight,[&](ID2D1DeviceContext* context) {
        context->DrawBitmap(blackSource.Get(),D2D1::RectF(0,0,float(hostWidth),float(hostHeight)),1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    });
    std::array<std::uint8_t,32> code{};for(unsigned bit=0;bit<8;++bit){
        for(unsigned c=0;c<3;++c)code[bit*4+c]=(marker&(1u<<bit))?255:0;code[bit*4+3]=255;}
    auto markerSource=device.bitmap(8,1,code.data(),32);
    auto label=device.surface(8,1,[&](ID2D1DeviceContext* context) {
        context->DrawBitmap(markerSource.Get(),D2D1::RectF(0,0,8,1),1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    });
    const auto identity=D2D1::Matrix3x2F::Identity();
    const auto staticSourceToGrid=D2D1::Matrix3x2F::Translation(-float(padding),-float(padding));
    device.attach(background.Get(),identity,identity,hostWidth,hostHeight,false,false);
    device.attach(swapReference.Get(),prepared.swapReference,identity,fullWidth,fullHeight,true);
    device.attach(surfaceReference.Get(),prepared.surfaceReference,identity,fullWidth,fullHeight,true);
    device.attach(candidate.Get(),prepared.parent,staticSourceToGrid,fullWidth,fullHeight,false);
    device.attach(label.Get(),D2D1::Matrix3x2F::Scale(1,4),identity,8,1,false,false);
    // This is the only capture session/frame marker. Source renderer is already
    // gone: cumulative devices=3 (serial source + fixture + capture), peak=2.
    rect_fixture::OwnedCapture capture(window);device.publish();hr(DwmFlush());
    const bool current=capture.read(marker,hostWidth,hostHeight);check(current,"candidate one-frame capture matches fresh C5 marker");
    Comparison candidateSurface,candidateSwap,surfaceSwap;unsigned opaqueWrong{};
    if(current) {
        candidateSurface=compareNative(capture.pixels,0,160);candidateSwap=compareNative(capture.pixels,0,320);
        surfaceSwap=compareNative(capture.pixels,160,320);
        for(unsigned y=144;y<256;++y)for(unsigned x=96;x<224;++x)opaqueWrong+=capture.pixels[(std::size_t(y)*hostWidth+x)*4+3]!=255;
        save(output/"three-column-frame.bgra",capture.pixels);
    }
    check(current && candidateSurface.wrong==0,"single final Surface matches unchanged Surface reference at original native tolerance2");
    check(current && candidateSwap.wrong==0,"single final Surface matches unchanged original SwapChain reference at original native tolerance2");
    check(current && surfaceSwap.wrong==0,"two unchanged full reference backings agree at native tolerance2");
    check(current && opaqueWrong==0,"native comparison remains opaque-background BGR intensity");
    const auto& p=prepared.parent;
    const auto conceptualFull=staticSourceToGrid*D2D1::Matrix3x2F(p._11,p._12,p._21,p._22,p._31,p._32);
    capture.close();device.retire();
    const auto pathBytes=referencePath.u8string();const std::string path(reinterpret_cast<const char*>(pathBytes.data()),pathBytes.size());
    json report{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},{"marker",marker},{"markerMatched",current},
        {"width",hostWidth},{"height",hostHeight},{"referencePath",path},{"referenceWidth",fullWidth},{"referenceHeight",fullHeight},
        {"referencePadding",padding},{"originalCase",{{"width",1000},{"height",500},{"percent",32},{"radius",160},
            {"ratio",.05},{"rotation",23.5},{"offset",{.23,.41}},{"opacity",1},{"nativeFilter","LINEAR"},{"guard",2}}},
        {"rawCompactMaximumError",rawCompactMaximum},{"rawCompactWrong",rawCompactWrong},
        {"candidateFullMaximumError",fullMaximum},{"candidateFullWrong",fullWrong},
        {"candidateVsSurface",comparisonJson(candidateSurface)},{"candidateVsSwapChain",comparisonJson(candidateSwap)},
        {"surfaceVsSwapChain",comparisonJson(surfaceSwap)},{"opaqueAlphaWrong",opaqueWrong},
        {"candidateParentP",matrixJson(prepared.parent)},{"candidateStaticSourceToOriginalGrid",matrixJson(staticSourceToGrid)},
        {"conceptualFullMatrix",matrixJson(conceptualFull)},{"surfaceReferenceMatrix",matrixJson(prepared.surfaceReference)},
        {"swapReferenceMatrix",matrixJson(prepared.swapReference)},
        {"sourceZeroMapsToOriginalGrid",{-162,-162}},{"parentPoseReusedBitwise",true},{"sourceRendererDestroyedBeforeFixtureDevice",true},
        {"candidateLogicalExtentExact",true},{"candidateContentCount",1},{"candidateCoreChildCount",0},
        {"sourceRectCounters",counters(prepared.before)},{"sourceRetiredCounters",counters(prepared.retired)},
        {"fixtureDeviceObservations",{{"surfaceCreates",device.surfaceCreates},{"surfaceWrites",device.surfaceWrites},
            {"integerSpanBlits",device.spanBlits},{"bitmapUploads",device.bitmapUploads},{"displayContentCount",device.contents},
            {"commitsIncludingRetire",device.commits},{"cumulativeD3DDevicesCreated",3},{"maximumSimultaneouslyLiveD3DDevices",2},
            {"finalOutputNominalBytes",fullBytes},{"conservativePlaneNominalBound",planeBound},{"nominalPlaneLimit",32ull*1024*1024},
            {"dwmDriverAtlasPhysicalBytesObserved",false}}},
        {"tolerances",{{"candidateFullRgba",1},{"nativeBgr",2}}},
        {"scope","one strong-case single-raster candidate feasibility only; no product integration/loop/normal-large/cost/regression pass; original failures remain"}};
    std::ofstream stream(output/"single-raster-control-result.json");stream.exceptions(std::ios::badbit|std::ios::failbit);stream<<report.dump(2)<<'\n';
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=3)return 2;SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);HWND window{};
    try {const std::filesystem::path output=argv[1];std::filesystem::create_directories(output);
        const auto offscreen=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"owned single raster candidate control",
            WS_POPUP|WS_VISIBLE,offscreen,GetSystemMetrics(SM_YVIRTUALSCREEN),640,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());single_raster::run(window,output,argv[2]);}
    catch(HRESULT code){++failures;std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';}
    catch(const winrt::hresult_error& e){++failures;std::cerr<<"WinRT HRESULT 0x"<<std::hex<<unsigned(e.code().value)<<std::dec<<'\n';}
    catch(const std::exception& e){++failures;std::cerr<<e.what()<<'\n';}
    if(window)DestroyWindow(window);winrt::uninit_apartment();std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
