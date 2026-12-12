#pragma once
#include "settings_system.hpp"

namespace hud {
// Existing callers keep their source-level host name during the native migration.
using SettingsWindow = SettingsSystem;
}
