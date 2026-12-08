// song_hook.cpp  --  let the radio wheel show the Custom song's title and artist.
//
// Found in game_scarlett_master.exe (1.0.2.1): the wheel script calls
//   AUDIO::_FIND_ENTITY_RADIO_SONG_TEXT   (impl 0x4C0BBD0)  -> joaat("<textId>S")
//   AUDIO::_FIND_ENTITY_RADIO_ARTIST_TEXT (impl 0x4C0BD00)  -> joaat("<textId>A")
// with the vehicle, then shows those text labels (e.g. 1415S "Payback" / 1415A "SLAYER").
// Custom has no game tracks, so both return 0 for it. These hooks call the game first and only
// when it found nothing AND Custom is the station playing do they return Custom's own labels,
// which the text hook answers with the current file's tags. Other stations are never touched.

#include "song_hook.hpp"
#include "wheel_probe.hpp"

#include <windows.h>

#include <atomic>
#include <cstring>

namespace fm {
namespace {

// push rsi; sub rsp,50h; mov rax,[rcx]; mov rcx,[rcx+8]; mov [rsp+28h],rax  (17 bytes, no RIP-relative)
constexpr uint8_t kPrologue[17] = {0x56, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x01, 0x48,
                                   0x8B, 0x49, 0x08, 0x48, 0x89, 0x44, 0x24, 0x28};
constexpr uintptr_t kSongRva = 0x4C0BBD0;
constexpr uintptr_t kArtistRva = 0x4C0BD00;

using TextFn = int(__fastcall*)(void* entity);
TextFn g_song_orig = nullptr;
TextFn g_artist_orig = nullptr;
std::atomic<bool> g_custom_playing{false};
std::atomic<int> g_pair{0};
bool g_installed = false;

int __fastcall song_detour(void* e)
{
    const int r = g_song_orig(e);
    return (r == 0 && g_custom_playing.load(std::memory_order_relaxed)) ? (int)kSongTitleLabels[g_pair.load(std::memory_order_relaxed)] : r;
}

int __fastcall artist_detour(void* e)
{
    const int r = g_artist_orig(e);
    return (r == 0 && g_custom_playing.load(std::memory_order_relaxed)) ? (int)kSongArtistLabels[g_pair.load(std::memory_order_relaxed)] : r;
}

bool rd(uintptr_t a, void* out, size_t n)
{
    __try { memcpy(out, reinterpret_cast<const void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void* hook(uint8_t* target, void* detour, uint8_t* tramp)
{
    const uint8_t jmp_abs[6] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(tramp, kPrologue, 17);
    memcpy(tramp + 17, jmp_abs, 6);
    const uint64_t back = (uint64_t)(uintptr_t)(target + 17);
    memcpy(tramp + 23, &back, 8);

    uint8_t patch[17];
    memcpy(patch, jmp_abs, 6);
    const uint64_t to = (uint64_t)(uintptr_t)detour;
    memcpy(patch + 6, &to, 8);
    patch[14] = patch[15] = patch[16] = 0x90;
    DWORD old = 0;
    if (!VirtualProtect(target, 17, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    memcpy(target, patch, 17);
    FlushInstructionCache(GetCurrentProcess(), target, 17);
    DWORD tmp;
    VirtualProtect(target, 17, old, &tmp);
    return tramp;
}

} // namespace

bool song_hook_install(LogFn L)
{
    if (g_installed) return true;
    uint8_t* base = find_game_base();
    if (!base) return false;
    uint8_t* song = base + kSongRva;
    uint8_t* artist = base + kArtistRva;
    uint8_t a[17] = {}, b[17] = {};
    if (!rd((uintptr_t)song, a, 17) || !rd((uintptr_t)artist, b, 17) || memcmp(a, kPrologue, 17) != 0 ||
        memcmp(b, kPrologue, 17) != 0) {
        L("song: song/artist text functions not where expected; the wheel won't show Custom's song");
        return false;
    }
    uint8_t* tramp = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!tramp) return false;
    g_song_orig = reinterpret_cast<TextFn>(tramp);
    g_artist_orig = reinterpret_cast<TextFn>(tramp + 0x40);
    if (!hook(song, (void*)&song_detour, tramp) || !hook(artist, (void*)&artist_detour, tramp + 0x40)) {
        L("song: could not patch the song text functions");
        return false;
    }
    g_installed = true;
    L("song: hooked radio song/artist text (labels %08X / %08X, used only while Custom plays)", kSongTitleLabels[0],
      kSongArtistLabels[0]);
    return true;
}

void song_hook_set_custom_playing(bool on) { g_custom_playing = on; }
void song_hook_set_pair(int pair) { g_pair = pair & 1; }

} // namespace fm
