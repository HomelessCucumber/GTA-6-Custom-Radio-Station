#pragma once

#include "radio_engine.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fm {

// Text label used only by the Custom station's wheel entry (joaat("VIP_RADIO_CUSTOM")).
inline constexpr uint32_t kCustomLabel = 0xF60CF1EAu;

// Hooks the game's text dictionary lookup. template_label = a real label whose text object is
// copied as the model for Custom's (it is only read, never changed).
bool text_hook_install(LogFn log, uint32_t template_label);
bool text_hook_have_template();
// Builds Custom's text object once a template has been seen. Returns true when Custom has a name.
bool text_hook_build(LogFn log, const std::string& name);
bool text_hook_ready();
// Stop answering Custom's label (falls back to the game's normal lookup).
void text_hook_disable();
// Diagnostics: count text label lookups for a while, then log them with their text.
void text_hook_trace_start();
std::vector<uint32_t> text_hook_trace_stop(LogFn log, double seconds);
long text_hook_custom_lookups();
// Answer `label` with `text` (UTF-8; empty = stop answering). Needs text_hook_ready().
bool text_hook_set_dynamic(uint32_t label, const std::string& text);
// GetTickCount64() of the last time the game looked up a dynamic label (0 = never).
unsigned long long text_hook_last_lookup_ms(uint32_t label);
// GetTickCount64() of the last frame the radio wheel was on screen (0 = never).
unsigned long long text_hook_wheel_open_ms();

} // namespace fm
