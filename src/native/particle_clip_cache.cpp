#include "particle_clip_cache.hpp"
#include "image.hpp"
#include "profile_transaction.hpp"
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <climits>
#include <charconv>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <span>
#include <stdexcept>
#include <type_traits>

#ifndef HUD_PARTICLE_BAKER_SIGNATURE
#error Particle clip baker source signature must be supplied by the build.
#endif
namespace hud {
namespace {
constexpr std::uint32_t bakerVersion=1;
constexpr std::size_t setLimit=ParticleClipSet::memoryLimit,diskLimit=1024u*1024u*1024u;
using Bytes=std::vector<std::uint8_t>;
void canceled(std::stop_token stop) { if (stop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED); }
template<class T> void append(Bytes& out,T value) {
    static_assert(std::is_trivially_copyable_v<T>);
    const auto at=out.size();out.resize(at+sizeof(value));std::memcpy(out.data()+at,&value,sizeof(value));
}
std::array<std::uint8_t,32> digest(std::span<const std::uint8_t> bytes) {
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw E_FAIL;
    struct Close { BCRYPT_ALG_HANDLE value; ~Close() { BCryptCloseAlgorithmProvider(value,0); } } close{algorithm};
    std::array<std::uint8_t,32> result{};
    if (bytes.size()>ULONG_MAX || BCryptHash(algorithm,nullptr,0,const_cast<PUCHAR>(bytes.data()),
        static_cast<ULONG>(bytes.size()),result.data(),static_cast<ULONG>(result.size()))<0) throw E_FAIL;
    return result;
}
std::string hex(std::span<const std::uint8_t> value) {
    constexpr char digits[]="0123456789abcdef";std::string result;result.reserve(value.size()*2);
    for (const auto byte:value) { result+=digits[byte>>4];result+=digits[byte&15]; }return result;
}
bool keyValid(std::string_view key) {
    return key.size()==64 && std::all_of(key.begin(),key.end(),[](char c) { return (c>='0'&&c<='9')||(c>='a'&&c<='f'); });
}
struct Random {
    std::uint64_t state;
    double unit() {
        auto value=(state+=0x9e3779b97f4a7c15ull);
        value=(value^(value>>30))*0xbf58476d1ce4e5b9ull;
        value=(value^(value>>27))*0x94d049bb133111ebull;value^=value>>31;
        return double(value>>11)*(1.0/9007199254740992.0);
    }
};
double finiteValue(double value) {
    if (!std::isfinite(value)) throw E_INVALIDARG;
    return value;
}
float nativeFloat(double value) {
    if (!std::isfinite(value) || std::abs(value)>(std::numeric_limits<float>::max)()) throw E_INVALIDARG;
    return static_cast<float>(value);
}
struct ClipBudget {
    std::size_t remaining{setLimit};
    void take(std::size_t bytes) {
        if (bytes>remaining) throw E_OUTOFMEMORY;
        remaining-=bytes;
    }
    template<class T> void reserve(std::vector<T>& values,std::size_t count) {
        if (count>remaining/sizeof(T)) throw E_OUTOFMEMORY;
        values.reserve(count);
        if (values.capacity()>remaining/sizeof(T)) throw E_OUTOFMEMORY;
        take(values.capacity()*sizeof(T));
    }
};
void constant(ParticleCurve& curve,double begin,double value) {
    curve.segments.push_back({begin,ParticleCurveKind::Cubic,nativeFloat(value),0,0,0});
}
void linear(ParticleCurve& curve,double begin,double value,double slope) {
    curve.segments.push_back({begin,ParticleCurveKind::Cubic,nativeFloat(value),nativeFloat(slope),0,0});
}
ParticleCurve opacityCurve(ClipBudget& budget,double opacity,double death,double duration,double fadeInFraction,double fadeOutFraction) {
    // Fractions describe physical alpha ramps. Normalize a requested overlap
    // without imposing an authoring range or producing unordered native pieces.
    auto in=(std::max)(0.0,fadeInFraction),out=(std::max)(0.0,fadeOutFraction);
    const auto scale=(std::max)({1.0,in,out});
    const auto sum=in/scale+out/scale;
    if (sum>1.0/scale) { in=(in/scale)/sum;out=(out/scale)/sum; }
    const auto fadeIn=finiteValue(death*in);
    const auto fadeOutBegin=(std::max)(fadeIn,finiteValue(death-death*out));
    std::array<ParticleCurveSegment,4> pieces{};
    std::size_t count{};
    const auto add=[&](double begin,double value,double slope) {
        if (!std::isfinite(begin) || begin<0 || begin>=duration) throw E_INVALIDARG;
        ParticleCurveSegment piece{begin,ParticleCurveKind::Cubic,nativeFloat(value),nativeFloat(slope),0,0};
        if (count && pieces[count-1].begin==begin) { pieces[count-1]=piece;return; }
        if (count>=pieces.size() || (count && pieces[count-1].begin>begin)) throw E_INVALIDARG;
        pieces[count++]=piece;
    };
    if (fadeIn>0) add(0,0,opacity/fadeIn);
    else add(0,opacity,0);
    if (fadeIn>0 && fadeIn<fadeOutBegin && fadeIn<death) add(fadeIn,opacity,0);
    if (fadeOutBegin<death) add(fadeOutBegin,opacity,-opacity/(death-fadeOutBegin));
    if (death<duration) add(death,0,0);
    ParticleCurve curve;
    budget.reserve(curve.segments,count);
    curve.segments.assign(pieces.begin(),pieces.begin()+count);
    curve.endValue=0;
    return curve;
}
// Layout and each particle's speed factor are prepared once on the worker.
// Playback advances native time curves without per-frame randomization.
std::shared_ptr<ParticleClipSet> bake(const ParticleClipRequest& request,std::stop_token stop) {
    const auto& config=request.config;
    const auto& tuning=request.tuning;
    if (!ParticleClipSet::trackCountFitsBudget(config.count)) throw E_OUTOFMEMORY;
    auto result=std::make_shared<ParticleClipSet>();result->key=request.key;
    ClipBudget budget;
    budget.take(sizeof(ParticleClipSet)+result->key.capacity());
    std::uint64_t seed{};
    for (std::size_t i=0;i<16;++i) { const auto c=request.key[i];seed=(seed<<4)|std::uint64_t(c<='9'?c-'0':c-'a'+10); }
    const auto width=double(request.width),height=double(request.height),dpiScale=request.dpi/96.0;
    const auto minimum=finiteValue(config.sizeMinDip*dpiScale),maximum=finiteValue(config.sizeMaxDip*dpiScale);
    if (minimum<0 || maximum<=0 || minimum>maximum) throw E_INVALIDARG;
    nativeFloat(maximum);
    const auto largest=maximum;
    const bool allowOverlap=tuning[ParticleTune::AllowOverlap]!=0;
    const auto gap=allowOverlap?0.0:(std::max)(0.0,(std::min)(
        (std::min)(width,height)*tuning[ParticleTune::GapFraction],tuning[ParticleTune::GapMaxDip]*dpiScale));
    finiteValue(gap);
    const auto nominalLife=(double(config.lifeMinMs)+double(config.lifeMaxMs))/2000.0;
    if (!(nominalLife>0)) throw E_INVALIDARG;
    const auto nominalSpeed=finiteValue((height+largest)/nominalLife);
    const auto lower=finiteValue(largest+2*gap);
    const auto upper=finiteValue(height*(std::max)(0.0,tuning[ParticleTune::CloudMaxHeight])+lower);
    const auto cloudHeight=std::clamp(finiteValue(height*(std::max)(0.0,tuning[ParticleTune::CloudBaseHeight])+
        nominalSpeed*double(config.emissionMs)/1000.0),lower,upper);
    const auto playbackSpeed=tuning[ParticleTune::Speed];
    const auto factorMin=tuning[ParticleTune::ParticleSpeedMin],factorMax=tuning[ParticleTune::ParticleSpeedMax];
    if (!(playbackSpeed>0) || !(factorMin>0) || factorMin>factorMax) throw E_INVALIDARG;
    const auto attempts=(std::max)(0.0,tuning[ParticleTune::PlacementAttempts]);
    const auto edgeCount=static_cast<std::size_t>((std::min)(double(config.count),(std::max)(0.0,tuning[ParticleTune::EdgeCount])));
    const auto edgeBand=std::clamp(tuning[ParticleTune::EdgeBand],0.0,0.5);
    const auto edgeInset=(std::min)(0.02,edgeBand);
    const auto centerWeight=std::clamp(tuning[ParticleTune::CenterWeight],0.0,1.0);
    const auto alphaMin=std::clamp(tuning[ParticleTune::OpacityMin],0.0,1.0);
    const auto alphaMax=std::clamp(tuning[ParticleTune::OpacityMax],0.0,1.0);
    const auto baseDuration=(double(config.emissionMs)+double(config.lifeMaxMs))/1000.0;
    if (!(baseDuration>0)) throw E_INVALIDARG;
    struct Placement { double x{},y{},size{},opacity{},factor{},speed{},death{}; };
    for (std::size_t variant=0;variant<result->clips.size();++variant) {
        canceled(stop);
        Random random{seed^(0x9e3779b97f4a7c15ull*(variant+1))};
        std::vector<Placement> placements(config.count);
        for (auto& particle:placements) {
            auto weight=std::pow((std::max)(random.unit(),(std::numeric_limits<double>::min)()),tuning[ParticleTune::SizeExponent]);
            if (!std::isfinite(weight)) weight=tuning[ParticleTune::SizeExponent]<0?1.0:0.0;
            weight=std::clamp(weight,0.0,1.0);
            particle.size=finiteValue(minimum+(maximum-minimum)*weight);
            particle.opacity=alphaMin+(alphaMax-alphaMin)*random.unit();
            particle.factor=finiteValue(factorMin+(factorMax-factorMin)*random.unit());
        }
        std::sort(placements.begin(),placements.end(),[](const auto& a,const auto& b) { return a.size>b.size; });
        double bottom{};
        for (std::size_t index=0;index<placements.size();++index) {
            canceled(stop);
            auto& particle=placements[index];
            const auto radius=particle.size*0.5;
            const auto separated=[&](double x,double y) {
                for (std::size_t previous=0;previous<index;++previous) {
                    const auto& other=placements[previous];
                    const auto distance=radius+other.size*0.5+gap;
                    if (std::hypot(x-other.x,y-other.y)<distance) return false;
                }
                return true;
            };
            bool placed=false;
            for (double attempt=0;attempt<(allowOverlap?1.0:attempts);) {
                canceled(stop);
                // Sparse top/bottom; the dense band covers 40-70% of the cloud.
                const auto pick=random.unit();
                const auto central=pick<0.1?pick/0.1*0.40:
                    pick<0.5?0.40+(pick-0.1)/0.4*0.15:
                    pick<0.9?0.55+(pick-0.5)/0.4*0.15:
                    0.70+(pick-0.9)/0.1*0.30;
                auto band=centerWeight==1?central:centerWeight*central+(1-centerWeight)*random.unit();
                if (placements.size()>12 && edgeCount && index+edgeCount>=placements.size())
                    band=(index%2)?1-edgeBand+(edgeBand-edgeInset)*random.unit():
                        edgeInset+(edgeBand-edgeInset)*random.unit();
                const auto x=finiteValue(radius+(width-particle.size)*random.unit());
                const auto y=finiteValue(radius+(cloudHeight-particle.size)*band);
                if (allowOverlap || separated(x,y)) {
                    particle.x=x;particle.y=y;placed=true;break;
                }
                const auto next=attempt+1;
                if (next==attempt) throw E_INVALIDARG;
                attempt=next;
            }
            if (!placed) {
                particle.x=finiteValue(radius+(width-particle.size)*random.unit());
                particle.y=finiteValue((std::max)(cloudHeight,bottom)+gap+radius);
            }
            bottom=(std::max)(bottom,finiteValue(particle.y+radius));
        }
        auto& clip=result->clips[variant];
        const auto origin=finiteValue(height+largest*0.5+gap);
        const auto travel=finiteValue(origin+bottom);
        const auto baseSpeed=finiteValue(travel/baseDuration);
        for (auto& particle:placements) {
            particle.speed=finiteValue(baseSpeed*playbackSpeed*particle.factor);
            if (!(particle.speed>0)) throw E_INVALIDARG;
            nativeFloat(particle.speed);
            const auto top=finiteValue(origin+particle.y-particle.size*0.5);
            particle.death=finiteValue((top+particle.size)/particle.speed);
            if (!(particle.death>0)) throw E_INVALIDARG;
            clip.duration=(std::max)(clip.duration,particle.death);
        }
        budget.reserve(clip.tracks,config.count);
        for (const auto& particle:placements) {
            canceled(stop);
            ParticleClipTrack track;
            const auto left=finiteValue(particle.x-particle.size*0.5);
            const auto top=finiteValue(origin+particle.y-particle.size*0.5);
            budget.reserve(track.x.segments,1);
            constant(track.x,0,left);track.x.endValue=nativeFloat(left);
            budget.reserve(track.y.segments,particle.death<clip.duration?2:1);
            linear(track.y,0,top,-particle.speed);
            if (particle.death<clip.duration) constant(track.y,particle.death,-particle.size);
            track.y.endValue=nativeFloat(-particle.size);
            budget.reserve(track.size.segments,1);
            constant(track.size,0,particle.size);track.size.endValue=nativeFloat(particle.size);
            track.opacity=opacityCurve(budget,particle.opacity,particle.death,clip.duration,
                tuning[ParticleTune::FadeIn],tuning[ParticleTune::FadeOut]);
            clip.tracks.push_back(std::move(track));
        }
    }
    return result;
}
void encodeCurve(Bytes& out,const ParticleCurve& curve) {
    append(out,static_cast<std::uint32_t>(curve.segments.size()));append(out,curve.endValue);
    for (const auto& segment:curve.segments) {
        append(out,segment.begin);append(out,static_cast<std::uint32_t>(segment.kind));
        append(out,segment.a);append(out,segment.b);append(out,segment.c);append(out,segment.d);
    }
}
Bytes encode(const ParticleClipSet& set) {
    Bytes out;out.reserve(set.bytes());
    for (const auto& clip:set.clips) {
        append(out,clip.duration);append(out,static_cast<std::uint32_t>(clip.tracks.size()));
        for (const auto& track:clip.tracks) { encodeCurve(out,track.x);encodeCurve(out,track.y);encodeCurve(out,track.size);encodeCurve(out,track.opacity); }
    }
    return out;
}
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data):data_(data) {}
    template<class T> T get() { if (data_.size()-offset_<sizeof(T)) throw E_INVALIDARG;T value;std::memcpy(&value,data_.data()+offset_,sizeof(T));offset_+=sizeof(T);return value; }
    bool ended() const { return offset_==data_.size(); }
    std::size_t remaining() const { return data_.size()-offset_; }
private: std::span<const std::uint8_t> data_;std::size_t offset_{};
};
bool finiteBound(float value) { return std::isfinite(value); }
constexpr std::size_t segmentWireBytes=sizeof(double)+sizeof(std::uint32_t)+4*sizeof(float);
constexpr std::size_t minimumTrackWireBytes=4*(sizeof(std::uint32_t)+sizeof(float)+segmentWireBytes);
ParticleCurve decodeCurve(Reader& reader,double duration,ClipBudget& budget) {
    ParticleCurve curve;const auto count=reader.get<std::uint32_t>();curve.endValue=reader.get<float>();
    if (!count || count>reader.remaining()/segmentWireBytes || !finiteBound(curve.endValue)) throw E_INVALIDARG;
    budget.reserve(curve.segments,count);double previous=-1;
    for (std::uint32_t i=0;i<count;++i) {
        ParticleCurveSegment segment;segment.begin=reader.get<double>();const auto kind=reader.get<std::uint32_t>();
        segment.a=reader.get<float>();segment.b=reader.get<float>();segment.c=reader.get<float>();segment.d=reader.get<float>();
        if (kind>1 || !std::isfinite(segment.begin) || segment.begin<0 || segment.begin>=duration || segment.begin<=previous ||
            (i==0 && segment.begin!=0) || !finiteBound(segment.a) || !finiteBound(segment.b) || !finiteBound(segment.c) || !finiteBound(segment.d)) throw E_INVALIDARG;
        segment.kind=static_cast<ParticleCurveKind>(kind);previous=segment.begin;curve.segments.push_back(segment);
    }
    return curve;
}
std::shared_ptr<ParticleClipSet> decode(std::span<const std::uint8_t> bytes,const ParticleClipRequest& request) {
    Reader reader(bytes);auto set=std::make_shared<ParticleClipSet>();set->key=request.key;
    ClipBudget budget;budget.take(sizeof(ParticleClipSet)+set->key.capacity());
    for (auto& clip:set->clips) {
        clip.duration=reader.get<double>();const auto count=reader.get<std::uint32_t>();
        if (!std::isfinite(clip.duration) || clip.duration<=0 || count!=request.config.count ||
            !ParticleClipSet::trackCountFitsBudget(count) || count>reader.remaining()/minimumTrackWireBytes) throw E_INVALIDARG;
        budget.reserve(clip.tracks,count);
        for (std::uint32_t i=0;i<count;++i) {
            ParticleClipTrack track;track.x=decodeCurve(reader,clip.duration,budget);track.y=decodeCurve(reader,clip.duration,budget);
            track.size=decodeCurve(reader,clip.duration,budget);track.opacity=decodeCurve(reader,clip.duration,budget);clip.tracks.push_back(std::move(track));
        }
    }
    if (!reader.ended() || set->bytes()>setLimit) throw E_INVALIDARG;return set;
}
std::shared_ptr<ParticleClipSet> read(const std::filesystem::path& path,const ParticleClipRequest& request,std::stop_token stop) {
    canceled(stop);std::error_code error;const auto count=std::filesystem::file_size(profile_detail::ioPath(path),error);
    if (error || count<104 || count>setLimit) return {};
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);if (!input) return {};
    Bytes bytes(static_cast<std::size_t>(count));input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    if (!input || input.peek()!=std::ifstream::traits_type::eof()) return {};canceled(stop);
    Reader header(std::span<const std::uint8_t>(bytes).first(8));
    if (header.get<std::uint32_t>()!=0x50434c50u || header.get<std::uint32_t>()!=bakerVersion ||
        std::memcmp(bytes.data()+8,request.key.data(),64)!=0) return {};
    const auto payload=std::span<const std::uint8_t>(bytes).subspan(104);const auto checksum=digest(payload);
    if (std::memcmp(bytes.data()+72,checksum.data(),checksum.size())!=0) return {};
    auto result=decode(payload,request);canceled(stop);
    std::filesystem::last_write_time(profile_detail::ioPath(path),std::filesystem::file_time_type::clock::now(),error);
    return result;
}
bool reserveDisk(const std::filesystem::path& root,const ParticleClipRequest& request,std::size_t incoming,std::stop_token stop) {
    struct Entry { std::filesystem::path path; std::filesystem::file_time_type time;std::uintmax_t size;bool pinned; };
    const auto owned=profile_detail::normalized(root);
    try { profile_detail::ordinaryPath(owned.parent_path(),owned); } catch (...) { return false; }
    std::vector<Entry> entries;std::uintmax_t total{};std::size_t count{};std::error_code error;
    for (std::filesystem::directory_iterator it(profile_detail::ioPath(owned),error),end;!error && it!=end;it.increment(error)) {
        canceled(stop);
        // One new temporary publication must fit alongside all existing entries.
        if (++count>=1024) return false;
        const auto& entry=*it;
        if (!entry.is_regular_file(error)) { if (error) return false;continue; }
        const auto size=entry.file_size(error);if (error) return false;
        if (size>(std::numeric_limits<std::uintmax_t>::max)()-total) return false;
        total+=size;
        const auto path=profile_detail::normalized(entry.path());
        const auto wideName=path.filename().wstring();
        if (wideName.size()!=70 || !wideName.ends_with(L".pclip") ||
            !std::all_of(wideName.begin(),wideName.begin()+64,[](wchar_t c) {
                return (c>=L'0' && c<=L'9') || (c>=L'a' && c<=L'f');
            })) continue;
        std::string name;name.reserve(64);
        for (std::size_t index=0;index<64;++index) name.push_back(static_cast<char>(wideName[index]));
        // Keep the replaced target in the byte ledger until atomic publication,
        // and preserve foreign names, reparse points and active keys.
        if (name==request.key) continue;
        const auto attributes=GetFileAttributesW(profile_detail::ioPath(path).c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES) return false;
        if (attributes&FILE_ATTRIBUTE_REPARSE_POINT) continue;
        const bool pinned=std::find(request.protectedKeys.begin(),request.protectedKeys.end(),name)!=request.protectedKeys.end();
        const auto time=entry.last_write_time(error);if (error) return false;
        entries.push_back({path,time,size,pinned});
    }
    if (error) return false;
    const auto fits=[&] { return total<=diskLimit && incoming<=diskLimit-total; };
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b) { return a.time<b.time; });
    for (const auto& entry:entries) {
        if (fits()) break;canceled(stop);if (entry.pinned) continue;
        try { profile_detail::ordinaryPath(owned,entry.path); } catch (...) { continue; }
        if (std::filesystem::remove(profile_detail::ioPath(entry.path),error)) total-=entry.size;
        error.clear();
    }
    return fits();
}
void write(const std::filesystem::path& root,const std::filesystem::path& path,const ParticleClipRequest& request,
    const ParticleClipSet& set,std::stop_token stop) {
    const auto payload=encode(set);if (payload.size()+104>setLimit) return;
    Bytes bytes;bytes.reserve(payload.size()+104);append(bytes,std::uint32_t{0x50434c50u});append(bytes,bakerVersion);
    bytes.insert(bytes.end(),request.key.begin(),request.key.end());const auto checksum=digest(payload);
    bytes.insert(bytes.end(),checksum.begin(),checksum.end());bytes.insert(bytes.end(),payload.begin(),payload.end());
    std::error_code error;std::filesystem::create_directories(profile_detail::ioPath(root),error);if (error) return;
    if (!reserveDisk(root,request,bytes.size(),stop)) return;
    static std::atomic<std::uint64_t> sequence{};
    auto temporary=path;temporary+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(++sequence)+L".tmp";
    struct Cleanup { std::filesystem::path path; ~Cleanup() { try { std::error_code e;std::filesystem::remove(profile_detail::ioPath(path),e); } catch (...) {} } } cleanup{temporary};
    canceled(stop);const auto ioTemporary=profile_detail::ioPath(temporary);
    HANDLE file=CreateFileW(ioTemporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);if (file==INVALID_HANDLE_VALUE) return;
    struct Close { HANDLE value;~Close() { if (value!=INVALID_HANDLE_VALUE) CloseHandle(value); } } close{file};
    DWORD written{};if (!WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) || written!=bytes.size() || !FlushFileBuffers(file)) return;
    CloseHandle(file);close.value=INVALID_HANDLE_VALUE;canceled(stop);
    const auto ioTarget=profile_detail::ioPath(path);MoveFileExW(ioTemporary.c_str(),ioTarget.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
}

std::size_t ParticleClipSet::bytes() const noexcept {
    std::size_t result=sizeof(*this)+key.capacity();
    for (const auto& clip:clips) {
        result+=clip.tracks.capacity()*sizeof(ParticleClipTrack);
        for (const auto& track:clip.tracks) for (const auto* curve:{&track.x,&track.y,&track.size,&track.opacity})
            result+=curve->segments.capacity()*sizeof(ParticleCurveSegment);
    }
    return result;
}
std::string particleClipKey(const ParticleEmitterComponent& config,std::uint32_t width,std::uint32_t height,double dpi,
    std::wstring_view imageIdentity,const ParticleClipTuning& tuning) {
    if (!tuning.valid()) throw E_INVALIDARG;
    Bytes bytes;bytes.reserve(64+imageIdentity.size()*sizeof(wchar_t));append(bytes,bakerVersion);
    constexpr std::string_view signature=HUD_PARTICLE_BAKER_SIGNATURE;
    append(bytes,static_cast<std::uint32_t>(signature.size()));
    bytes.insert(bytes.end(),signature.begin(),signature.end());
    append(bytes,width);append(bytes,height);append(bytes,dpi);append(bytes,config.count);append(bytes,config.emissionMs);
    append(bytes,config.lifeMinMs);append(bytes,config.lifeMaxMs);append(bytes,config.sizeMinDip);append(bytes,config.sizeMaxDip);
    for (const auto value:tuning.values) append(bytes,value==0?0.0:value);
    append(bytes,static_cast<std::uint32_t>(imageIdentity.size()));
    for (const auto character:imageIdentity) append(bytes,static_cast<std::uint16_t>(character));
    return hex(digest(bytes));
}
std::shared_ptr<const ParticleClipSet> prepareParticleClips(const ParticleClipRequest& request,const std::filesystem::path& root,std::stop_token stop) {
    canceled(stop);
    if (!request.config.count || !request.config.lifeMaxMs || request.config.sizeMaxDip==0) return {};
    if (!ParticleClipSet::trackCountFitsBudget(request.config.count)) throw E_OUTOFMEMORY;
    if (!request.config.valid() || !request.tuning.valid() || !request.width || !request.height || request.width>65536 || request.height>65536 ||
        !std::isfinite(request.dpi) || request.dpi<=0 || request.dpi>9600 || !keyValid(request.key) || !request.image ||
        !request.image->width || !request.image->height || request.image->width>512 || request.image->height>512 || request.image->animated() || !request.image->atlas.empty()) throw E_INVALIDARG;
    const auto& identity=request.image->storagePath.empty()?request.config.imagePath:request.image->storagePath;
    if (request.key!=particleClipKey(request.config,request.width,request.height,request.dpi,identity,request.tuning)) throw E_INVALIDARG;
    const auto path=root/std::filesystem::path(request.key+".pclip");
    if (!root.empty()) try { if (auto cached=read(path,request,stop)) return cached; } catch (...) { canceled(stop); }
    auto result=bake(request,stop);if (result->bytes()>setLimit) throw E_OUTOFMEMORY;
    if (!root.empty()) try { write(root,path,request,*result,stop); } catch (...) { canceled(stop); }
    canceled(stop);return result;
}
bool collectParticleClips(const std::filesystem::path& root,std::span<const std::string> retainedKeys,
    std::span<const std::string> protectedKeys,std::stop_token stop) {
    canceled(stop);
    if (root.empty()) return true;
    if (!std::all_of(retainedKeys.begin(),retainedKeys.end(),keyValid) ||
        !std::all_of(protectedKeys.begin(),protectedKeys.end(),keyValid)) return false;
    const auto owned=profile_detail::normalized(root);
    try { profile_detail::ordinaryPath(owned.parent_path(),owned); } catch (...) { return false; }
    const auto attributes=GetFileAttributesW(profile_detail::ioPath(owned).c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES) {
        const auto error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;
    }
    if (!(attributes&FILE_ATTRIBUTE_DIRECTORY)) return false;
    const auto contains=[](std::span<const std::string> keys,const std::string& key) {
        return std::find(keys.begin(),keys.end(),key)!=keys.end();
    };
    const auto decimal=[](std::string_view text,auto& value) {
        if (text.empty() || text.front()=='0') return false;
        const auto [last,error]=std::from_chars(text.data(),text.data()+text.size(),value);
        return error==std::errc{} && last==text.data()+text.size() && value!=0;
    };
    const auto deadTemporary=[&](std::string_view name) {
        if (name.size()<78 || !keyValid(name.substr(0,64)) ||
            name.substr(64,7)!=".pclip." || !name.ends_with(".tmp")) return false;
        const auto ownerEnd=name.find('.',71);
        if (ownerEnd==std::string_view::npos) return false;
        std::uint32_t pid{};std::uint64_t sequence{};
        if (!decimal(name.substr(71,ownerEnd-71),pid) ||
            !decimal(name.substr(ownerEnd+1,name.size()-4-ownerEnd-1),sequence)) return false;
        const auto process=OpenProcess(SYNCHRONIZE,FALSE,pid);
        if (!process) return GetLastError()==ERROR_INVALID_PARAMETER;
        const bool exited=WaitForSingleObject(process,0)==WAIT_OBJECT_0;
        CloseHandle(process);
        return exited;
    };
    struct Entry { std::filesystem::path path;std::filesystem::file_time_type time;std::uintmax_t bytes;bool pinned; };
    std::vector<Entry> entries;
    std::uintmax_t bytes{};
    bool complete=true,overflow=false;
    const auto addBytes=[&](std::uintmax_t value) {
        if (value>(std::numeric_limits<std::uintmax_t>::max)()-bytes) { overflow=true;return; }
        bytes+=value;
    };
    const auto erase=[&](const std::filesystem::path& path) {
        canceled(stop);
        try { profile_detail::ordinaryPath(owned,path); }
        catch (...) { complete=false;return false; }
        if (DeleteFileW(profile_detail::ioPath(path).c_str())) return true;
        const auto error=GetLastError();
        if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return true;
        complete=false;return false;
    };
    std::error_code error;
    for (std::filesystem::directory_iterator it(profile_detail::ioPath(owned),error),end;
        !error && it!=end;it.increment(error)) {
        canceled(stop);
        const auto path=profile_detail::normalized(it->path());
        if (!profile_detail::same(path.parent_path(),owned)) { complete=false;continue; }
        const auto entryAttributes=GetFileAttributesW(profile_detail::ioPath(path).c_str());
        if (entryAttributes==INVALID_FILE_ATTRIBUTES) { complete=false;continue; }
        if (entryAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const auto wideName=path.filename().wstring();
        std::string name;name.reserve(wideName.size());
        bool ascii=true;
        for (const auto character:wideName) {
            if (character>127) { ascii=false;break; }
            name.push_back(static_cast<char>(character));
        }
        if (!ascii) continue;
        if (deadTemporary(name)) { erase(path);continue; }
        if (name.size()!=70 || !name.ends_with(".pclip") || !keyValid(std::string_view(name).substr(0,64))) continue;
        const auto key=name.substr(0,64);
        const auto size=it->file_size(error);
        if (error) { error.clear();complete=false;continue; }
        const bool pinned=contains(protectedKeys,key);
        if (size>setLimit || (!pinned && !contains(retainedKeys,key))) {
            if (!erase(path)) addBytes(size);
            continue;
        }
        addBytes(size);
        const auto time=it->last_write_time(error);
        const auto order=error?std::filesystem::file_time_type::min():time;
        error.clear();entries.push_back({path,order,size,pinned});
    }
    if (error || overflow) return false;
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b) { return a.time<b.time; });
    for (const auto& entry:entries) {
        if (bytes<=diskLimit) break;
        if (!entry.pinned && erase(entry.path)) bytes-=entry.bytes;
    }
    return complete && bytes<=diskLimit;
}
}
