#pragma once
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <d3d11.h>
#include <condition_variable>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>
#include <cstring>

namespace rect_fixture {
class OwnedCapture {
    using Frame=winrt::Windows::Graphics::Capture::Direct3D11CaptureFrame;
    using Pool=winrt::Windows::Graphics::Capture::Direct3D11CaptureFramePool;
    using Item=winrt::Windows::Graphics::Capture::GraphicsCaptureItem;
    struct State {std::mutex mutex;std::condition_variable wake;Frame frame{nullptr};bool closed{};HRESULT error{S_OK};};
    std::shared_ptr<State> state_=std::make_shared<State>();
    winrt::com_ptr<ID3D11Device> device_;winrt::com_ptr<ID3D11DeviceContext> context_;
    Pool pool_{nullptr};winrt::Windows::Graphics::Capture::GraphicsCaptureSession session_{nullptr};
    winrt::event_token token_{};bool subscribed_{};
public:
    unsigned width{},height{};std::vector<std::uint8_t> pixels;
    explicit OwnedCapture(HWND window) {
        try {
            DWORD owner{};GetWindowThreadProcessId(window,&owner);if(owner!=GetCurrentProcessId())throw E_ACCESSDENIED;
            winrt::check_hresult(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr,0,D3D11_SDK_VERSION,device_.put(),nullptr,context_.put()));
            auto dxgi=device_.as<IDXGIDevice>();winrt::com_ptr<IInspectable> inspectable;
            winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(),inspectable.put()));
            auto direct=inspectable.as<winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice>();
            auto interop=winrt::get_activation_factory<Item,IGraphicsCaptureItemInterop>();Item item{nullptr};
            winrt::check_hresult(interop->CreateForWindow(window,winrt::guid_of<Item>(),winrt::put_abi(item)));
            pool_=Pool::CreateFreeThreaded(direct,winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,2,item.Size());
            const std::weak_ptr<State> weak=state_;
            token_=pool_.FrameArrived([weak](const Pool& sender,const winrt::Windows::Foundation::IInspectable&) {
                if (auto state=weak.lock()) try {
                    auto frame=sender.TryGetNextFrame();if(!frame)return;
                    std::lock_guard lock(state->mutex);if(state->closed){frame.Close();return;}
                    if(state->frame)state->frame.Close();state->frame=std::move(frame);state->wake.notify_one();
                } catch(const winrt::hresult_error& e) {std::lock_guard lock(state->mutex);state->error=e.code().value;state->wake.notify_one();}
                  catch(...) {std::lock_guard lock(state->mutex);state->error=E_FAIL;state->wake.notify_one();}
            });
            subscribed_=true;session_=pool_.CreateCaptureSession(item);session_.IsCursorCaptureEnabled(false);session_.StartCapture();
        } catch(...) {close();throw;}
    }
    ~OwnedCapture() {close();}
    void close() noexcept {
        try {std::lock_guard lock(state_->mutex);state_->closed=true;if(state_->frame){state_->frame.Close();state_->frame=nullptr;}}catch(...){}
        try {if(pool_ && subscribed_)pool_.FrameArrived(token_);}catch(...){}
        try {if(session_)session_.Close();}catch(...){}
        try {if(pool_)pool_.Close();}catch(...){}
    }
    bool read(unsigned marker,unsigned expectedWidth,unsigned expectedHeight) {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(4);
        while(std::chrono::steady_clock::now()<deadline) {
            Frame frame{nullptr};
            {std::unique_lock lock(state_->mutex);
                if(!state_->wake.wait_until(lock,deadline,[&]{return state_->closed || FAILED(state_->error) || bool(state_->frame);}))return false;
                if(state_->closed)return false;winrt::check_hresult(state_->error);frame=std::move(state_->frame);state_->frame=nullptr;}
            struct Release {Frame& f;~Release(){try{if(f)f.Close();}catch(...){}}} release{frame};
            auto access=frame.Surface().as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
            winrt::com_ptr<ID3D11Texture2D> texture;winrt::check_hresult(access->GetInterface(__uuidof(ID3D11Texture2D),texture.put_void()));
            D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.MiscFlags=0;
            winrt::com_ptr<ID3D11Texture2D> staging;winrt::check_hresult(device_->CreateTexture2D(&d,nullptr,staging.put()));context_->CopyResource(staging.get(),texture.get());
            D3D11_MAPPED_SUBRESOURCE mapped{};winrt::check_hresult(context_->Map(staging.get(),0,D3D11_MAP_READ,0,&mapped));
            const auto size=frame.ContentSize();width=unsigned(size.Width);height=unsigned(size.Height);pixels.resize(std::size_t(width)*height*4);
            for(unsigned y=0;y<height;++y)std::memcpy(pixels.data()+std::size_t(y)*width*4,static_cast<const BYTE*>(mapped.pData)+std::size_t(y)*mapped.RowPitch,width*4);
            context_->Unmap(staging.get(),0);
            if(width!=expectedWidth || height!=expectedHeight)continue;
            bool current=true;
            for(unsigned bit=0;bit<8;++bit){const auto actual=pixels[(2*width+bit)*4];current&=(marker&(1u<<bit))?actual>=240:actual<=15;}
            if(current)return true;
        }
        return false;
    }
};
}
