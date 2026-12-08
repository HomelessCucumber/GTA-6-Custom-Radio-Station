// text_hook.cpp  --  give the Custom station its own wheel name (no other text is touched).
//
// Found in game_scarlett_master.exe (1.0.2.1):
//   0x375D280  GetText(ctx, labelHash, flag)            -> text source, then source->vfunc[1]
//   0x37580D0  FindTextSource(ctx, labelHash, ...)      (locked by 0xAB444B8)
//   0x3758400  walk loaded text dictionaries             -> calls 0x4FFE10 per dictionary
//   0x4FFE10   DictLookup(u32 dictionary, u32 labelHash) -> text object*, or null
//              (swiss table: 16-byte groups, entries {u32 hash, ..., object* at +8}); one caller.
//
// The PS5 mod hooked text lookup for the borrowed label and rewrote the string. Here 0x4FFE10 is
// hooked instead: a NEW label (kCustomLabel) returns a private copy of a real text object whose
// string pointer points at the user's name. Every other label goes straight to the original
// function, so no station's text is modified.

#include "text_hook.hpp"
#include "wheel_probe.hpp"

#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>

namespace fm {
namespace {

constexpr uintptr_t kDictLookupRva = 0x4FFE10;
constexpr uint8_t kPrologue[14] = {0x56, 0x48, 0x83, 0xEC, 0x20, 0x89, 0xC8, 0xF7, 0xD0, 0xA9, 0xFF, 0xFF, 0x3F, 0x00};

using DictLookupFn = void*(__fastcall*)(uint32_t dict, uint32_t hash);
DictLookupFn g_orig = nullptr;
std::atomic<void*> g_template{nullptr};   // a real text object (for the template label)
std::atomic<void*> g_fake{nullptr};       // our object for kCustomLabel
uint32_t g_template_label = 0;
uint8_t* g_mem = nullptr;                 // fake object at +0, name at +0x400
bool g_installed = false;
int g_kind = 0;                           // template text: 1 = UTF-8, 2 = UTF-16

// Labels whose text changes at run time (the Custom song's title and artist).
constexpr int kDynSlots = 4;
struct DynSlot {
    std::atomic<uint32_t> label{0};
    std::atomic<void*> obj{nullptr};
    std::atomic<unsigned long long> last_ms{0};
    int next = 0;                         // which of the two buffers to write next
};
DynSlot g_dyn[kDynSlots];
constexpr uint32_t kWheelOpenLabel = 0x6CE078BDu;   // "Open": asked for every frame while the radio wheel is up
std::atomic<unsigned long long> g_open_ms{0};
uint8_t* g_dyn_mem = nullptr;             // kDynSlots x 2 x 0x800: {object 0x10, text}

// Diagnostics: which text labels are looked up (and how often) during a short window.
constexpr int kTraceSlots = 8192;
std::atomic<bool> g_trace_on{false};
volatile LONG g_trace_hash[kTraceSlots];
volatile LONG g_trace_count[kTraceSlots];
void* volatile g_trace_obj[kTraceSlots];
constexpr int kStackCells = 768;
uint64_t g_trace_stack[kTraceSlots][16];   // game-code return addresses seen on the 10th lookup
uintptr_t g_game_lo = 0;
volatile LONG g_custom_lookups = 0;

bool rd(uintptr_t a, void* out, size_t n);

void trace_record(uint32_t hash, void* obj, void** sp)
{
    uint32_t i = (hash * 2654435761u) & (kTraceSlots - 1);
    for (int n = 0; n < 64; ++n, i = (i + 1) & (kTraceSlots - 1)) {
        const LONG cur = g_trace_hash[i];
        if (cur == (LONG)hash || (cur == 0 && InterlockedCompareExchange(&g_trace_hash[i], (LONG)hash, 0) == 0) ||
            g_trace_hash[i] == (LONG)hash) {
            if (InterlockedIncrement(&g_trace_count[i]) == 10 && g_game_lo) {
                // Busy label: remember which game code asked for it (return addresses on the stack).
                // Keep only addresses inside the game's code section (.text ends at 0x5F40966), no repeats.
                int k = 0;
                for (int c = 0; c < kStackCells && k < 16; ++c) {
                    uint64_t v = 0;
                    if (!rd((uintptr_t)(sp + c), &v, 8)) break;
                    if (v < g_game_lo + 0x1000 || v >= g_game_lo + 0x5F40966ull) continue;
                    const uint64_t rva = v - g_game_lo;
                    bool dup = false;
                    for (int d = 0; d < k; ++d) dup |= g_trace_stack[i][d] == rva;
                    if (!dup) g_trace_stack[i][k++] = rva;
                }
            }
            if (obj && !g_trace_obj[i]) g_trace_obj[i] = obj;
            return;
        }
    }
}

void* __fastcall detour(uint32_t dict, uint32_t hash)
{
    if (hash == kCustomLabel) InterlockedIncrement(&g_custom_lookups);
    if (hash == kCustomLabel) {
        if (void* f = g_fake.load()) return f;
    }
    if (hash == kWheelOpenLabel) g_open_ms.store(GetTickCount64(), std::memory_order_relaxed);
    for (auto& d : g_dyn) {
        if (d.label.load(std::memory_order_relaxed) == hash) {
            d.last_ms.store(GetTickCount64(), std::memory_order_relaxed);
            if (void* o = d.obj.load()) return o;
        }
    }
    void* r = g_orig(dict, hash);
    if (r && hash == g_template_label && !g_template.load()) g_template = r;
    if (g_trace_on.load(std::memory_order_relaxed))
        trace_record(hash, r, reinterpret_cast<void**>(_AddressOfReturnAddress()));
    return r;
}

bool rd(uintptr_t a, void* out, size_t n)
{
    if (a < 0x10000) return false;
    __try { memcpy(out, reinterpret_cast<const void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// NUL-terminated printable text (UTF-8) or UTF-16 at p? Returns 1 = UTF-8, 2 = UTF-16, 0 = no.
int text_kind(uintptr_t p, char* preview, size_t pn)
{
    uint8_t b[128];
    if (p < 0x10000 || p > 0x7FFFFFFFFFFFull || !rd(p, b, sizeof b)) return 0;
    size_t n = 0;
    while (n < sizeof b && b[n] && (b[n] >= 0x20 || b[n] == '\t')) ++n;
    if (n >= 2 && n < sizeof b && b[n] == 0) {
        snprintf(preview, pn, "%.*s", (int)n, reinterpret_cast<char*>(b));
        return 1;
    }
    size_t w = 0;
    while (w * 2 + 1 < sizeof b && b[w * 2 + 1] == 0 && b[w * 2] >= 0x20) ++w;
    if (w >= 2 && w * 2 + 1 < sizeof b && b[w * 2] == 0 && b[w * 2 + 1] == 0) {
        size_t k = 0;
        for (; k < w && k + 1 < pn; ++k) preview[k] = (char)b[k * 2];
        preview[k] = 0;
        return 2;
    }
    return 0;
}

} // namespace

bool text_hook_install(LogFn L, uint32_t template_label)
{
    if (g_installed) return true;
    uint8_t* base = find_game_base();
    if (!base) { L("text: game image not found"); return false; }
    uint8_t* target = base + kDictLookupRva;
    uint8_t cur[14] = {};
    if (!rd((uintptr_t)target, cur, 14) || memcmp(cur, kPrologue, 14) != 0) {
        L("text: dictionary lookup not where expected (different game build?), using fallback name");
        return false;
    }
    g_template_label = template_label;
    g_mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!g_mem) { L("text: alloc failed"); return false; }

    // Trampoline: the 14 original bytes, then jmp [rip] back to target+14.
    uint8_t* tramp = g_mem + 0x1000;
    memcpy(tramp, kPrologue, 14);
    const uint8_t jmp_abs[6] = {0xFF, 0x25, 0, 0, 0, 0};
    memcpy(tramp + 14, jmp_abs, 6);
    const uint64_t back = (uint64_t)(uintptr_t)(target + 14);
    memcpy(tramp + 20, &back, 8);
    g_orig = reinterpret_cast<DictLookupFn>(tramp);

    // Patch: jmp [rip] -> detour (exactly 14 bytes, over whole instructions).
    uint8_t patch[14];
    memcpy(patch, jmp_abs, 6);
    const uint64_t to = (uint64_t)(uintptr_t)&detour;
    memcpy(patch + 6, &to, 8);
    DWORD old = 0;
    if (!VirtualProtect(target, 14, PAGE_EXECUTE_READWRITE, &old)) { L("text: VirtualProtect failed"); return false; }
    memcpy(target, patch, 14);
    FlushInstructionCache(GetCurrentProcess(), target, 14);
    DWORD tmp;
    VirtualProtect(target, 14, old, &tmp);
    g_installed = true;
    L("text: hooked dictionary lookup at game+%X; Custom label %08X", (unsigned)kDictLookupRva, kCustomLabel);
    return true;
}

long text_hook_custom_lookups() { return g_custom_lookups; }

void text_hook_trace_start()
{
    g_game_lo = (uintptr_t)find_game_base();
    for (int i = 0; i < kTraceSlots; ++i) {
        g_trace_hash[i] = 0; g_trace_count[i] = 0; g_trace_obj[i] = nullptr;
        for (auto& v : g_trace_stack[i]) v = 0;
    }
    g_trace_on = true;
}

std::vector<uint32_t> text_hook_trace_stop(LogFn L, double seconds)
{
    g_trace_on = false;
    struct Row { uint32_t hash; long count; uintptr_t obj; int slot; };
    static Row rows[kTraceSlots];
    int n = 0;
    for (int i = 0; i < kTraceSlots; ++i)
        if (g_trace_hash[i]) rows[n++] = {(uint32_t)g_trace_hash[i], g_trace_count[i], (uintptr_t)g_trace_obj[i], i};
    // Most frequent first.
    for (int a = 0; a < n; ++a)
        for (int b = a + 1; b < n; ++b)
            if (rows[b].count > rows[a].count) { Row t = rows[a]; rows[a] = rows[b]; rows[b] = t; }
    L("texttrace: %d labels looked up in %.1f s", n, seconds);
    for (int i = 0; i < n && i < 120; ++i) {
        char text[96] = "(none)";
        if (rows[i].obj) {
            uint64_t sp = 0;
            if (rd(rows[i].obj + 8, &sp, 8)) text_kind((uintptr_t)sp, text, sizeof text);
        }
        L("texttrace: %08X x%-5ld %s%s", rows[i].hash, rows[i].count, text,
          rows[i].hash == kCustomLabel ? "   <== Custom's name" : "");
        if (rows[i].count >= 10) {
            const uint64_t* st = g_trace_stack[rows[i].slot];
            char line[256];
            int p = 0;
            for (int k = 0; k < 16 && st[k]; ++k) p += snprintf(line + p, sizeof line - p, " %llX", (unsigned long long)st[k]);
            line[p] = 0;
            L("texttrace:     callers:%s", line);
        }
    }
    // Labels the wheel keeps asking for (per-frame text such as the current song's title/artist).
    std::vector<uint32_t> busy;
    for (int i = 0; i < n; ++i)
        if (rows[i].count >= 15 && rows[i].hash != 0x6CE078BDu) busy.push_back(rows[i].hash);
    return busy;
}

bool text_hook_have_template() { return g_template.load() != nullptr; }
bool text_hook_ready() { return g_fake.load() != nullptr; }
void text_hook_disable() { g_fake = nullptr; }

bool text_hook_build(LogFn L, const std::string& name)
{
    if (g_fake.load()) return true;
    const uintptr_t t = (uintptr_t)g_template.load();
    if (!t || name.empty()) return false;
    uint8_t obj[0x100] = {};
    if (!rd(t, obj, sizeof obj)) { L("text: template object unreadable"); return false; }
    for (int off = 0; off < 0x40; off += 16) {
        L("text: template +%02X: %016llx %016llx", off, *reinterpret_cast<unsigned long long*>(obj + off),
          *reinterpret_cast<unsigned long long*>(obj + off + 8));
    }
    // Text objects are { vtable (in the game image), const char* text }: on 1.0.2.1 the text is at +8.
    const uintptr_t base = (uintptr_t)find_game_base();
    const uint64_t vt = *reinterpret_cast<uint64_t*>(obj);
    if (!base || vt < base || vt >= base + 0x10000000ull) {
        L("text: template object has no vtable at +0 (%llx); using fallback name", (unsigned long long)vt);
        return false;
    }
    const int field = 8;
    char preview[96] = {};
    const int kind = text_kind((uintptr_t)*reinterpret_cast<uint64_t*>(obj + field), preview, sizeof preview);
    if (!kind) { L("text: template +8 is not text; using fallback name"); return false; }
    L("text: template text at +%02X (%s): \"%s\"", field, kind == 1 ? "UTF-8" : "UTF-16", preview);

    uint8_t* fake = g_mem;
    uint8_t* str = g_mem + 0x400;
    memset(g_mem, 0, 0x1000);
    memcpy(fake, obj, 0x10);   // vtable + text pointer only
    if (kind == 1) {
        strncpy(reinterpret_cast<char*>(str), name.c_str(), 0x3FF);
    } else {
        const int n = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), -1, reinterpret_cast<wchar_t*>(str), 0x1FF);
        if (n <= 0) return false;
    }
    const uint64_t sp = (uint64_t)(uintptr_t)str;
    memcpy(fake + field, &sp, 8);
    g_kind = kind;
    g_fake = fake;
    L("text: Custom label %08X now reads \"%s\"", kCustomLabel, name.c_str());
    return true;
}

bool text_hook_set_dynamic(uint32_t label, const std::string& text)
{
    if (!g_kind || !g_fake.load()) return false;
    if (!g_dyn_mem) {
        g_dyn_mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kDynSlots * 2 * 0x800, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_dyn_mem) return false;
    }
    int slot = -1;
    for (int i = 0; i < kDynSlots && slot < 0; ++i)
        if (g_dyn[i].label.load() == label) slot = i;
    for (int i = 0; i < kDynSlots && slot < 0; ++i)
        if (g_dyn[i].label.load() == 0) { slot = i; g_dyn[i].label = label; }
    if (slot < 0) return false;
    DynSlot& d = g_dyn[slot];
    if (text.empty()) { d.obj = nullptr; return true; }

    // Write the buffer the game is NOT reading, then switch to it.
    uint8_t* o = g_dyn_mem + (slot * 2 + d.next) * 0x800;
    d.next ^= 1;
    uint8_t* str = o + 0x10;
    memset(o, 0, 0x800);
    memcpy(o, g_fake.load(), 8);   // the template's vtable
    if (g_kind == 1) {
        strncpy(reinterpret_cast<char*>(str), text.c_str(), 0x7EF);
    } else if (MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, reinterpret_cast<wchar_t*>(str), 0x3F7) <= 0) {
        return false;
    }
    const uint64_t sp = (uint64_t)(uintptr_t)str;
    memcpy(o + 8, &sp, 8);
    d.obj = o;
    return true;
}

unsigned long long text_hook_wheel_open_ms() { return g_open_ms.load(); }

unsigned long long text_hook_last_lookup_ms(uint32_t label)
{
    for (auto& d : g_dyn)
        if (d.label.load() == label) return d.last_ms.load();
    return 0;
}

} // namespace fm
