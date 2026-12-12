#pragma once
#include <filesystem>

namespace hud {
// Runs only a bounded compatibility case against its explicit isolated copy.
// This is not the Studio command interface or the normal user profile.
int runCompatibilityCase(const std::filesystem::path& requestPath);
}
