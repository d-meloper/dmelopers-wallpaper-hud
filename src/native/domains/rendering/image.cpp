#include "native/image.hpp"
#include "text_runtime.hpp"
#include "native/image_assets.hpp"
#include "native/domains/assets/asset_resource_paths.hpp"
#include "native/audio_assets.hpp"
#include "native/logging_system.hpp"
#include "native/profile_transaction.hpp"
#include "native/particle_clip_cache.hpp"
#include <filesystem>
#include <map>
#include <array>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <bcrypt.h>

#include <wincodec.h>
#include <wrl/client.h>
#include <iomanip>
#include <limits>
#include <sstream>

namespace hud {
using Microsoft::WRL::ComPtr;

std::wstring hresultText(HRESULT result) {
    std::wostringstream out;
    out << L"HRESULT 0x" << std::hex << std::uppercase << std::setw(8)
        << std::setfill(L'0') << static_cast<unsigned long>(result);
    return out.str();
}

namespace {
void checked(HRESULT result) { if (FAILED(result)) throw result; }
constexpr std::uint64_t maxAssetBytes = 512ull * 1024 * 1024;
constexpr std::uint64_t maxLiveBytes = 1024ull * 1024 * 1024;

void canceled(std::stop_token stop) {
    if (stop.stop_requested()) throw std::wstring(L"이미지 읽기를 취소했습니다.");
}

unsigned metadata(IWICMetadataQueryReader* reader, const wchar_t* key, unsigned fallback = 0) {
    PROPVARIANT value{};
    unsigned result = fallback;
    if (reader && SUCCEEDED(reader->GetMetadataByName(key, &value))) {
        if (value.vt == VT_UI1) result = value.bVal;
        else if (value.vt == VT_UI2) result = value.uiVal;
        else if (value.vt == VT_UI4) result = value.ulVal;
        else if (value.vt == VT_BOOL) result = value.boolVal != VARIANT_FALSE;
    }
    PropVariantClear(&value);
    return result;
}

std::vector<std::uint8_t> metadataBytes(IWICMetadataQueryReader* reader, const wchar_t* key) {
    PROPVARIANT value{};
    std::vector<std::uint8_t> result;
    if (reader && SUCCEEDED(reader->GetMetadataByName(key, &value)) &&
        value.vt == (VT_VECTOR | VT_UI1) && value.caub.cElems)
        result.assign(value.caub.pElems, value.caub.pElems + value.caub.cElems);
    PropVariantClear(&value);
    return result;
}

void readPixels(IWICImagingFactory* factory,IWICBitmapSource* source,unsigned width,unsigned height,
    std::vector<std::uint8_t>& pixels,ImageDisplayExtent target={},bool nearest=false) {
    const auto bytes = std::uint64_t(width) * height * 4;
    if (!width || !height || bytes > maxAssetBytes)
        throw std::wstring(L"이미지 한 프레임이 512 MiB 메모리 한도를 초과합니다.");
    ComPtr<IWICFormatConverter> converter;
    checked(factory->CreateFormatConverter(&converter));
    checked(converter->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                  WICBitmapDitherTypeNone, nullptr, 0,
                                  WICBitmapPaletteTypeCustom));
    IWICBitmapSource* output=converter.Get();
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> scaledFormat;
    if (target.width && target.height && (target.width!=width || target.height!=height)) {
        // Let WIC pull decoded rows through the premultiplied converter into
        // the scaler. Only the chosen tier becomes an application pixel buffer.
        checked(factory->CreateBitmapScaler(&scaler));
        checked(scaler->Initialize(output,target.width,target.height,
            nearest?WICBitmapInterpolationModeNearestNeighbor:WICBitmapInterpolationModeFant));
        WICPixelFormatGUID format{};
        checked(scaler->GetPixelFormat(&format));
        output=scaler.Get();
        if (!IsEqualGUID(format,GUID_WICPixelFormat32bppPBGRA)) {
            checked(factory->CreateFormatConverter(&scaledFormat));
            checked(scaledFormat->Initialize(output,GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
            output=scaledFormat.Get();
        }
        width=target.width;height=target.height;
    }
    const auto outputBytes=std::size_t(width)*height*4;
    pixels.resize(outputBytes);
    checked(output->CopyPixels(nullptr,width*4,static_cast<UINT>(outputBytes),pixels.data()));
}

struct GifFrame {
    unsigned left{}, top{}, width{}, height{}, delay{}, disposal{};
    bool transparent{};
};

std::shared_ptr<DecodedImage> decodeGif(IWICImagingFactory* factory,
    IWICBitmapDecoder* decoder, unsigned count, std::stop_token stop) {
    if (!count || count > 4096) throw std::wstring(L"GIF는 최대 4096프레임까지 지원합니다.");
    ComPtr<IWICMetadataQueryReader> global;
    checked(decoder->GetMetadataQueryReader(&global));
    auto image = std::make_shared<DecodedImage>();
    image->width = metadata(global.Get(), L"/logscrdesc/Width");
    image->height = metadata(global.Get(), L"/logscrdesc/Height");
    if (!image->width || !image->height || image->width > 16384 || image->height > 16384 ||
        std::uint64_t(image->width) * image->height * 4 > maxAssetBytes)
        throw std::wstring(L"GIF 원본 크기를 지원할 수 없습니다. 최대 변은 16384px, 한 프레임은 512 MiB입니다.");
    image->stride = image->width * 4;
    if (std::uint64_t(image->stride) * image->height * count > maxAssetBytes)
        throw std::wstring(L"GIF 전체 프레임이 512 MiB 메모리 한도를 초과합니다. 원본 크기·시간은 축소하지 않습니다.");
    const auto application = metadataBytes(global.Get(), L"/appext/application");
    const auto loops = metadataBytes(global.Get(), L"/appext/data");
    if (application.size() == 11 &&
        (std::memcmp(application.data(), "NETSCAPE2.0", 11) == 0 ||
         std::memcmp(application.data(), "ANIMEXTS1.0", 11) == 0) &&
        loops.size() >= 4 && loops[0] >= 3 && loops[1] == 1) {
        const unsigned repeats = loops[2] | (unsigned(loops[3]) << 8);
        image->loopCount = repeats ? repeats + 1 : 0;
    }
    std::vector<GifFrame> source;
    source.reserve(count);
    for (unsigned index = 0; index < count; ++index) {
        canceled(stop);
        ComPtr<IWICBitmapFrameDecode> frame;
        checked(decoder->GetFrame(index, &frame));
        GifFrame info;
        checked(frame->GetSize(&info.width, &info.height));
        ComPtr<IWICMetadataQueryReader> reader;
        checked(frame->GetMetadataQueryReader(&reader));
        info.left = metadata(reader.Get(), L"/imgdesc/Left");
        info.top = metadata(reader.Get(), L"/imgdesc/Top");
        // GIF stores centiseconds. Zero-delay intermediate frames remain zero;
        // only absent timing receives a documented 100 ms fallback.
        info.delay = metadata(reader.Get(), L"/grctlext/Delay", 10) * 10;
        info.disposal = metadata(reader.Get(), L"/grctlext/Disposal");
        info.transparent = metadata(reader.Get(), L"/grctlext/TransparencyFlag") != 0;
        if (!info.width || !info.height || info.left > image->width || info.top > image->height ||
            info.width > image->width - info.left || info.height > image->height - info.top)
            throw std::wstring(L"GIF 프레임 영역이 원본 캔버스를 벗어납니다.");
        source.push_back(info);
    }

    // Pack pages without resizing or timing-cell duplication. A normal page is
    // at most 4096 square; an oversized source frame gets its own larger page.
    const unsigned side = std::max({4096u, image->width, image->height});
    const unsigned maxColumns = side / image->width, maxRows = side / image->height;
    const auto frameBytes = std::uint64_t(image->stride) * image->height;
    const unsigned pageCapacity = std::min<unsigned>(maxColumns * maxRows,
        static_cast<unsigned>(std::max<std::uint64_t>(1, (64ull * 1024 * 1024) / frameBytes)));
    std::uint64_t allocated{};
    for (unsigned first = 0; first < count;) {
        const unsigned cells = std::min(pageCapacity, count - first);
        unsigned columns = 1, rows = cells, best = UINT_MAX;
        for (unsigned candidate = 1; candidate <= std::min(cells, maxColumns); ++candidate) {
            const unsigned candidateRows = (cells + candidate - 1) / candidate;
            if (candidateRows > maxRows) continue;
            const unsigned area = candidate * candidateRows;
            const auto extent = std::max(candidate * image->width, candidateRows * image->height);
            if (area < best || (area == best && extent < std::max(columns * image->width, rows * image->height))) {
                best = area; columns = candidate; rows = candidateRows;
            }
        }
        AtlasPage page;
        page.width = columns * image->width;
        page.height = rows * image->height;
        page.stride = page.width * 4;
        const auto bytes = std::uint64_t(page.stride) * page.height;
        allocated += bytes;
        if (allocated > maxAssetBytes)
            throw std::wstring(L"GIF 아틀라스가 512 MiB 메모리 한도를 초과합니다. 원본 크기·시간은 축소하지 않습니다.");
        page.pixels.resize(static_cast<std::size_t>(bytes));
        const auto pageIndex = static_cast<unsigned>(image->atlas.size());
        for (unsigned cell = 0; cell < cells; ++cell) {
            image->frames.push_back({pageIndex, (cell % columns) * image->width,
                (cell / columns) * image->height, source[first + cell].delay});
            image->durationMs += source[first + cell].delay;
            image->frameEndsMs.push_back(image->durationMs);
        }
        image->atlas.push_back(std::move(page));
        first += cells;
    }

    std::array<std::uint8_t, 4> background{};
    if (!source.front().transparent && metadata(global.Get(), L"/logscrdesc/GlobalColorTableFlag")) {
        ComPtr<IWICPalette> palette;
        checked(factory->CreatePalette(&palette));
        if (SUCCEEDED(decoder->CopyPalette(palette.Get()))) {
            WICColor colors[256]{}; UINT actual{};
            checked(palette->GetColors(256, colors, &actual));
            const auto index = metadata(global.Get(), L"/logscrdesc/BackgroundColorIndex");
            if (index < actual) {
                const auto color = colors[index];
                background = {static_cast<std::uint8_t>(color), static_cast<std::uint8_t>(color >> 8),
                              static_cast<std::uint8_t>(color >> 16), 255};
            }
        }
    }
    std::vector<std::uint8_t> canvas(static_cast<std::size_t>(frameBytes));
    for (std::size_t pixel = 0; pixel < canvas.size(); pixel += 4)
        std::copy(background.begin(), background.end(), canvas.begin() + pixel);
    std::vector<std::uint8_t> previous, raw;
    for (unsigned index = 0; index < count; ++index) {
        canceled(stop);
        if (index) {
            const auto& old = source[index - 1];
            if (old.disposal == 2) {
                const auto fill = old.transparent ? std::array<std::uint8_t, 4>{} : background;
                for (unsigned y = old.top; y < old.top + old.height; ++y)
                    for (unsigned x = old.left; x < old.left + old.width; ++x)
                        std::copy(fill.begin(), fill.end(), canvas.begin() + std::size_t(y) * image->stride + x * 4);
            } else if (old.disposal == 3 && !previous.empty()) canvas.swap(previous);
        }
        const auto& info = source[index];
        if (info.disposal == 3) previous = canvas;
        else previous.clear();
        ComPtr<IWICBitmapFrameDecode> frame;
        checked(decoder->GetFrame(index, &frame));
        readPixels(factory, frame.Get(), info.width, info.height, raw);
        for (unsigned y = 0; y < info.height; ++y) {
            canceled(stop);
            auto* destination = canvas.data() + std::size_t(y + info.top) * image->stride + info.left * 4;
            const auto* input = raw.data() + std::size_t(y) * info.width * 4;
            for (unsigned x = 0; x < info.width; ++x)
                if (input[x * 4 + 3]) std::memcpy(destination + x * 4, input + x * 4, 4);
        }
        const auto& cell = image->frames[index];
        auto& page = image->atlas[cell.page];
        for (unsigned y = 0; y < image->height; ++y)
            std::memcpy(page.pixels.data() + std::size_t(y + cell.y) * page.stride + cell.x * 4,
                        canvas.data() + std::size_t(y) * image->stride, image->stride);
    }
    return image;
}

std::string contentHash(const std::wstring& path, std::stop_token stop) {
    std::ifstream input(profile_detail::ioPath(path), std::ios::binary);
    if (!input) throw std::wstring(L"이미지 파일을 열지 못했습니다.");
    if (std::filesystem::file_size(profile_detail::ioPath(path))>maximumImageSourceBytes)
        throw std::wstring(L"이미지 원본 파일은 최대 256 MiB까지 지원합니다.");
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) throw E_FAIL;
    struct CloseAlgorithm { BCRYPT_ALG_HANDLE value; ~CloseAlgorithm() { BCryptCloseAlgorithmProvider(value, 0); } } close{algorithm};
    BCRYPT_HASH_HANDLE hash{};
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) < 0) throw E_FAIL;
    struct CloseHash { BCRYPT_HASH_HANDLE value; ~CloseHash() { BCryptDestroyHash(value); } } destroy{hash};
    std::array<unsigned char, 65536> buffer{};
    std::uint64_t readBytes{};
    while (input) {
        canceled(stop);
        input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
        readBytes+=static_cast<std::uint64_t>(input.gcount());
        if (readBytes>maximumImageSourceBytes)
            throw std::wstring(L"이미지 원본 파일은 최대 256 MiB까지 지원합니다.");
        if (input.gcount() && BCryptHashData(hash, buffer.data(), static_cast<ULONG>(input.gcount()), 0) < 0) throw E_FAIL;
    }
    if (!input.eof()) throw std::wstring(L"이미지 파일 읽기에 실패했습니다.");
    std::array<unsigned char, 32> digest{};
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) throw E_FAIL;
    return std::string(reinterpret_cast<const char*>(digest.data()), digest.size());
}
} // namespace

struct ImageDecodeTarget {
    unsigned maximumSide{};
    bool nearest{},staticOnly{},withDisplay{};
    std::string_view sourceKey;
};

static ImageDecodeTarget targetForIntent(ImageDecodeIntent intent,bool staticOnly,std::string_view sourceKey) {
    return {intent==ImageDecodeIntent::SceneDisplay?initialSceneImageSide:0,false,staticOnly,
        intent==ImageDecodeIntent::ExactWithDisplay,sourceKey};
}

static std::shared_ptr<DecodedImage> decodeDecoder(const ComPtr<IWICImagingFactory>& factory,
    const ComPtr<IWICBitmapDecoder>& decoder,std::stop_token stop,ImageDecodeTarget target) {
    canceled(stop);
    GUID format{};
    checked(decoder->GetContainerFormat(&format));
    UINT frameCount{};
    checked(decoder->GetFrameCount(&frameCount));
    if (format == GUID_ContainerFormatGif) {
        if (target.staticOnly) throw E_INVALIDARG;
        return decodeGif(factory.Get(),decoder.Get(),frameCount,stop);
    }
    if (format != GUID_ContainerFormatPng && format != GUID_ContainerFormatJpeg &&
        format != GUID_ContainerFormatBmp)
        throw std::wstring(L"PNG · JPEG · BMP · GIF 이미지를 지원합니다.");
    if (frameCount != 1)
        throw std::wstring(L"여러 프레임 이미지는 후속 검증 대상입니다.");
    ComPtr<IWICBitmapFrameDecode> frame;
    checked(decoder->GetFrame(0, &frame));
    auto image = std::make_shared<DecodedImage>();
    checked(frame->GetSize(&image->sourceWidth,&image->sourceHeight));
    if (!image->sourceWidth || !image->sourceHeight ||
        image->sourceWidth>std::numeric_limits<UINT>::max()/4u ||
        (target.maximumSide && (image->sourceWidth>16384 || image->sourceHeight>16384)))
        throw std::wstring(L"이미지 크기를 처리할 수 없습니다.");
    const auto bytes=std::uint64_t(image->sourceWidth*4u)*image->sourceHeight;
    if (bytes > std::numeric_limits<UINT>::max() ||
        bytes > std::numeric_limits<std::size_t>::max())
        throw std::wstring(L"이 WIC 읽기 경로에서 처리할 수 없는 이미지 크기입니다.");
    const auto extent=target.maximumSide?imageDisplayExtent(image->sourceWidth,image->sourceHeight,target.maximumSide):
        ImageDisplayExtent{image->sourceWidth,image->sourceHeight};
    image->width=extent.width;image->height=extent.height;image->stride=extent.width*4u;
    readPixels(factory.Get(),frame.Get(),image->sourceWidth,image->sourceHeight,image->pixels,extent,target.nearest);
    if (target.withDisplay && std::max(image->width,image->height)>initialSceneImageSide) {
        canceled(stop);
        auto fallback=std::make_shared<DecodedImage>();
        const auto display=imageDisplayExtent(image->width,image->height,initialSceneImageSide);
        fallback->sourceWidth=image->width;fallback->sourceHeight=image->height;
        fallback->width=display.width;fallback->height=display.height;fallback->stride=display.width*4;
        fallback->sourceKey=target.sourceKey;
        readPixels(factory.Get(),frame.Get(),image->width,image->height,fallback->pixels,display);
        image->displayFallback=std::move(fallback);
    }
    canceled(stop);
    return image;
}

static std::shared_ptr<DecodedImage> decodeImageFile(const std::wstring& path,std::stop_token stop,ImageDecodeTarget target) {
    ComPtr<IWICImagingFactory> factory;
    checked(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICBitmapDecoder> decoder;
    checked(factory->CreateDecoderFromFilename(profile_detail::ioPath(path).c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder));
    return decodeDecoder(factory,decoder,stop,target);
}

std::shared_ptr<DecodedImage> decodeImage(const std::wstring& path,std::stop_token stop) {
    return decodeImageFile(path,stop,{});
}

static std::shared_ptr<DecodedImage> decodeImageMemory(std::span<const std::uint8_t> bytes,std::stop_token stop,
    ImageDecodeTarget target) {
    if (bytes.empty() || bytes.size()>maximumImageSourceBytes) throw E_INVALIDARG;
    ComPtr<IWICImagingFactory> factory;
    checked(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> stream;
    checked(factory->CreateStream(&stream));
    checked(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size())));
    ComPtr<IWICBitmapDecoder> decoder;
    checked(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder));
    return decodeDecoder(factory,decoder,stop,target);
}

std::shared_ptr<DecodedImage> decodeStaticImageBytes(std::span<const std::uint8_t> bytes,std::stop_token stop,
    ImageDecodeIntent intent,std::string_view sourceKey) {
    return decodeImageMemory(bytes,stop,targetForIntent(intent,true,sourceKey));
}

std::shared_ptr<const DecodedImage> decodeImageDisplayVariant(const DecodedImage& source,unsigned maximumSide,
    bool nearest,std::stop_token stop) {
    if (!maximumSide || maximumSide>maximumSceneImageSide || !source.atlas.empty() || source.sourceKey.size()!=32)
        throw E_INVALIDARG;
    const ImageDecodeTarget target{maximumSide,nearest,true};
    std::shared_ptr<DecodedImage> image;
    if (!source.storagePath.empty()) {
        const auto original=readImageAssetSource(source.storagePath,stop);
        if (!original || original->sourceKey!=source.sourceKey) throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        image=decodeImageMemory(original->bytes,stop,target);
    } else {
        const auto& path=source.displaySourcePath;
        if (path.empty()) throw E_INVALIDARG;
        if (contentHash(path,stop)!=source.sourceKey) throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        image=decodeImageFile(path,stop,target);
        if (contentHash(path,stop)!=source.sourceKey) throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    if (image->originalWidth()!=source.originalWidth() || image->originalHeight()!=source.originalHeight())
        throw HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    // The source lease belongs to the scene and the in-flight request. Cached
    // pixels remain usable after the stored original is no longer referenced.
    image->sourceKey=source.sourceKey;
    image->originalName=source.originalName;
    return image;
}

std::size_t ImageCache::liveBytes() {
    std::erase_if(images_,[](const auto& entry) {
        return entry.second.exact.expired() && entry.second.display.expired() && entry.second.mixed.expired();
    });
    std::size_t bytes{};
    for (const auto& [_,entry]:images_) {
        if (const auto image=entry.exact.lock()) bytes+=image->decodedBytes();
        if (const auto image=entry.display.lock()) bytes+=image->decodedBytes();
        if (const auto image=entry.mixed.lock()) bytes+=image->decodedBytes();
    }
    return bytes;
}

std::shared_ptr<const DecodedImage> ImageCache::load(const std::wstring& path, std::stop_token stop,
    DiagnosticsStore* diagnostics,ImageDecodeIntent intent) {
    const auto retained=assetRoot_.empty()?std::nullopt:
        asset_resource_paths::retainedImageCacheKey(assetRoot_.parent_path(),path);
    const auto managed=retained?retained:managedImageKey(assetRoot_,path);
    const auto key = managed ? *managed : contentHash(path, stop);
    canceled(stop);
    const auto retainSource=[&] {
        if (!managed && !assetRoot_.empty())
            static_cast<void>(retainImageAssetSource(assetRoot_.parent_path(),std::filesystem::path(path),key,stop));
    };
    const auto sceneDisplay=intent==ImageDecodeIntent::SceneDisplay;
    if (const auto found=images_.find(key);found!=images_.end()) {
        const auto mixed=found->second.mixed.lock();
        auto image=sceneDisplay?found->second.display.lock():mixed;
        if (!image) {
            auto exact=found->second.exact.lock();
            if (intent==ImageDecodeIntent::Exact || (exact && (!exact->atlas.empty() || std::max(exact->width,exact->height)<=initialSceneImageSide)))
                image=std::move(exact);
        }
        if (image) { retainSource();return image; }
    }
    DiagnosticScope timing(diagnostics, DiagnosticTime::Decode);
    std::shared_ptr<const DecodedImage> image;
    const auto stored=retained?profile_detail::normalized(path):
        assetRoot_.empty()?std::filesystem::path{}:imageAssetPath(assetRoot_,key);
    if (!stored.empty() && std::filesystem::exists(profile_detail::ioPath(stored))) {
        try { image=readImageAsset(stored,stop,0,intent); }
        catch (const std::wstring&) { if (managed) throw; }
    }
    if (!image) {
        if (managed) throw std::wstring(L"내부 이미지 파일을 찾을 수 없습니다. 원본을 다시 선택하세요.");
        auto decoded=decodeImageFile(path,stop,targetForIntent(intent,false,key));
        canceled(stop);
        if (contentHash(path, stop) != key)
            throw std::wstring(L"이미지를 변환하는 동안 파일이 변경되었습니다. 다시 선택하세요.");
        if (liveBytes() + decoded->decodedBytes() > maxLiveBytes)
            throw std::wstring(L"공유 이미지 데이터가 1 GiB 메모리 한도를 초과합니다. 사용하지 않는 object를 먼저 삭제하세요.");
        decoded->sourceKey=key;
        if (stored.empty()) decoded->displaySourcePath=profile_detail::normalized(path).wstring();
        image=stored.empty()?decoded:writeImageAsset(stored,path,key,std::move(decoded),stop,intent);
    }
    if (liveBytes() + image->decodedBytes() > maxLiveBytes)
        throw std::wstring(L"공유 이미지 데이터가 1 GiB 메모리 한도를 초과합니다. 사용하지 않는 object를 먼저 삭제하세요.");
    retainSource();
    auto& entry=images_[key];
    if (image->displayFallback) entry.mixed=image;
    else if (image->width==image->originalWidth() && image->height==image->originalHeight()) entry.exact=image;
    else entry.display=image;
    return image;
}

void ImageCache::collect(std::span<const std::wstring> pinnedPaths) {
    liveBytes();
    collectImageAssets(assetRoot_,pinnedPaths);
    if (!assetRoot_.empty()) {
        collectTextFonts(assetRoot_.parent_path(),pinnedPaths);
        collectAudioAssets(assetRoot_.parent_path(),pinnedPaths);
    }
}

ImageLoader::ImageLoader(HWND window, UINT ready, UINT stopped, DiagnosticsStore* diagnostics,
    std::filesystem::path assetRoot)
    : window_(window), ready_(ready), stopped_(stopped), diagnostics_(diagnostics),
      assetRoot_(std::move(assetRoot)),
      worker_([this](std::stop_token token) { run(token); }) {}

ImageLoader::~ImageLoader() {
    stop();
    if (worker_.joinable()) worker_.join();
}

void ImageLoader::request(std::uint64_t generation,std::wstring path,ImageDecodeIntent intent) {
    try { HUD_LOG_EVENT(LogLevel::Info,"image","load_requested",
        {{"generation",generation},{"path",profile_detail::utf8(path)}}); } catch (...) {}
    {
        std::lock_guard lock(mutex_);
        requestStop_.request_stop();
        if (displayRunning_) displayStop_.request_stop();
        requestStop_ = std::stop_source{};
        result_.reset();
        pending_ = ImageResult{generation, std::move(path), {}, {}};
        pending_->decodeIntent=intent;
    }
    wake_.notify_one();
}

bool ImageLoader::requestDisplayVariant(std::uint64_t request,std::shared_ptr<const DecodedImage> source,
    unsigned maximumSide,bool nearest) {
    if (!source || !maximumSide) return false;
    {
        std::lock_guard lock(mutex_);
        if (displayPending_ || displayRunning_ || displayResult_) return false;
        displayPending_=DisplayRequest{request,std::move(source),maximumSide,nearest};
    }
    wake_.notify_one();
    return true;
}

void ImageLoader::requestParticleClips(std::uint64_t generation,ParticleClipRequest request) {
    {
        std::lock_guard lock(mutex_);
        requestStop_.request_stop();
        requestStop_=std::stop_source{};
        result_.reset();
        ImageResult job;job.generation=generation;job.path=request.config.imagePath;
        job.image=request.image;job.particleRequest=std::move(request);pending_=std::move(job);
    }
    wake_.notify_one();
}

std::optional<ImageResult> ImageLoader::take() {
    std::lock_guard lock(mutex_);
    auto result = std::move(result_);
    result_.reset();
    return result;
}

std::optional<ImageDisplayResult> ImageLoader::takeDisplayVariant() {
    std::lock_guard lock(mutex_);
    return std::exchange(displayResult_,std::nullopt);
}

void ImageLoader::cancel() {
    {
        std::lock_guard lock(mutex_);
        requestStop_.request_stop();
        pending_.reset();
        result_.reset();
        cleanupRequested_=true;
    }
    wake_.notify_one();
}

void ImageLoader::collectAssets(std::vector<std::wstring> pinnedPaths) {
    {
        std::lock_guard lock(mutex_);
        pendingPins_=std::move(pinnedPaths);
    }
    wake_.notify_one();
}

void ImageLoader::collectParticleClips(std::vector<std::string> retainedKeys,std::vector<std::string> protectedKeys) {
    const auto normalize=[](auto& keys) {
        std::sort(keys.begin(),keys.end());
        keys.erase(std::unique(keys.begin(),keys.end()),keys.end());
    };
    normalize(retainedKeys);normalize(protectedKeys);
    {
        std::lock_guard lock(mutex_);
        pendingParticlePins_=ParticlePins{std::move(retainedKeys),std::move(protectedKeys)};
    }
    wake_.notify_one();
}

void ImageLoader::stop() {
    {
        std::lock_guard lock(mutex_);
        requestStop_.request_stop();
        displayStop_.request_stop();
        displayPending_.reset();
        displayResult_.reset();
        pending_.reset();
        if (result_ && result_->image && !result_->image->storagePath.empty()) cleanupRequested_=true;
        result_.reset();
    }
    worker_.request_stop();
    wake_.notify_all();
}

void ImageLoader::run(std::stop_token token) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com)) try { HUD_LOG_EVENT(LogLevel::Error,"image","worker_com_failed",
        {{"hresult",static_cast<std::int32_t>(com)},{"errorCode","IMAGE_LOAD_FAILED"}}); } catch (...) {}
    else HUD_LOG_EVENT(LogLevel::Info,"image","worker_started");
    ImageCache cache(assetRoot_);
    std::optional<std::vector<std::wstring>> pins;
    bool collectPending{};
    const auto particleRoot=assetRoot_.empty()?std::filesystem::path{}:
        assetRoot_.parent_path()/L"cache"/L"particle-clips";
    std::optional<ParticlePins> particlePins;
    bool particleCollectPending{};
    const auto updateParticlePins=[&] {
        std::optional<ParticlePins> incoming;
        {
            std::lock_guard lock(mutex_);
            incoming=std::move(pendingParticlePins_);pendingParticlePins_.reset();
        }
        if (incoming && (!particlePins || incoming->retained!=particlePins->retained ||
            incoming->protectedKeys!=particlePins->protectedKeys)) {
            particlePins=std::move(incoming);particleCollectPending=true;
        }
    };
    const auto collectParticles=[&] {
        if (!particlePins || !particleCollectPending) return;
        try {
            particleCollectPending=!hud::collectParticleClips(particleRoot,
                particlePins->retained,particlePins->protectedKeys,token);
        } catch (...) { }
    };
    const auto collect = [&] {
        if (!pins || !collectPending) return;
        try {
            cache.collect(*pins);
            collectPending=false;
        } catch (...) { }
    };
    while (!token.stop_requested()) {
        ImageResult next;
        std::optional<DisplayRequest> display;
        std::stop_token requestToken;
        std::string particleJobKey;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, token, [this] { return pending_.has_value() || displayPending_.has_value() || pendingPins_.has_value() ||
                pendingParticlePins_.has_value() || cleanupRequested_; });
            if (token.stop_requested()) break;
            collectPending=collectPending || cleanupRequested_;
            cleanupRequested_=false;
            if (pendingPins_) { pins=std::move(pendingPins_); pendingPins_.reset(); collectPending=true; }
            if (pending_) {
                next = std::move(*pending_);
                pending_.reset();
                requestToken = requestStop_.get_token();
            } else if (displayPending_) {
                display=std::exchange(displayPending_,std::nullopt);
                displayStop_=std::stop_source{};
                requestToken=displayStop_.get_token();
                displayRunning_=true;
            } else {
                lock.unlock();
                updateParticlePins();collectParticles();
                collect();
                continue;
            }
        }
        updateParticlePins();collectParticles();
        if (display) {
            ImageDisplayResult result{display->request};
            if (SUCCEEDED(com)) try {
                result.image=decodeImageDisplayVariant(*display->source,display->maximumSide,display->nearest,requestToken);
            } catch (...) {} // Keep the last accepted display raster on preparation failure.
            {
                std::lock_guard lock(mutex_);
                displayRunning_=false;
                if (token.stop_requested()) break;
                result.interrupted=requestToken.stop_requested();
                if (result.interrupted) result.image.reset();
                displayResult_=std::move(result);
            }
            collect();
            PostMessageW(window_,ready_,0,0);
            continue;
        }
        {
            try {
                if (FAILED(com)) throw com;
                if (next.particleRequest) {
                    particleJobKey=next.particleRequest->key;
                    const bool obsolete=particlePins &&
                        std::find(particlePins->retained.begin(),particlePins->retained.end(),particleJobKey)==particlePins->retained.end() &&
                        std::find(particlePins->protectedKeys.begin(),particlePins->protectedKeys.end(),particleJobKey)==particlePins->protectedKeys.end();
                    next.particleClips=prepareParticleClips(*next.particleRequest,
                        particleCollectPending || obsolete?std::filesystem::path{}:particleRoot,requestToken);
                    // Keep only the result and shared image once preparation is
                    // complete, rather than retaining the copied request too.
                    next.particleRequest.reset();
                } else next.image = cache.load(next.path,requestToken,diagnostics_.load(std::memory_order_relaxed),next.decodeIntent);
                if (!next.image->storagePath.empty()) {
                    next.path=next.image->storagePath;
                    next.originalName=next.image->originalName;
                }
            } catch (const std::wstring& error) {
                next.error = error;
            } catch (HRESULT error) {
                next.error = L"이미지를 읽지 못했습니다. " + hresultText(error);
            } catch (const std::bad_alloc&) {
                next.error = L"이미지를 읽을 메모리가 부족합니다.";
            } catch (...) {
                next.error = L"이미지를 읽는 중 오류가 발생했습니다.";
            }
        }
        if (token.stop_requested()) {
            if (next.image && !next.image->storagePath.empty()) collectPending=true;
            break;
        }
        {
            std::lock_guard lock(mutex_);
            if (!requestToken.stop_requested()) {
                try { HUD_LOG_EVENT(next.image?LogLevel::Info:LogLevel::Error,"image","load_terminal",
                    {{"generation",next.generation},{"path",profile_detail::utf8(next.path)},
                     {"errorCode",next.image?"":"IMAGE_LOAD_FAILED"}}); } catch (...) {}
                result_ = std::move(next);
            }
        }
        if (next.image && !next.image->storagePath.empty()) collectPending=true;
        next.image.reset();
        // A newer complete snapshot wins even if a canceled old bake reached
        // disk just before its final stop check. Failed deletion is retried on
        // the next job/snapshot, without scheduling an idle cleanup loop.
        updateParticlePins();
        if (particlePins && !particleJobKey.empty() &&
            std::find(particlePins->retained.begin(),particlePins->retained.end(),particleJobKey)==particlePins->retained.end() &&
            std::find(particlePins->protectedKeys.begin(),particlePins->protectedKeys.end(),particleJobKey)==particlePins->protectedKeys.end())
            particleCollectPending=true;
        collectParticles();
        collect();
        if (!requestToken.stop_requested()) PostMessageW(window_, ready_, 0, 0);
    }
    {
        std::lock_guard lock(mutex_);
        collectPending=collectPending || cleanupRequested_;
        if (pendingPins_) { pins=std::move(pendingPins_); pendingPins_.reset(); collectPending=true; }
    }
    updateParticlePins();collectParticles();
    collect();
    HUD_LOG_EVENT(LogLevel::Info,"image","worker_stopped");
    if (SUCCEEDED(com)) CoUninitialize();
    // The application retains this HWND until the worker acknowledges stop.
    PostMessageW(window_, stopped_, 0, 0);
}

} // namespace hud
