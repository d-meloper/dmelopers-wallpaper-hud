#pragma once
#include <wincodec.h>
#include <wrl/client.h>
#include <string>

namespace hud {
inline std::string encodePreviewPng(IWICImagingFactory& factory,IWICBitmapSource& source,
    ULONG maxBytes) {
    using Microsoft::WRL::ComPtr;
    const auto checked=[](HRESULT hr) { if (FAILED(hr)) throw hr; };
    ComPtr<IWICFormatConverter> converter;
    checked(factory.CreateFormatConverter(&converter));
    checked(converter->Initialize(&source,GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    ComPtr<IStream> stream;
    checked(CreateStreamOnHGlobal(nullptr,TRUE,&stream));
    ComPtr<IWICBitmapEncoder> encoder;
    checked(factory.CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    checked(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    checked(encoder->CreateNewFrame(&frame,nullptr));
    checked(frame->Initialize(nullptr));
    checked(frame->WriteSource(converter.Get(),nullptr));
    checked(frame->Commit());
    checked(encoder->Commit());
    STATSTG stat{};
    checked(stream->Stat(&stat,STATFLAG_NONAME));
    if (!stat.cbSize.QuadPart || stat.cbSize.QuadPart>maxBytes) return {};
    std::string bytes(static_cast<std::size_t>(stat.cbSize.QuadPart),'\0');
    LARGE_INTEGER start{};
    checked(stream->Seek(start,STREAM_SEEK_SET,nullptr));
    ULONG read{};
    checked(stream->Read(bytes.data(),static_cast<ULONG>(bytes.size()),&read));
    if (read!=bytes.size()) return {};
    return bytes;
}

inline std::string encodeObjectEditorPng(IWICImagingFactory& factory,IWICBitmapSource& source,ULONG maxBytes) {
    const auto bytes=encodePreviewPng(factory,source,maxBytes);
    if (bytes.empty()) return {};
    static constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string data="data:image/png;base64,";
    data.reserve(data.size()+(bytes.size()+2)/3*4);
    for (std::size_t i=0;i<bytes.size();i+=3) {
        unsigned value=static_cast<unsigned char>(bytes[i])<<16;
        if (i+1<bytes.size()) value|=static_cast<unsigned char>(bytes[i+1])<<8;
        if (i+2<bytes.size()) value|=static_cast<unsigned char>(bytes[i+2]);
        data+=alphabet[(value>>18)&63];
        data+=alphabet[(value>>12)&63];
        data+=i+1<bytes.size()?alphabet[(value>>6)&63]:'=';
        data+=i+2<bytes.size()?alphabet[value&63]:'=';
    }
    return data;
}
}
