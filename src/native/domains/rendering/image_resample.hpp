#pragma once

#include "image_pixel_placement.hpp"
#include "image_filter.hpp"
#include "image_nine_slice_layout.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <compare>
#include <map>
#include <memory>
#include <limits>
#include <vector>

namespace hud {

inline bool smoothImageReduction(ImageFilterMode mode,const DecodedImage& image,unsigned width,unsigned height) {
    return mode==ImageFilterMode::Smooth && (width<image.width || height<image.height);
}

struct ImageSourceCrop {
    double top{},bottom{},left{},right{};
    auto operator<=>(const ImageSourceCrop&) const = default;
    bool active() const { return top!=0 || bottom!=0 || left!=0 || right!=0; }
    bool valid() const {
        return std::isfinite(top) && std::isfinite(bottom) && std::isfinite(left) && std::isfinite(right) &&
            top>=0 && bottom>=0 && left>=0 && right>=0 &&
            top<=1 && bottom<=1 && left<=1 && right<=1;
    }
};

inline void cropImageSource(const DecodedImage& image,const std::uint8_t* source,unsigned stride,
    ImageSourceCrop crop,std::vector<std::uint8_t>& output) {
    output.assign(std::size_t(image.width)*image.height*4,0);
    const auto left=image.width*crop.left,right=image.width*(1-crop.right);
    const auto top=image.height*crop.top,bottom=image.height*(1-crop.bottom);
    for (unsigned y=0;y<image.height;++y) {
        const auto coverY=std::clamp(std::min(double(y)+1,bottom)-std::max(double(y),top),0.0,1.0);
        if (coverY==0) continue;
        for (unsigned x=0;x<image.width;++x) {
            const auto coverX=std::clamp(std::min(double(x)+1,right)-std::max(double(x),left),0.0,1.0);
            const auto coverage=coverX*coverY;
            if (coverage==0) continue;
            const auto* input=source+std::size_t(y)*stride+std::size_t(x)*4;
            auto* pixel=output.data()+(std::size_t(y)*image.width+x)*4;
            if (coverage==1) std::copy_n(input,4,pixel);
            else for (unsigned channel=0;channel<4;++channel)
                pixel[channel]=static_cast<std::uint8_t>(std::lround(input[channel]*coverage));
        }
    }
}

// A half-size premultiplied pyramid amortizes the full decoded-image scan when
// an object is resized repeatedly. Entries do not keep decoded images alive;
// unused frame pyramids are evicted within a process-local CPU byte budget.
class ImageMipCache {
public:
    struct Level {
        unsigned width{},height{},stride{};
        std::vector<std::uint8_t> pixels;
    };
    struct Pyramid {
        std::vector<Level> levels;
        std::size_t bytes{};
        std::uint64_t used{};
        bool detailOnly{};
    };
    struct Selection {
        std::shared_ptr<const Pyramid> owner;
        const Level* level{};
    };
    void collectExpired() {
        std::erase_if(entries_,[](const auto& item) {return item.second.owner.expired();});
        bytes_=0;
        for (const auto& [_,entry]:entries_) for (const auto& [__,pyramid]:entry.frames)
            bytes_+=pyramid->bytes;
    }
    void discardDetail() {
        for (auto& [_,entry]:entries_) std::erase_if(entry.frames,[&](const auto& frame) {
            if (!frame.second->detailOnly) return false;
            bytes_-=frame.second->bytes;
            return true;
        });
        std::erase_if(entries_,[](const auto& entry) {return entry.second.frames.empty();});
    }
    template<class Contains> void discardInactive(Contains&& active) {
        std::erase_if(entries_,[&](const auto& entry) { return !active(entry.first); });
        collectExpired();
    }
    Selection select(const std::shared_ptr<const DecodedImage>& image,std::size_t frame,
        unsigned targetWidth,unsigned targetHeight,ImageSourceCrop crop={},bool detailOnly=false) {
        collectExpired();
        if (!image || !image->width || !image->height || !targetWidth || !targetHeight || !crop.valid()) return {};
        // Every later level is smaller than the first half-size level. If it
        // cannot supply the required 4x footprint, no mip can be selected.
        if ((std::uint64_t(image->width)+1)/2<std::uint64_t(targetWidth)*4 ||
            (std::uint64_t(image->height)+1)/2<std::uint64_t(targetHeight)*4) return {};
        // A full 2x pyramid is less than one third of the decoded frame.
        // Oversized frames keep the existing direct WIC path without a new
        // unbounded CPU owner.
        if (std::uint64_t(image->width)*image->height*4/3>budget_) return {};
        auto& entry=entries_[image.get()];
        if (entry.owner.expired()) entry=Entry{};
        entry.owner=image;
        const FrameKey key{frame,crop};
        auto found=entry.frames.find(key);
        if (found==entry.frames.end()) {
            const auto* source=image->pixels.data();
            unsigned stride=image->stride;
            if (!image->atlas.empty()) {
                if (frame>=image->frames.size()) return {};
                const auto& cell=image->frames[frame];
                if (cell.page>=image->atlas.size()) return {};
                const auto& page=image->atlas[cell.page];
                source=page.pixels.data()+std::size_t(cell.y)*page.stride+std::size_t(cell.x)*4;
                stride=page.stride;
            }
            std::vector<std::uint8_t> masked;
            if (crop.active()) {
                cropImageSource(*image,source,stride,crop,masked);
                source=masked.data();stride=image->width*4;
            }
            auto pyramid=std::make_shared<Pyramid>();
            pyramid->detailOnly=detailOnly;
            unsigned width=image->width,height=image->height;
            while (width>1 || height>1) {
                Level next;
                next.width=(width+1)/2;next.height=(height+1)/2;next.stride=next.width*4;
                next.pixels.resize(std::size_t(next.stride)*next.height);
                for (unsigned y=0;y<next.height;++y) for (unsigned x=0;x<next.width;++x) {
                    const auto x0=x*2,y0=y*2;
                    const auto countX=std::min(2u,width-x0),countY=std::min(2u,height-y0);
                    const auto samples=countX*countY;
                    auto* out=next.pixels.data()+std::size_t(y)*next.stride+x*4;
                    for (unsigned channel=0;channel<4;++channel) {
                        unsigned sum{};
                        for (unsigned dy=0;dy<countY;++dy) for (unsigned dx=0;dx<countX;++dx)
                            sum+=source[std::size_t(y0+dy)*stride+std::size_t(x0+dx)*4+channel];
                        out[channel]=static_cast<std::uint8_t>((sum+samples/2)/samples);
                    }
                }
                pyramid->bytes+=next.pixels.capacity();
                pyramid->levels.push_back(std::move(next));
                const auto& current=pyramid->levels.back();
                source=current.pixels.data();stride=current.stride;
                width=current.width;height=current.height;
            }
            pyramid->used=++tick_;
            if (pyramid->bytes<=budget_) {
                bytes_+=pyramid->bytes;
                found=entry.frames.emplace(key,pyramid).first;
                trim();
            } else return {};
        }
        auto pyramid=found->second;
        pyramid->detailOnly=pyramid->detailOnly && detailOnly;
        pyramid->used=++tick_;
        // Keep at least four input samples along each target axis. This
        // retains the thin-edge quality of direct Fant while still replacing
        // the large original with a substantially smaller WIC source.
        for (auto it=pyramid->levels.rbegin();it!=pyramid->levels.rend();++it)
            if (std::uint64_t(it->width)>=std::uint64_t(targetWidth)*4 &&
                std::uint64_t(it->height)>=std::uint64_t(targetHeight)*4)
                return {std::move(pyramid),&*it};
        return {};
    }
private:
    struct FrameKey {
        std::size_t frame{};
        ImageSourceCrop crop;
        auto operator<=>(const FrameKey&) const = default;
    };
    struct Entry {
        std::weak_ptr<const DecodedImage> owner;
        std::map<FrameKey,std::shared_ptr<Pyramid>> frames;
    };
    static constexpr std::size_t budget_=32*1024*1024;
    std::map<const DecodedImage*,Entry> entries_;
    std::size_t bytes_{};
    std::uint64_t tick_{};
    void trim() {
        while (bytes_>budget_) {
            Entry* oldestEntry{};FrameKey oldestFrame{};
            auto oldest=std::numeric_limits<std::uint64_t>::max();
            for (auto& [_,entry]:entries_) for (const auto& [frame,pyramid]:entry.frames)
                if (pyramid->used<oldest) {oldest=pyramid->used;oldestEntry=&entry;oldestFrame=frame;}
            if (!oldestEntry) break;
            bytes_-=oldestEntry->frames.at(oldestFrame)->bytes;
            oldestEntry->frames.erase(oldestFrame);
        }
    }
};

inline thread_local ImageMipCache imageMipCache;

// Retain the exact WIC source used by the displayed Smooth raster while a
// caller reads its output in bounded row stripes. CopyPixels accepts a WICRect
// so large alpha regions need not allocate the complete BGRA result.
class ImageSmoothRasterReader {
public:
    HRESULT initialize(const DecodedImage& image,std::size_t frame,unsigned width,unsigned height,
        const std::shared_ptr<const DecodedImage>* owner,ImageSourceCrop crop,bool detailOnly=false) try {
        if (!width || !height || width>static_cast<unsigned>(std::numeric_limits<int>::max()) ||
            height>static_cast<unsigned>(std::numeric_limits<int>::max()) ||
            width>std::numeric_limits<UINT>::max()/4 || !image.width || !image.height || !crop.valid())
            return E_INVALIDARG;
        const auto animated=!image.atlas.empty();
        if (animated && frame>=image.frames.size()) return E_INVALIDARG;
        const AtlasFrame cell=animated?image.frames[frame]:AtlasFrame{};
        if (animated && cell.page>=image.atlas.size()) return E_INVALIDARG;
        const auto& sourcePixels=animated?image.atlas[cell.page].pixels:image.pixels;
        const auto sourceStride=animated?image.atlas[cell.page].stride:image.stride;
        const auto offset=std::size_t(cell.y)*sourceStride+std::size_t(cell.x)*4;
        if (!sourceStride || std::uint64_t(sourceStride)<std::uint64_t(image.width)*4 ||
            offset>sourcePixels.size() ||
            std::uint64_t(image.height-1)*sourceStride+std::uint64_t(image.width)*4>sourcePixels.size()-offset)
            return E_INVALIDARG;
        const auto* source=sourcePixels.data()+offset;
        mip_=owner?imageMipCache.select(*owner,frame,width,height,crop,detailOnly):ImageMipCache::Selection{};
        if (mip_.level) source=mip_.level->pixels.data();
        else if (crop.active()) {
            cropImageSource(image,source,sourceStride,crop,framePixels_);
            source=framePixels_.data();
        } else if (animated) {
            framePixels_.resize(std::size_t(image.width)*image.height*4);
            for (unsigned y=0;y<image.height;++y)
                std::copy_n(source+std::size_t(y)*sourceStride,std::size_t(image.width)*4,
                    framePixels_.data()+std::size_t(y)*image.width*4);
            source=framePixels_.data();
        }
        const auto sourceWidth=mip_.level?mip_.level->width:image.width;
        const auto sourceHeight=mip_.level?mip_.level->height:image.height;
        const auto stride=mip_.level?mip_.level->stride:(animated || crop.active()?image.width*4:sourceStride);
        const auto sourceBytes=mip_.level?mip_.level->pixels.size():
            (animated || crop.active()?framePixels_.size():sourcePixels.size());
        if (sourceBytes>std::numeric_limits<UINT>::max()) return E_INVALIDARG;
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;
        auto hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        hr=factory->CreateBitmapFromMemory(sourceWidth,sourceHeight,GUID_WICPixelFormat32bppPBGRA,
            stride,static_cast<UINT>(sourceBytes),const_cast<BYTE*>(source),&bitmap_);
        if (FAILED(hr)) return hr;
        hr=factory->CreateBitmapScaler(&scaler_);
        if (FAILED(hr)) return hr;
        hr=scaler_->Initialize(bitmap_.Get(),width,height,WICBitmapInterpolationModeFant);
        if (FAILED(hr)) return hr;
        WICPixelFormatGUID format{};
        hr=scaler_->GetPixelFormat(&format);
        if (FAILED(hr)) return hr;
        if (IsEqualGUID(format,GUID_WICPixelFormat32bppPBGRA)) output_=scaler_;
        else {
            hr=factory->CreateFormatConverter(&converter_);
            if (FAILED(hr)) return hr;
            hr=converter_->Initialize(scaler_.Get(),GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
            if (FAILED(hr)) return hr;
            output_=converter_;
        }
        width_=width;height_=height;
        return S_OK;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }

    HRESULT copyRows(unsigned y,unsigned count,std::uint8_t* destination,std::size_t capacity) const {
        if (!output_ || !destination || !count || y>=height_ || count>height_-y ||
            std::uint64_t(width_)*count*4>capacity ||
            std::uint64_t(width_)*count*4>std::numeric_limits<UINT>::max()) return E_INVALIDARG;
        WICRect rect{0,static_cast<int>(y),static_cast<int>(width_),static_cast<int>(count)};
        return output_->CopyPixels(&rect,width_*4,static_cast<UINT>(std::uint64_t(width_)*count*4),destination);
    }
private:
    unsigned width_{},height_{};
    ImageMipCache::Selection mip_;
    std::vector<std::uint8_t> framePixels_;
    Microsoft::WRL::ComPtr<IWICBitmap> bitmap_;
    Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler_;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter_;
    Microsoft::WRL::ComPtr<IWICBitmapSource> output_;
};

// The decoded source is already premultiplied BGRA. WIC Fant integrates the
// source footprint before reducing it, so transparent edges keep premultiplied
// colour and the output can be used by both D2D and the native alpha region.
inline HRESULT imageRasterPixels(const DecodedImage& image,std::size_t frame,
    unsigned width,unsigned height,float scaleX,float scaleY,ImageFilterMode mode,
    std::vector<std::uint8_t>& output,
    const std::shared_ptr<const DecodedImage>* owner=nullptr,
    double cropTop=0,double cropBottom=0,double cropLeft=0,double cropRight=0,bool detailOnly=false) try {
    if (!width || !height || !image.width || !image.height ||
        width>std::numeric_limits<UINT>::max()/4 ||
        std::uint64_t(width)*height*4>std::numeric_limits<UINT>::max()) return E_INVALIDARG;
    const auto bytes=std::size_t(width)*height*4;
    output.assign(bytes,0);
    const auto animated=!image.atlas.empty();
    if (animated && frame>=image.frames.size()) return E_INVALIDARG;
    const AtlasFrame cell=animated?image.frames[frame]:AtlasFrame{};
    if (animated && cell.page>=image.atlas.size()) return E_INVALIDARG;
    const auto& sourcePixels=animated?image.atlas[cell.page].pixels:image.pixels;
    const auto sourceStride=animated?image.atlas[cell.page].stride:image.stride;
    const auto offset=std::size_t(cell.y)*sourceStride+std::size_t(cell.x)*4;
    if (!sourceStride || sourceStride<image.width*4 || offset>sourcePixels.size() ||
        std::uint64_t(image.height-1)*sourceStride+image.width*4>sourcePixels.size()-offset) return E_INVALIDARG;
    const auto* source=sourcePixels.data()+offset;
    if (!smoothImageReduction(mode,image,width,height)) {
        std::vector<unsigned> columns(width),rows(height);
        for (unsigned x=0;x<width;++x) columns[x]=imageRasterSource(x,scaleX,image.width);
        for (unsigned y=0;y<height;++y) rows[y]=imageRasterSource(y,scaleY,image.height);
        for (unsigned y=0;y<height;++y) if (rows[y]<image.height)
            for (unsigned x=0;x<width;++x) if (columns[x]<image.width)
                std::copy_n(source+std::size_t(rows[y])*sourceStride+std::size_t(columns[x])*4,4,
                    output.data()+(std::size_t(y)*width+x)*4);
        return S_OK;
    }

    ImageSmoothRasterReader reader;
    const auto hr=reader.initialize(image,frame,width,height,owner,
        {cropTop,cropBottom,cropLeft,cropRight},detailOnly);
    if (FAILED(hr)) return hr;
    return reader.copyRows(0,height,output.data(),output.size());
} catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
}

// Rasterize the complete nine-patch only for bounded outline, shadow and
// filtered output. Ordinary large panels retain the source GPU asset and nine
// clipped composition visuals instead of allocating an enlarged bitmap.
inline HRESULT imageNineSliceRasterPixels(const DecodedImage& image,
    const ImageNineSliceLayout& layout,unsigned width,unsigned height,
    ImageFilterMode mode,std::vector<std::uint8_t>& output) try {
    if (!image.atlas.empty() || !width || !height || width>std::numeric_limits<UINT>::max()/4 ||
        std::uint64_t(width)*height*4>std::numeric_limits<UINT>::max()) return E_INVALIDARG;
    const auto sourceStride=image.stride;
    if (!sourceStride || std::uint64_t(sourceStride)<std::uint64_t(image.width)*4 ||
        std::uint64_t(image.height-1)*sourceStride+std::uint64_t(image.width)*4>image.pixels.size())
        return E_INVALIDARG;
    const auto* source=image.pixels.data();
    output.assign(std::size_t(width)*height*4,0);
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmap> bitmap;
    if (mode==ImageFilterMode::Smooth) {
        if (image.pixels.size()>std::numeric_limits<UINT>::max()) return E_INVALIDARG;
        auto hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        hr=factory->CreateBitmapFromMemory(image.width,image.height,GUID_WICPixelFormat32bppPBGRA,
            sourceStride,static_cast<UINT>(image.pixels.size()),const_cast<BYTE*>(source),&bitmap);
        if (FAILED(hr)) return hr;
    }
    for (unsigned row=0;row<3;++row) for (unsigned column=0;column<3;++column) {
        const auto sx=static_cast<unsigned>(layout.x.source[column]);
        const auto sy=static_cast<unsigned>(layout.y.source[row]);
        const auto sw=static_cast<unsigned>(layout.x.source[column+1]-layout.x.source[column]);
        const auto sh=static_cast<unsigned>(layout.y.source[row+1]-layout.y.source[row]);
        const auto dx=static_cast<unsigned>(layout.x.destination[column]);
        const auto dy=static_cast<unsigned>(layout.y.destination[row]);
        const auto dw=static_cast<unsigned>(layout.x.destination[column+1]-layout.x.destination[column]);
        const auto dh=static_cast<unsigned>(layout.y.destination[row+1]-layout.y.destination[row]);
        if (!sw || !sh || !dw || !dh) continue;
        if (mode==ImageFilterMode::Smooth) {
            ComPtr<IWICBitmapClipper> clipper;
            ComPtr<IWICBitmapScaler> scaler;
            auto hr=factory->CreateBitmapClipper(&clipper);if (FAILED(hr)) return hr;
            WICRect sourceRect{int(sx),int(sy),int(sw),int(sh)};
            hr=clipper->Initialize(bitmap.Get(),&sourceRect);if (FAILED(hr)) return hr;
            hr=factory->CreateBitmapScaler(&scaler);if (FAILED(hr)) return hr;
            hr=scaler->Initialize(clipper.Get(),dw,dh,
                dw<sw || dh<sh?WICBitmapInterpolationModeFant:WICBitmapInterpolationModeLinear);
            if (FAILED(hr)) return hr;
            WICPixelFormatGUID pixelFormat{};
            hr=scaler->GetPixelFormat(&pixelFormat);if (FAILED(hr)) return hr;
            ComPtr<IWICBitmapSource> scaled=scaler;
            ComPtr<IWICFormatConverter> converter;
            if (!IsEqualGUID(pixelFormat,GUID_WICPixelFormat32bppPBGRA)) {
                hr=factory->CreateFormatConverter(&converter);if (FAILED(hr)) return hr;
                hr=converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,
                    WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
                if (FAILED(hr)) return hr;
                scaled=converter;
            }
            std::vector<std::uint8_t> patch(std::size_t(dw)*dh*4);
            hr=scaled->CopyPixels(nullptr,dw*4,static_cast<UINT>(patch.size()),patch.data());
            if (FAILED(hr)) return hr;
            for (unsigned y=0;y<dh;++y)
                std::copy_n(patch.data()+std::size_t(y)*dw*4,std::size_t(dw)*4,
                    output.data()+(std::size_t(dy+y)*width+dx)*4);
        } else {
            for (unsigned y=0;y<dh;++y) {
                const auto sourceY=sy+std::min(sh-1,unsigned((std::uint64_t(y)*sh)/dh));
                for (unsigned x=0;x<dw;++x) {
                    const auto sourceX=sx+std::min(sw-1,unsigned((std::uint64_t(x)*sw)/dw));
                    std::copy_n(source+std::size_t(sourceY)*sourceStride+std::size_t(sourceX)*4,4,
                        output.data()+(std::size_t(dy+y)*width+dx+x)*4);
                }
            }
        }
    }
    return S_OK;
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }

inline HRESULT imageNineSliceRasterPixels(const DecodedImage& image,
    const ImageNineSlice& slice,unsigned width,unsigned height,double borderScale,
    ImageFilterMode mode,std::vector<std::uint8_t>& output) {
    const auto layout=imageNineSliceLayout(slice,image.width,image.height,width,height,borderScale,borderScale);
    return layout?imageNineSliceRasterPixels(image,*layout,width,height,mode,output):E_INVALIDARG;
}

} // namespace hud
