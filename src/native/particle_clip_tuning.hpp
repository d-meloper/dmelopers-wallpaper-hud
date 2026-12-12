#pragma once
#include <array>
#include <cmath>
#include <cstddef>

namespace hud {
enum class ParticleTune : std::size_t {
    Speed,AllowOverlap,GapFraction,GapMaxDip,CloudBaseHeight,CloudMaxHeight,SizeExponent,
    CenterWeight,EdgeCount,EdgeBand,OpacityMin,OpacityMax,FadeIn,FadeOut,PlacementAttempts,ParticleSpeedMin,ParticleSpeedMax,Count
};
struct ParticleTuneField {
    ParticleTune field;
    const char* key;
    const wchar_t* label;
    double initial,minimum,maximum; // Suggested editing ranges; never admission limits.
    bool integer{};
};
inline constexpr std::array<ParticleTuneField,static_cast<std::size_t>(ParticleTune::Count)> particleTuneFields{{
    {ParticleTune::Speed,"speed",L"재생 배속",1.3999999999999999,0.25,8},
    {ParticleTune::AllowOverlap,"allowOverlap",L"겹침 허용",1,0,1,true},
    {ParticleTune::GapFraction,"gapFraction",L"화면 기준 간격 비율",0.021999999999999999,0,0.15},
    {ParticleTune::GapMaxDip,"gapMaxDip",L"간격 상한 (DIP)",0,0,128},
    {ParticleTune::CloudBaseHeight,"cloudBaseHeight",L"무리 기본 높이 비율",0.69999999999999996,0,3},
    {ParticleTune::CloudMaxHeight,"cloudMaxHeight",L"무리 최대 높이 비율",4,0.1,5},
    {ParticleTune::SizeExponent,"sizeExponent",L"크기 분포 지수",1,0.1,4},
    {ParticleTune::CenterWeight,"centerWeight",L"중앙 집중도",1,0,1},
    {ParticleTune::EdgeCount,"edgeCount",L"가장자리 입자 수",4,0,64,true},
    {ParticleTune::EdgeBand,"edgeBand",L"가장자리 구간 비율",0.10000000000000001,0.02,0.4},
    {ParticleTune::OpacityMin,"opacityMin",L"최소 불투명도",0.90000000000000002,0,1},
    {ParticleTune::OpacityMax,"opacityMax",L"최대 불투명도",1,0,1},
    {ParticleTune::FadeIn,"fadeIn",L"페이드 인 비율",0.029999999999999999,0.001,0.3},
    {ParticleTune::FadeOut,"fadeOut",L"페이드 아웃 비율",0.029999999999999999,0.001,0.3},
    {ParticleTune::PlacementAttempts,"placementAttempts",L"배치 시도 수",96,1,256,true},
    {ParticleTune::ParticleSpeedMin,"particleSpeedMin",L"입자 최소 배속",0.59999999999999998,0.1,4},
    {ParticleTune::ParticleSpeedMax,"particleSpeedMax",L"입자 최대 배속",1.5,0.1,4}
}};
struct ParticleClipTuning {
    std::array<double,particleTuneFields.size()> values{};
    ParticleClipTuning() noexcept { for (const auto& field:particleTuneFields) (*this)[field.field]=field.initial; }
    double& operator[](ParticleTune field) noexcept { return values[static_cast<std::size_t>(field)]; }
    double operator[](ParticleTune field) const noexcept { return values[static_cast<std::size_t>(field)]; }
    bool valid() const noexcept {
        for (const auto& field:particleTuneFields) {
            const auto value=(*this)[field.field];
            if (!std::isfinite(value) || (field.integer && std::floor(value)!=value)) return false;
        }
        return (*this)[ParticleTune::Speed]>0 &&
            (*this)[ParticleTune::ParticleSpeedMin]>0 &&
            (*this)[ParticleTune::ParticleSpeedMin]<=(*this)[ParticleTune::ParticleSpeedMax] &&
            (*this)[ParticleTune::CloudBaseHeight]<=(*this)[ParticleTune::CloudMaxHeight] &&
            (*this)[ParticleTune::OpacityMin]<=(*this)[ParticleTune::OpacityMax];
    }
    bool operator==(const ParticleClipTuning&) const=default;
};
}
