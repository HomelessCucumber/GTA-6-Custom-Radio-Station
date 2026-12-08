#pragma once

#include "radio_engine.hpp"

namespace fm {

// Finds where the game keeps its radio volume setting: armed by the probe button, it snapshots
// the game's global data when the pause menu opens and again after it closes, and logs the
// values that changed and then stayed put (the setting the player changed in the menu).
void vol_probe_arm(LogFn log);
void vol_probe_tick(LogFn log, bool paused, double dt);

} // namespace fm
