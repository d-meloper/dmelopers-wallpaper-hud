#pragma once

#include "../asset_library.hpp"

namespace hud {
// Exact-version preset creation and application share the library transaction.
class PresetManager final {
public:
    template<class Library>
    static LibraryResult execute(Library& owner,const std::string& action,const std::string& id,
        const nlohmann::json& command,const ProbeState& current);
};
} // namespace hud
