#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// The radio wheel's song title / artist lines for Custom (see song_hook.cpp).
bool song_hook_install(LogFn log);
// The vehicle whose radio is playing Custom right now (the 16-byte entity handle), or 0, 0 for none.
void song_hook_set_vehicle(uint64_t lo, uint64_t hi);
// Diagnostics for the tick: logs (once per change) which vehicles the wheel asked about.
void song_hook_report(LogFn log);
// GetTickCount64() of the last time the game was given Custom's song text (0 = never).
unsigned long long song_hook_last_answer_ms();
// GetTickCount64() of the last time the game asked for any station's song text (radio wheel open).
unsigned long long song_hook_last_call_ms();

} // namespace fm
