#pragma once

#include "../asset_library.hpp"

namespace hud {
struct AssetUpdateBatch;
// Asset policy operates only inside the library worker's current transaction.
class AssetManager final {
public:
    template<class Library>
    static LibraryResult execute(Library& owner,const std::string& action,const std::string& id,
        const nlohmann::json& command,const ProbeState& current,const std::vector<ObjectId>& selection);
private:
    template<class Library>
    static LibraryResult executeImpl(Library& owner,const std::string& action,const std::string& id,
        const nlohmann::json& command,const ProbeState& current,const std::vector<ObjectId>& selection,
        AssetUpdateBatch* batch);
    template<class Library>
    static LibraryResult updateAll(Library& owner,const std::string& action,const std::string& id,
        const nlohmann::json& command,const ProbeState& current);
};
} // namespace hud
