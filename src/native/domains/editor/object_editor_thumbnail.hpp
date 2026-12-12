#pragma once
#include "native/domains/rendering/decoded_image.hpp"
#include "native/domains/rendering/image_resample.hpp"
#include "object_editor_png.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <list>
#include <string>
#include <utility>

namespace hud {
// Scene pixels stay scene-owned. Only small encoded frames are retained here.
class ObjectEditorThumbnail {
public:
    void clear() { image_.reset(); frames_.clear(); bytes_=0; token_.clear(); factory_.Reset(); }
    const std::string& get(const std::shared_ptr<const DecodedImage>& image) {
        if (!image) {clear();return empty_;}
        if (!matches(image)) {
            clear(); image_=image;
            if (++generation_==0) ++generation_;
            token_=std::to_string(generation_);
        }
        return frame(0);
    }
    bool matches(const std::shared_ptr<const DecodedImage>& image) const { return image && image_.lock()==image; }
    const std::string& token() const { return token_; }
    const std::string& frame(std::size_t index) {
        const auto image=image_.lock();
        if (!image) {clear();return empty_;}
        const auto found=std::find_if(frames_.begin(),frames_.end(),[&](const Entry& entry){return entry.index==index;});
        if (found!=frames_.end()) {frames_.splice(frames_.begin(),frames_,found);return frames_.front().data;}
        auto data=encode(*image,index);
        const auto cost=data.capacity();
        if (cost>maxBytes) return empty_;
        while (!frames_.empty() && (frames_.size()>=maxFrames || bytes_+cost>maxBytes)) {
            bytes_-=frames_.back().data.capacity(); frames_.pop_back();
        }
        frames_.push_front({index,std::move(data)}); bytes_+=frames_.front().data.capacity();
        return frames_.front().data;
    }
private:
    struct Entry { std::size_t index; std::string data; };
    static constexpr std::size_t maxFrames=16,maxBytes=4*1024*1024;
    std::string encode(const DecodedImage& image,std::size_t index) try {
        using Microsoft::WRL::ComPtr;
        const auto checked=[](HRESULT hr) { if (FAILED(hr)) throw hr; };
        if (!image.width || !image.height) return {};
        if (!factory_) checked(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory_)));
        const double scale=std::min(1.0,192.0/std::max(image.width,image.height));
        const auto width=std::max(1u,static_cast<unsigned>(std::lround(image.width*scale)));
        const auto height=std::max(1u,static_cast<unsigned>(std::lround(image.height*scale)));
        std::vector<std::uint8_t> scaledPixels;
        const auto gif=!image.atlas.empty();
        if (gif) checked(imageRasterPixels(image,index,width,height,
            static_cast<float>(width)/image.width,static_cast<float>(height)/image.height,ImageFilterMode::Nearest,scaledPixels));
        else if (index) return {};
        const auto& pixels=gif?scaledPixels:image.pixels;
        const auto sourceWidth=gif?width:image.width,sourceHeight=gif?height:image.height;
        const auto stride=gif?width*4:image.stride;
        if (!stride || pixels.size()<std::size_t(sourceHeight-1)*stride+std::size_t(sourceWidth)*4 || pixels.size()>UINT_MAX) return {};
        ComPtr<IWICBitmap> bitmap;
        checked(factory_->CreateBitmapFromMemory(sourceWidth,sourceHeight,GUID_WICPixelFormat32bppPBGRA,
            stride,static_cast<UINT>(pixels.size()),const_cast<BYTE*>(pixels.data()),&bitmap));
        ComPtr<IWICBitmapSource> source=bitmap;
        ComPtr<IWICBitmapScaler> scaler;
        if (!gif) {
            checked(factory_->CreateBitmapScaler(&scaler));
            checked(scaler->Initialize(bitmap.Get(),width,height,WICBitmapInterpolationModeFant)); source=scaler;
        }
        return encodeObjectEditorPng(*factory_.Get(),*source.Get(),256*1024);
    } catch (...) { return {}; }
    std::weak_ptr<const DecodedImage> image_;
    std::list<Entry> frames_;
    std::size_t bytes_{};
    std::uint64_t generation_{};
    std::string token_,empty_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory_;
};
}
