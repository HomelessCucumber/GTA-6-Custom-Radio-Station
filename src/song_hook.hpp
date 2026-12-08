#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// Text labels the wheel is given for the Custom song (joaat of the names below).
inline constexpr uint32_t kSongTitleLabel = 0xA65AE283u;    // "GTA6CR_SONG_TITLE"
inline constexpr uint32_t kSongArtistLabel = 0xABE8B667u;   // "GTA6CR_SONG_ARTIST"

bool song_hook_install(LogFn log);
// true while Custom is the station playing in the player's vehicle.
void song_hook_set_custom_playing(bool on);

} // namespace fm
