// vol_probe.cpp  --  diagnostics: locate the game's radio volume setting (read only).
#include "vol_probe.hpp"
#include "wheel_probe.hpp"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <vector>

namespace fm {
namespace {

constexpr uintptr_t kDataRva = 0x67E2000, kDataSize = 0x43EC398;   // .data (+ bss)
constexpr uintptr_t kRadioObjRva = 0xAB5CDF8;                      // audRadioAudioEntity*
constexpr size_t kRadioObjSize = 0x8000;

struct Region { uintptr_t addr; size_t size; const char* name; };

int g_state = 0;          // 0 off, 1 armed (waiting for pause), 2 paused, 3 resumed (settle), 4 resumed (check)
double g_t = 0;
std::vector<Region> g_regions;
std::vector<std::vector<uint8_t>> g_a, g_b;

void snap(std::vector<std::vector<uint8_t>>& out)
{
    out.resize(g_regions.size());
    for (size_t i = 0; i < g_regions.size(); ++i) {
        out[i].assign(g_regions[i].size, 0);
        for (size_t off = 0; off < g_regions[i].size; off += 0x1000) {
            const size_t n = std::min<size_t>(0x1000, g_regions[i].size - off);
            __try { memcpy(out[i].data() + off, reinterpret_cast<const void*>(g_regions[i].addr + off), n); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
}

bool settingish(float f) { return std::isfinite(f) && f >= 0.f && f <= 100.f; }

void report(LogFn L)
{
    std::vector<std::vector<uint8_t>> c;
    snap(c);
    int shown = 0, total = 0;
    for (size_t r = 0; r < g_regions.size(); ++r) {
        const auto &A = g_a[r], &B = g_b[r], &C = c[r];
        for (size_t off = 0; off + 4 <= A.size(); off += 4) {
            uint32_t a, b, cc;
            memcpy(&a, &A[off], 4); memcpy(&b, &B[off], 4); memcpy(&cc, &C[off], 4);
            if (a == b || b != cc) continue;   // must change in the menu and then stay
            float fa, fb;
            memcpy(&fa, &a, 4); memcpy(&fb, &b, 4);
            const bool fl = settingish(fa) && settingish(fb) && (fa != 0.f || fb != 0.f) &&
                            ((a & 0x7F800000) != 0 || a == 0) && ((b & 0x7F800000) != 0 || b == 0);
            const bool in = a <= 100 && b <= 100;
            if (!fl && !in) continue;
            ++total;
            if (shown < 120) {
                ++shown;
                if (fl) L("volprobe: %s+%06zX  float %.4f -> %.4f", g_regions[r].name, off, fa, fb);
                else    L("volprobe: %s+%06zX  int %u -> %u", g_regions[r].name, off, a, b);
            }
        }
    }
    L("volprobe: %d candidate(s)%s", total, total > shown ? " (first 120 shown)" : "");
    g_a.clear(); g_b.clear();
    g_a.shrink_to_fit(); g_b.shrink_to_fit();
}

} // namespace

void vol_probe_arm(LogFn L)
{
    uint8_t* base = find_game_base();
    if (!base) return;
    g_regions.clear();
    g_regions.push_back({(uintptr_t)base + kDataRva, kDataSize, "data"});
    uintptr_t radio = 0;
    __try { radio = *reinterpret_cast<uintptr_t*>(base + kRadioObjRva); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (radio) g_regions.push_back({radio, kRadioObjSize, "radio"});
    g_state = 1;
    L("volprobe: armed - pause the game, change the RADIO / MUSIC volume in the audio settings, then resume");
}

void vol_probe_tick(LogFn L, bool paused, double dt)
{
    switch (g_state) {
    case 1:
        if (!paused) { g_t -= dt; if (g_t <= 0) { snap(g_a); g_t = 1.0; } }   // fresh "before" each second
        else if (!g_a.empty()) { g_state = 2; L("volprobe: paused, waiting for resume"); }
        break;
    case 2:
        if (!paused) { g_state = 3; g_t = 1.0; }
        break;
    case 3:
        if ((g_t -= dt) <= 0) { snap(g_b); g_state = 4; g_t = 1.5; }
        break;
    case 4:
        if ((g_t -= dt) <= 0) { report(L); g_state = 0; }
        break;
    }
}

} // namespace fm
