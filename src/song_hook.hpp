#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// Text labels the wheel is given for the Custom song (joaat of the names below).
// Two pairs: the wheel only re-reads the text when the label it gets changes, so every new song
// switches to the other pair (with the new text already in place).
inline constexpr uint32_t kSongTitleLabels[2] = {0xA65AE283u, 0x29B1C018u};    // "GTA6CR_SONG_TITLE", "..._B"
inline constexpr uint32_t kSongArtistLabels[2] = {0xABE8B667u, 0x6834B3B9u};   // "GTA6CR_SONG_ARTIST", "..._B"

bool song_hook_install(LogFn log);
// true while Custom is the station playing in the player's vehicle.
void song_hook_set_custom_playing(bool on);
// Which label pair (0/1) the wheel is given.
void song_hook_set_pair(int pair);

} // namespace fm
