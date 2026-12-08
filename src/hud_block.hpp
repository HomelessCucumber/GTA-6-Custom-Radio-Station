#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// Shared with the companion Luau script (scripts\gta6-custom-radio-bar.luau), which reads it with
// vise.memory.read at one of a few fixed addresses and draws the song progress bar.
#pragma pack(push, 1)
struct HudBlock {
    char     magic[8];      // "G6CRHUD1"
    uint32_t seq;           // bumped on every update
    uint32_t show;          // 1 = draw the bar now (wheel open on Custom's song)
    float    pos_s, len_s;  // song position / length in seconds
    float    x, y, w, h;    // bar rectangle, as fractions of the screen
    uint32_t screen_w, screen_h;   // game window client size in pixels
    uint8_t  fill[4];       // RGBA of the played part
    uint8_t  back[4];       // RGBA of the rest
};
#pragma pack(pop)

// Maps the block at the first free fixed address. Returns null if none could be mapped.
HudBlock* hud_block_create(LogFn log);

} // namespace fm
