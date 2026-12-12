#pragma once
#include "native/domains/persistence/probe_state.hpp"
namespace hud {
ProbeState minecraftHotbar(const std::filesystem::path& projectRoot,const Screen& screen,ObjectId firstId);
ProbeState minecraftSlot(const std::filesystem::path& projectRoot,const Screen& screen,ObjectId firstId);
// The Block template requires its authoring resources.
std::filesystem::path projectResourceRoot();
}
