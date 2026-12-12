#pragma once

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <climits>

namespace hud::setup {

class SetupArtwork {
public:
    enum class Placement { sidebar, header };

    SetupArtwork() = default;
    SetupArtwork(const SetupArtwork&) = delete;
    SetupArtwork& operator=(const SetupArtwork&) = delete;
    ~SetupArtwork() {
        replace(sidebar_, nullptr, 0);
        replace(header_, nullptr, 0);
        if (fallback_) DestroyIcon(fallback_);
    }

    void resize(HINSTANCE instance, UINT dpi) {
        const int sidebarSize = MulDiv(88, static_cast<int>(dpi), 96);
        const int headerSize = MulDiv(36, static_cast<int>(dpi), 96);
        const HRSRC resource = FindResourceW(instance, L"HUD_SETUP_ARTWORK", RT_RCDATA);
        const HGLOBAL loaded = resource ? LoadResource(instance, resource) : nullptr;
        auto* bytes = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;

        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> source;
        if (bytes &&
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(bytes, SizeofResource(instance, resource))) &&
            SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) &&
            SUCCEEDED(factory->CreateFormatConverter(&source)) &&
            SUCCEEDED(source->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                         nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            replace(sidebar_, rasterize(*factory.Get(), *source.Get(), sidebarSize), sidebarSize);
            replace(header_, rasterize(*factory.Get(), *source.Get(), headerSize), headerSize);
        } else {
            replace(sidebar_, nullptr, sidebarSize);
            replace(header_, nullptr, headerSize);
        }
        if ((!sidebar_.bitmap || !header_.bitmap) && !fallback_)
            fallback_ = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR));
    }

    int sidebarSize() const { return sidebar_.size; }

    void draw(HDC target, Placement placement, int x, int y) const {
        const auto& frame = placement == Placement::sidebar ? sidebar_ : header_;
        const int size = frame.size;
        if (frame.bitmap) {
            if (const HDC source = CreateCompatibleDC(target)) {
                bool drawn = false;
                if (const HGDIOBJ previous = SelectObject(source, frame.bitmap); previous && previous != HGDI_ERROR) {
                    drawn = AlphaBlend(target, x, y, size, size, source, 0, 0, size, size,
                                       {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA}) != FALSE;
                    SelectObject(source, previous);
                }
                DeleteDC(source);
                if (drawn) return;
            }
        }
        if (fallback_ && size > 0) DrawIconEx(target, x, y, fallback_, size, size, 0, nullptr, DI_NORMAL);
    }

private:
    struct Frame {
        HBITMAP bitmap = nullptr;
        int size = 0;
    };
    Frame sidebar_, header_;
    HICON fallback_ = nullptr;

    static void replace(Frame& frame, HBITMAP bitmap, int size) {
        if (frame.bitmap) DeleteObject(frame.bitmap);
        frame = {bitmap, size};
    }

    static HBITMAP rasterize(IWICImagingFactory& factory, IWICBitmapSource& source, int size) {
        if (size <= 0) return nullptr;
        const auto side = static_cast<UINT>(size);
        if (side > (UINT_MAX / 4u) / side) return nullptr;
        const UINT stride = side * 4u;
        Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
        // Filter the premultiplied pixels, then composite at the exact display size.
        if (FAILED(factory.CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(&source, side, side, WICBitmapInterpolationModeHighQualityCubic))) return nullptr;

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = size;
        info.bmiHeader.biHeight = -size;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* pixels = nullptr;
        const HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bitmap) return nullptr;
        if (SUCCEEDED(scaler->CopyPixels(nullptr, stride, stride * side, static_cast<BYTE*>(pixels)))) return bitmap;
        DeleteObject(bitmap);
        return nullptr;
    }
};

} // namespace hud::setup
