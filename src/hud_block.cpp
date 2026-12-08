// hud_block.cpp  --  hand the song progress to the Luau bar script through fixed-address memory.
#include "hud_block.hpp"

#include <windows.h>

#include <cstring>

namespace fm {

// The Luau script tries these same addresses in order and uses the one with the magic.
static const uint64_t kAddrs[] = {0x3C6D0000000ull, 0x5C6D0000000ull, 0x7C6D0000000ull, 0x1C6D0000000ull};

HudBlock* hud_block_create(LogFn L)
{
    for (const uint64_t a : kAddrs) {
        void* p = VirtualAlloc(reinterpret_cast<void*>(a), 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p != reinterpret_cast<void*>(a)) {
            if (p) VirtualFree(p, 0, MEM_RELEASE);
            continue;
        }
        auto* b = static_cast<HudBlock*>(p);
        memset(b, 0, sizeof *b);
        memcpy(b->magic, "G6CRHUD1", 8);
        L("hud: progress block at %llX (for gta6-custom-radio-bar.luau)", (unsigned long long)a);
        return b;
    }
    L("hud: could not map the progress block; the song bar won't show");
    return nullptr;
}

} // namespace fm
