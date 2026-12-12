#pragma once

#include "preset_package_format.hpp"
#include "native/domains/editor/object_editor_png.hpp"
#include "native/profile_transaction.hpp"
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <utility>
#include <vector>

namespace hud::preset_thumbnail {

inline constexpr auto member="thumbnail.png";
inline constexpr ULONG byteLimit=256u*1024;
inline constexpr UINT maxSide=500;

inline std::filesystem::path path(const std::filesystem::path& root,const std::string& id) {
    return root/preset_format::storageDirectory/profile_detail::path(id)/L"thumbnail.png";
}

inline std::string read(const std::filesystem::path& root,const std::string& id) {
    const auto input=path(root,id);
    profile_detail::ordinaryPath(root,input);
    std::ifstream file(profile_detail::ioPath(profileReadPath(input)),std::ios::binary);
    if (!file) return {};
    std::string bytes(byteLimit+1,'\0');
    file.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if (file.bad() || file.gcount()>byteLimit) return {};
    bytes.resize(static_cast<std::size_t>(file.gcount()));
    return bytes;
}

using Microsoft::WRL::ComPtr;

inline void check(HRESULT code) { if (FAILED(code)) throw code; }

inline ComPtr<IWICImagingFactory> factory() {
    ComPtr<IWICImagingFactory> value;
    check(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&value)));
    return value;
}

inline ComPtr<IWICBitmapSource> fit(IWICImagingFactory& factory,IWICBitmapSource& source,UINT side) {
    UINT width{},height{};
    check(source.GetSize(&width,&height));
    const auto longest=std::max(width,height);
    if (!width || !height || std::uint64_t(width)*height>64u*1024*1024) throw E_INVALIDARG;
    if (longest<=side) return ComPtr<IWICBitmapSource>(&source);
    const auto scaled=[&](UINT dimension) {
        return std::max(1u,static_cast<UINT>((std::uint64_t(dimension)*side+longest/2)/longest));
    };
    ComPtr<IWICBitmapScaler> scaler;
    check(factory.CreateBitmapScaler(&scaler));
    check(scaler->Initialize(&source,scaled(width),scaled(height),WICBitmapInterpolationModeFant));
    return scaler;
}

inline ComPtr<IWICBitmapFrameDecode> pngFrame(IWICImagingFactory& factory,std::string& bytes) {
    if (bytes.empty() || bytes.size()>byteLimit) throw E_INVALIDARG;
    ComPtr<IWICStream> stream;
    check(factory.CreateStream(&stream));
    check(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())));
    ComPtr<IWICBitmapDecoder> decoder;
    check(factory.CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder));
    GUID format{};
    UINT count{},width{},height{};
    check(decoder->GetContainerFormat(&format));
    check(decoder->GetFrameCount(&count));
    if (format!=GUID_ContainerFormatPng || count!=1) throw E_INVALIDARG;
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0,&frame));
    check(frame->GetSize(&width,&height));
    if (!width || !height || width>maxSide || height>maxSide) throw E_INVALIDARG;
    return frame;
}

inline void validate(std::string& bytes) {
    const auto wic=factory();
    const auto frame=pngFrame(*wic.Get(),bytes);
    ComPtr<IWICFormatConverter> converter;
    check(wic->CreateFormatConverter(&converter));
    check(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppBGRA,
        WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    UINT width{},height{};
    check(frame->GetSize(&width,&height));
    std::vector<BYTE> pixels(width*height*4);
    check(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(pixels.size()),pixels.data()));
}

inline std::string display(std::string bytes) {
    if (bytes.empty()) return {};
    const auto wic=factory();
    const auto frame=pngFrame(*wic.Get(),bytes);
    const auto scaled=fit(*wic.Get(),*frame.Get(),256);
    return encodeObjectEditorPng(*wic.Get(),*scaled.Get(),byteLimit+16384);
}

struct Encoded {
    std::string png;
    bool lossy{};
};

inline Encoded prepare(const std::filesystem::path& source) {
    const auto wic=factory();
    ComPtr<IWICBitmapDecoder> decoder;
    check(wic->CreateDecoderFromFilename(profile_detail::ioPath(source).c_str(),nullptr,GENERIC_READ,
        WICDecodeMetadataCacheOnDemand,&decoder));
    GUID format{};
    check(decoder->GetContainerFormat(&format));
    if (format!=GUID_ContainerFormatPng && format!=GUID_ContainerFormatJpeg &&
        format!=GUID_ContainerFormatBmp && format!=GUID_ContainerFormatGif) throw E_INVALIDARG;
    ComPtr<IWICBitmapFrameDecode> frame;
    check(decoder->GetFrame(0,&frame));
    const auto fitted=fit(*wic.Get(),*frame.Get(),maxSide);
    if (auto encoded=encodePreviewPng(*wic.Get(),*fitted.Get(),byteLimit);!encoded.empty())
        return {std::move(encoded),false};

    for (const UINT limit:{maxSide,400u,320u,256u,192u}) {
        profileCancellationPoint();
        const auto scaled=fit(*wic.Get(),*fitted.Get(),limit);
        ComPtr<IWICFormatConverter> converter;
        check(wic->CreateFormatConverter(&converter));
        check(converter->Initialize(scaled.Get(),GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
        UINT width{},height{};
        check(scaled->GetSize(&width,&height));
        const auto stride=width*4;
        std::vector<BYTE> pixels(stride*height);
        check(converter->CopyPixels(nullptr,stride,static_cast<UINT>(pixels.size()),pixels.data()));
        for (const unsigned mask:{0xfcu,0xf8u,0xf0u}) {
            profileCancellationPoint();
            for (std::size_t offset=0;offset<pixels.size();offset+=4)
                for (std::size_t channel=0;channel<3;++channel)
                    pixels[offset+channel]&=static_cast<BYTE>(mask);
            ComPtr<IWICBitmap> bitmap;
            check(wic->CreateBitmapFromMemory(width,height,GUID_WICPixelFormat32bppBGRA,stride,
                static_cast<UINT>(pixels.size()),pixels.data(),&bitmap));
            if (auto encoded=encodePreviewPng(*wic.Get(),*bitmap.Get(),byteLimit);!encoded.empty())
                return {std::move(encoded),true};
        }
    }
    throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
}

} // namespace hud::preset_thumbnail
