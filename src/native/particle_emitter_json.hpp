#pragma once
#include "particle_emitter_component.hpp"
#include "text_codec.hpp"

namespace hud {
inline nlohmann::json particleTuningJson(const ParticleClipTuning& tuning) {
    if (!tuning.valid()) throw E_INVALIDARG;
    auto result=nlohmann::json::object();
    for (const auto& field:particleTuneFields) result[field.key]=tuning[field.field];
    return result;
}
inline ParticleClipTuning jsonParticleTuning(const nlohmann::json& value) {
    if (!value.is_object()) throw E_INVALIDARG;
    ParticleClipTuning result;
    for (const auto& [key,item]:value.items()) {
        const auto field=std::find_if(particleTuneFields.begin(),particleTuneFields.end(),
            [&](const auto& candidate) { return key==candidate.key; });
        if (field==particleTuneFields.end() || !item.is_number()) throw E_INVALIDARG;
        result[field->field]=item.get<double>();
    }
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json particleEmitterJson(const ParticleEmitterComponent& value) {
    if (!value.valid()) throw E_INVALIDARG;
    return {{"imagePath",textUtf8(value.imagePath)},{"count",value.count},{"emissionMs",value.emissionMs},
        {"lifeMinMs",value.lifeMinMs},{"lifeMaxMs",value.lifeMaxMs},
        {"sizeMinDip",value.sizeMinDip},{"sizeMaxDip",value.sizeMaxDip},
        {"tuning",particleTuningJson(value.tuning)},{"sortingLayer",static_cast<std::uint32_t>(value.sortingLayer)},
        {"orderInLayer",value.orderInLayer}};
}
inline ParticleEmitterComponent jsonParticleEmitter(const nlohmann::json& value) {
    if (!value.is_object() || !value.contains("imagePath") ||
        !value.contains("count") || !value.contains("emissionMs") || !value.contains("lifeMinMs") ||
        !value.contains("lifeMaxMs") || !value.contains("sizeMinDip") || !value.contains("sizeMaxDip") ||
        !value.at("imagePath").is_string() || !value.at("sizeMinDip").is_number() ||
        !value.at("sizeMaxDip").is_number()) throw E_INVALIDARG;
    for (const auto& [key,item]:value.items())
        if (key!="imagePath" && key!="count" && key!="emissionMs" && key!="lifeMinMs" && key!="lifeMaxMs" &&
            key!="sizeMinDip" && key!="sizeMaxDip" && key!="tuning" && key!="sortingLayer" && key!="orderInLayer") throw E_INVALIDARG;
    ParticleEmitterComponent result;
    result.imagePath=textWide(value.at("imagePath").get<std::string>());
    result.count=textJsonUnsigned(value.at("count"));result.emissionMs=textJsonUnsigned(value.at("emissionMs"));
    result.lifeMinMs=textJsonUnsigned(value.at("lifeMinMs"));result.lifeMaxMs=textJsonUnsigned(value.at("lifeMaxMs"));
    result.sizeMinDip=value.at("sizeMinDip").get<double>();result.sizeMaxDip=value.at("sizeMaxDip").get<double>();
    if (value.contains("tuning")) result.tuning=jsonParticleTuning(value.at("tuning"));
    if (value.contains("sortingLayer")) result.sortingLayer=static_cast<SortingLayer>(textJsonUnsigned(value.at("sortingLayer")));
    if (value.contains("orderInLayer")) {
        const auto& order=value.at("orderInLayer");
        if (!order.is_number_integer() || (order.is_number_unsigned() &&
            order.get<std::uint64_t>()>static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()))) throw E_INVALIDARG;
        result.orderInLayer=order.get<std::int64_t>();
    }
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
}
