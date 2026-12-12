#pragma once
#include "reference.hpp"
#include <d3d11.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <wrl/client.h>
#include <vector>
#include <cstring>

namespace rect_reference {
inline void succeeded(HRESULT value) { if (FAILED(value)) throw value; }
struct Pixels { unsigned width{},height{},padding{};std::vector<std::uint8_t> bytes; };
// Full, uncompressed Q8 source + the established GPU morphology recipe. It
// does not call the new Rect helper or consume its compact planes/cuts.
class GpuReference {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D11Device> d3d_;
    Ptr<ID2D1DeviceContext> context_;
public:
    GpuReference() {
        succeeded(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,nullptr,0,D3D11_SDK_VERSION,&d3d_,nullptr,nullptr));
        Ptr<IDXGIDevice> dxgi;succeeded(d3d_.As(&dxgi));
        Ptr<ID2D1Factory1> factory;succeeded(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
            __uuidof(ID2D1Factory1),nullptr,reinterpret_cast<void**>(factory.GetAddressOf())));
        Ptr<ID2D1Device> device;succeeded(factory->CreateDevice(dxgi.Get(),&device));
        succeeded(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context_));
        context_->SetDpi(96,96);
    }
    Pixels draw(const Box& box,double radius,std::uint32_t rgb) {
        const unsigned rw=unsigned(std::ceil(box.right)),rh=unsigned(std::ceil(box.bottom));
        const auto n=unsigned(std::floor(radius));const auto f=float(radius-double(n));
        const unsigned padding=unsigned(std::ceil(radius))+2,w=rw+padding*2,h=rh+padding*2;
        if (!rw || !rh || w>context_->GetMaximumBitmapSize() || h>context_->GetMaximumBitmapSize())
            throw HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);
        std::vector<std::uint8_t> input(std::size_t(rw)*rh*4);
        for (unsigned y=0;y<rh;++y) for (unsigned x=0;x<rw;++x) {
            const auto a=pixel(box,x,y);
            for (unsigned c=0;c<4;++c) input[(std::size_t(y)*rw+x)*4+c]=a;
        }
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        Ptr<ID2D1Bitmap1> source;succeeded(context_->CreateBitmap(D2D1::SizeU(rw,rh),input.data(),rw*4,&properties,&source));
        Ptr<ID2D1Image> lower;succeeded(source.As(&lower));
        for (auto remaining=n;remaining;) {
            const auto step=std::min(remaining,49u);remaining-=step;
            Ptr<ID2D1Effect> next;succeeded(context_->CreateEffect(CLSID_D2D1Morphology,&next));
            next->SetInput(0,lower.Get());
            succeeded(next->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
            succeeded(next->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,step*2+1));
            succeeded(next->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,step*2+1));
            next->GetOutput(&lower);
        }
        Ptr<ID2D1Image> dilated=lower;
        if (f>0) {
            Ptr<ID2D1Effect> upper;succeeded(context_->CreateEffect(CLSID_D2D1Morphology,&upper));upper->SetInput(0,lower.Get());
            succeeded(upper->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
            succeeded(upper->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,3u));
            succeeded(upper->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,3u));
            Ptr<ID2D1Effect> blend;succeeded(context_->CreateEffect(CLSID_D2D1ArithmeticComposite,&blend));
            blend->SetInput(0,lower.Get());blend->SetInputEffect(1,upper.Get());
            succeeded(blend->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,D2D1::Vector4F(0,1-f,f,0)));
            succeeded(blend->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT,TRUE));blend->GetOutput(&dilated);
        }
        Ptr<ID2D1Effect> ring;succeeded(context_->CreateEffect(CLSID_D2D1ArithmeticComposite,&ring));
        ring->SetInput(0,dilated.Get());ring->SetInput(1,source.Get());
        succeeded(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,D2D1::Vector4F(0,1,-1,0)));
        succeeded(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT,TRUE));
        Ptr<ID2D1Effect> color;succeeded(context_->CreateEffect(CLSID_D2D1ColorMatrix,&color));color->SetInputEffect(0,ring.Get());
        const auto matrix=D2D1::Matrix5x4F(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,
            float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255,0);
        succeeded(color->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,matrix));
        Ptr<ID2D1Bitmap1> target;
        const auto targetProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        succeeded(context_->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,&targetProperties,&target));
        context_->SetTarget(target.Get());context_->SetTransform(D2D1::Matrix3x2F::Translation(float(padding),float(padding)));
        context_->BeginDraw();context_->Clear(D2D1::ColorF(0,0,0,0));context_->DrawImage(color.Get());
        const auto completed=context_->EndDraw();context_->SetTarget(nullptr);context_->SetTransform(D2D1::Matrix3x2F::Identity());succeeded(completed);
        const auto readProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        Ptr<ID2D1Bitmap1> readable;succeeded(context_->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,&readProperties,&readable));
        succeeded(readable->CopyFromBitmap(nullptr,target.Get(),nullptr));D2D1_MAPPED_RECT mapped{};succeeded(readable->Map(D2D1_MAP_OPTIONS_READ,&mapped));
        Pixels result{w,h,padding,std::vector<std::uint8_t>(std::size_t(w)*h*4)};
        for (unsigned y=0;y<h;++y) std::memcpy(result.bytes.data()+std::size_t(y)*w*4,mapped.bits+std::size_t(y)*mapped.pitch,w*4);
        succeeded(readable->Unmap());return result;
    }
};
}
