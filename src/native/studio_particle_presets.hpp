#pragma once
#include "particle_emitter_json.hpp"
#include "native/domains/persistence/profile_journal.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include <set>

namespace hud {
// Protect the image references of preserved Studio template files from collection.
inline void pinPreservedParticleTemplateImages(const std::filesystem::path& root) noexcept {
    std::vector<std::wstring> paths;
    bool readable=false;
    try {
        const auto path=profile_detail::ioPath(root/L"studio-particle-presets.json");
        if (std::filesystem::exists(path)) {
            if (std::filesystem::file_size(path)>16u*1024u*1024u) throw E_INVALIDARG;
            std::ifstream input(path,std::ios::binary);
            if (!input) throw E_FAIL;
            const auto data=nlohmann::json::parse(input);
            if (data.at("version")!=1 || !data.at("presets").is_array()) throw E_INVALIDARG;
            std::set<std::string> identities;
            for (const auto& item:data.at("presets")) {
                const auto id=item.at("id").get<std::string>();
                const auto name=textWide(item.at("name").get<std::string>());
                if (id.empty() || id.size()>64 || !identities.insert(id).second ||
                    name.empty() || name.size()>120 || name.find(L'\0')!=std::wstring::npos ||
                    std::none_of(name.begin(),name.end(),[](wchar_t c) { return !std::iswspace(c); })) throw E_INVALIDARG;
                auto config=jsonParticleEmitter(item.at("config"));
                if (!config.imagePath.empty()) paths.push_back(std::move(config.imagePath));
            }
        }
        readable=true;
    } catch (...) { paths.clear(); }
    try { registerProfileResources(root,"studio.particle-presets",std::move(paths),0,readable); }
    catch (...) {}
}
}
