// spotify.cpp  --  Spotify through Windows' media controls (SMTC) and the per-app volume mixer.
#include "spotify.hpp"

#include <windows.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <psapi.h>
#include <shellapi.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>

#include <algorithm>
#include <vector>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace fm {
namespace {

using namespace winrt::Windows::Media::Control;

LogFn g_log = nullptr;
bool g_in_helper = false;
SpotifyConfig g_cfg;
std::thread g_thread;
std::atomic<bool> g_quit{false};
std::mutex g_mu;
SpotifyState g_state;
std::deque<std::function<void(GlobalSystemMediaTransportControlsSession&)>> g_cmds;
std::atomic<bool> g_active{false}, g_want_play{false};
std::atomic<float> g_volume{1.0f};
std::atomic<int> g_seek_ms{0};

#define L(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

bool is_spotify_app(const std::wstring& aumid) { return lower(aumid).find(L"spotify") != std::wstring::npos; }

bool is_browser(const std::wstring& aumid)
{
    const std::wstring a = lower(aumid);
    for (const wchar_t* b : {L"chrome", L"msedge", L"firefox", L"opera", L"brave", L"vivaldi", L"308046b0af4a39cb"})
        if (a.find(b) != std::wstring::npos) return true;
    return false;
}

// The player's process names in the Windows volume mixer.
std::vector<std::wstring> mixer_names(const std::wstring& aumid)
{
    const std::wstring a = lower(aumid);
    if (is_spotify_app(a)) return {L"spotify.exe"};
    if (a.find(L"msedge") != std::wstring::npos) return {L"msedge.exe"};
    if (a.find(L"firefox") != std::wstring::npos || a.find(L"308046b0af4a39cb") != std::wstring::npos) return {L"firefox.exe"};
    if (a.find(L"opera") != std::wstring::npos) return {L"opera.exe"};
    if (a.find(L"brave") != std::wstring::npos) return {L"brave.exe"};
    if (a.find(L"vivaldi") != std::wstring::npos) return {L"vivaldi.exe"};
    return {L"chrome.exe"};
}

// Sets (or, with restore, puts back) the volume of the player's audio sessions.
void set_mixer_volume(const std::vector<std::wstring>& names, float v, bool unmute = false)
{
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&en))))
        return;
    IMMDevice* dev = nullptr;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &dev))) {
        IAudioSessionManager2* mgr = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&mgr)))) {
            IAudioSessionEnumerator* list = nullptr;
            if (SUCCEEDED(mgr->GetSessionEnumerator(&list))) {
                int count = 0;
                list->GetCount(&count);
                for (int i = 0; i < count; ++i) {
                    IAudioSessionControl* ctl = nullptr;
                    if (FAILED(list->GetSession(i, &ctl))) continue;
                    IAudioSessionControl2* ctl2 = nullptr;
                    if (SUCCEEDED(ctl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctl2)))) {
                        DWORD pid = 0;
                        ctl2->GetProcessId(&pid);
                        wchar_t path[MAX_PATH] = {};
                        if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                            DWORD n = MAX_PATH;
                            QueryFullProcessImageNameW(h, 0, path, &n);
                            CloseHandle(h);
                        }
                        std::wstring exe = lower(path);
                        exe = exe.substr(exe.find_last_of(L'\\') + 1);
                        if (std::find(names.begin(), names.end(), exe) != names.end()) {
                            ISimpleAudioVolume* vol = nullptr;
                            if (SUCCEEDED(ctl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol)))) {
                                vol->SetMasterVolume(std::clamp(v, 0.0f, 1.0f), nullptr);
                                if (unmute) vol->SetMute(FALSE, nullptr);
                                vol->Release();
                            }
                        }
                        ctl2->Release();
                    }
                    ctl->Release();
                }
                list->Release();
            }
            mgr->Release();
        }
        dev->Release();
    }
    en->Release();
}

// Picks the player session: the Spotify app first (unless player=browser), then a browser.
GlobalSystemMediaTransportControlsSession pick(GlobalSystemMediaTransportControlsSessionManager const& mgr)
{
    GlobalSystemMediaTransportControlsSession app{nullptr}, browser{nullptr};
    for (auto const& s : mgr.GetSessions()) {
        const std::wstring id{s.SourceAppUserModelId()};
        if (!app && is_spotify_app(id)) app = s;
        else if (!browser && is_browser(id)) browser = s;
    }
    if (g_cfg.player == "app") return app;
    if (g_cfg.player == "browser") return browser;
    return app ? app : browser;
}

bool start_helper();

void run()
{
    GlobalSystemMediaTransportControlsSessionManager mgr{nullptr};
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        mgr = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
    } catch (winrt::hresult_error const& e) {
        L("spotify: Windows media controls unavailable in this process (0x%08X)", (unsigned)e.code().value);
    } catch (...) {
        L("spotify: Windows media controls unavailable in this process");
    }
    if (!mgr && g_in_helper) {
        // Error 0x80070422 = a Windows service this needs is disabled: list the disabled services.
        if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE)) {
            DWORD need = 0, count = 0, resume = 0;
            EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32 | SERVICE_USER_SERVICE, SERVICE_STATE_ALL, nullptr, 0,
                                  &need, &count, &resume, nullptr);
            std::vector<BYTE> buf(need + 4096);
            resume = 0;
            if (EnumServicesStatusExW(scm, SC_ENUM_PROCESS_INFO, SERVICE_WIN32 | SERVICE_USER_SERVICE, SERVICE_STATE_ALL,
                                      buf.data(), (DWORD)buf.size(), &need, &count, &resume, nullptr)) {
                auto* e = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buf.data());
                std::string off;
                for (DWORD i = 0; i < count; ++i) {
                    SC_HANDLE sv = OpenServiceW(scm, e[i].lpServiceName, SERVICE_QUERY_CONFIG);
                    if (!sv) continue;
                    DWORD n2 = 0;
                    QueryServiceConfigW(sv, nullptr, 0, &n2);
                    std::vector<BYTE> cb(n2 + 16);
                    auto* qc = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(cb.data());
                    if (QueryServiceConfigW(sv, qc, (DWORD)cb.size(), &n2) && qc->dwStartType == SERVICE_DISABLED) {
                        std::string n = narrow(e[i].lpServiceName);
                        if (off.size() + n.size() > 150) { L("spotify: disabled services: %s", off.c_str()); off.clear(); }
                        off += (off.empty() ? "" : ", ") + n;
                    }
                    CloseServiceHandle(sv);
                }
                if (!off.empty()) L("spotify: disabled services: %s", off.c_str());
            }
            CloseServiceHandle(scm);
        }
    }
    if (!mgr) {
        // The game runner blocks them here: run the controller in a small helper process instead.
        if (!g_in_helper && start_helper()) return;
        L("spotify: Windows media controls aren't available, so Spotify can't be controlled");
        return;
    }
    std::wstring last_key, last_aumid;
    unsigned song_id = 0;
    bool was_active = false, launched = false, logged_none = false;
    float applied_vol = -1.f;
    int last_play = -1;
    bool you_paused = false;      // you paused Spotify in the app while Custom played it
    bool seen_playing = false;    // playing at the last look
    bool unmute_next = false;     // unmute it with the next volume change
    ULONGLONG next_poll = 0;

    while (!g_quit) {
        Sleep(50);
        const bool active = g_active.load();
        GlobalSystemMediaTransportControlsSession s{nullptr};
        try { s = pick(mgr); } catch (...) {}

        if (!s) {
            if (active && !logged_none) {
                logged_none = true;
                L("spotify: no Spotify player is open (start the Spotify app, or play something in the web player)");
            }
            if (active && g_cfg.launch && !launched && g_cfg.player != "browser") {
                launched = true;
                ShellExecuteW(nullptr, L"open", L"spotify:", nullptr, nullptr, SW_SHOWMINNOACTIVE);
                L("spotify: starting the Spotify app");
            }
            std::lock_guard<std::mutex> lk(g_mu);
            g_state.found = false;
            g_cmds.clear();
            continue;
        }
        logged_none = false;
        const std::wstring aumid{s.SourceAppUserModelId()};
        if (aumid != last_aumid) {
            last_aumid = aumid;
            L("spotify: using the player '%s'", narrow(aumid).c_str());
            applied_vol = -1.f;
        }
        const auto names = mixer_names(aumid);

        try {
            // Becoming / leaving the source: leaving pauses it and gives the player its full volume back.
            if (active != was_active) {
                was_active = active;
                if (active) {
                    unmute_next = true;   // picked as the source: a Spotify muted in the mixer gets unmuted
                    applied_vol = -1.f;
                }
                if (!active) {
                    s.TryPauseAsync().get();
                    set_mixer_volume(names, 1.0f);
                    applied_vol = -1.f;
                    last_play = -1;
                }
            }
            if (active) {
                // Commands from the game (next, previous, shuffle).
                std::deque<std::function<void(GlobalSystemMediaTransportControlsSession&)>> cmds;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    cmds.swap(g_cmds);
                }
                for (auto& c : cmds) c(s);
                // Play / pause with the game, the car and the radio. Picking Spotify (or Custom becoming heard)
                // starts it; Custom stopping being heard (car radio off, out of range, game paused) pauses it.
                // A pause you make in the Spotify app while Custom plays it is kept until you press play there.
                const int want = g_want_play ? 1 : 0;
                const bool is_playing =
                    s.GetPlaybackInfo().PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                if (last_play == -1) {
                    // Just became the source. At game start (not heard yet) whatever plays is left alone.
                    last_play = want;
                    you_paused = false;
                    if (want && !is_playing) s.TryPlayAsync().get();
                } else if (want != last_play) {
                    last_play = want;
                    if (!want && is_playing) s.TryPauseAsync().get();
                    else if (want && !is_playing && !you_paused) s.TryPlayAsync().get();
                } else if (want && seen_playing && !is_playing) {
                    you_paused = true;   // you paused it in the app while Custom played it
                }
                if (is_playing) you_paused = false;
                seen_playing = is_playing;
                // Scrubbing.
                if (const int ms = g_seek_ms.exchange(0)) {
                    const auto tl = s.GetTimelineProperties();
                    const auto pb = s.GetPlaybackInfo();
                    auto pos = tl.Position();
                    if (pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
                        pos += winrt::clock::now() - tl.LastUpdatedTime();
                    auto target = pos + std::chrono::milliseconds(ms);
                    if (target.count() < 0) target = {};
                    if (target >= tl.EndTime()) s.TrySkipNextAsync().get();
                    else if (!s.TryChangePlaybackPositionAsync(target.count()).get())
                        L("spotify: this player doesn't allow scrubbing");
                }
                // Volume (Custom's volume and the distance fade when you're out of the car).
                const float v = g_volume.load();
                if (std::fabs(v - applied_vol) > 0.004f || unmute_next) {
                    applied_vol = v;
                    set_mixer_volume(names, v, unmute_next);
                    unmute_next = false;
                }
            }

            // Song info and progress for the wheel (a few times a second).
            if (GetTickCount64() >= next_poll) {
                next_poll = GetTickCount64() + 200;
                const auto props = s.TryGetMediaPropertiesAsync().get();
                const auto tl = s.GetTimelineProperties();
                const auto pb = s.GetPlaybackInfo();
                const bool playing = pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                auto pos = tl.Position();
                if (playing) pos += winrt::clock::now() - tl.LastUpdatedTime();
                const std::wstring title{props.Title()}, artist{props.Artist()};
                if (title + L"\n" + artist != last_key) { last_key = title + L"\n" + artist; ++song_id; }
                std::lock_guard<std::mutex> lk(g_mu);
                g_state.found = true;
                g_state.playing = playing;
                g_state.title = narrow(title);
                g_state.artist = narrow(artist);
                g_state.len_s = std::chrono::duration<double>(tl.EndTime() - tl.StartTime()).count();
                g_state.pos_s = std::clamp(std::chrono::duration<double>(pos - tl.StartTime()).count(), 0.0, g_state.len_s);
                g_state.song_id = song_id;
            }
        } catch (...) {
            // The player closed or is busy; try again next round.
        }
    }
    try {
        if (was_active)
            if (auto s = pick(mgr)) set_mixer_volume(mixer_names(std::wstring{s.SourceAppUserModelId()}), 1.0f);
    } catch (...) {}
}

void queue(std::function<void(GlobalSystemMediaTransportControlsSession&)> f)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_cmds.push_back(std::move(f));
}

// ---- helper process (rundll32 "<this .asi>",SpotifyHelper <game pid>) ----------------------
// Shared memory: the game writes the wishes and commands, the helper writes the player state.
enum : LONG { kCmdNext = 1, kCmdPrev = 2, kCmdShuffleOn = 3, kCmdShuffleOff = 4 };
struct Shared {
    volatile LONG active, want_play, seek_ms;
    volatile float volume;
    volatile LONG cmd_w, cmd_r;
    LONG cmds[16];
    volatile LONG state_seq;          // odd while the helper writes the state
    LONG found, playing;
    unsigned song_id;
    double pos_s, len_s;
    char title[256], artist[256];
    volatile LONG log_w;
    char log[16][200];
    volatile ULONGLONG helper_ms;     // helper heartbeat
};
Shared* g_shm = nullptr;
HANDLE g_map = nullptr;
std::thread g_pump;
LONG g_log_r = 0;

std::wstring shm_name(DWORD pid) { return L"Local\\GTA6CustomRadio_Spotify_" + std::to_wstring(pid); }

bool map_shared(DWORD pid, bool create)
{
    g_map = create ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), shm_name(pid).c_str())
                   : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, shm_name(pid).c_str());
    if (!g_map) return false;
    g_shm = static_cast<Shared*>(MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (g_shm && create) { memset(g_shm, 0, sizeof(Shared)); g_shm->volume = 1.0f; }
    return g_shm != nullptr;
}

bool start_helper()
{
    if (!map_shared(GetCurrentProcessId(), true)) return false;
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&start_helper), &self);
    wchar_t path[MAX_PATH * 2] = {}, sys[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH * 2);
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\rundll32.exe\" \"" + path + L"\",SpotifyHelper " +
                       std::to_wstring(GetCurrentProcessId()) + L" " + std::wstring(g_cfg.player.begin(), g_cfg.player.end()) +
                       L" " + (g_cfg.launch ? L"1" : L"0");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        L("spotify: could not start the helper (%lu)", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    L("spotify: controlling Spotify through a helper process");
    // Pump: pass the helper's log lines on to radio.log.
    g_pump = std::thread([] {
        while (!g_quit) {
            Sleep(100);
            while (g_log_r < g_shm->log_w) {
                char line[201];
                memcpy(line, g_shm->log[g_log_r % 16], 200);
                line[200] = 0;
                ++g_log_r;
                L("%s", line);
            }
        }
    });
    return true;
}

void helper_log(const char* fmt, ...)
{
    if (!g_shm) return;
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const LONG i = g_shm->log_w;
    memcpy(g_shm->log[i % 16], buf, sizeof buf);
    InterlockedIncrement(&g_shm->log_w);
}

} // namespace

void spotify_start(LogFn log, const SpotifyConfig& cfg)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_cfg = cfg;
    g_quit = false;
    g_thread = std::thread(run);
}

void spotify_stop()
{
    if (g_shm) { g_shm->active = 0; Sleep(150); }   // the helper pauses Spotify and restores its volume
    g_quit = true;
    if (g_pump.joinable()) g_pump.join();
    if (g_thread.joinable()) g_thread.join();
}

namespace {
void push_cmd(LONG c)
{
    const LONG w = g_shm->cmd_w;
    g_shm->cmds[w % 16] = c;
    InterlockedIncrement(&g_shm->cmd_w);
}
} // namespace

void spotify_set_active(bool a) { if (g_shm) g_shm->active = a; else g_active = a; }
void spotify_set_playing(bool p) { if (g_shm) g_shm->want_play = p; else g_want_play = p; }
void spotify_next() { if (g_shm) push_cmd(kCmdNext); else queue([](auto& s) { s.TrySkipNextAsync().get(); }); }
void spotify_prev() { if (g_shm) push_cmd(kCmdPrev); else queue([](auto& s) { s.TrySkipPreviousAsync().get(); }); }
void spotify_seek_by(int ms) { if (g_shm) InterlockedExchangeAdd(&g_shm->seek_ms, ms); else g_seek_ms += ms; }
void spotify_set_shuffle(bool on)
{
    if (g_shm) push_cmd(on ? kCmdShuffleOn : kCmdShuffleOff);
    else queue([on](auto& s) { s.TryChangeShuffleActiveAsync(on).get(); });
}
void spotify_set_volume(float v) { if (g_shm) g_shm->volume = v; else g_volume = v; }

SpotifyState spotify_state()
{
    if (g_shm) {
        SpotifyState st;
        for (int tries = 0; tries < 4; ++tries) {
            const LONG a = g_shm->state_seq;
            if (a & 1) { Sleep(0); continue; }
            st.found = g_shm->found != 0;
            st.playing = g_shm->playing != 0;
            st.song_id = g_shm->song_id;
            st.pos_s = g_shm->pos_s;
            st.len_s = g_shm->len_s;
            st.title.assign(g_shm->title, strnlen(g_shm->title, 255));
            st.artist.assign(g_shm->artist, strnlen(g_shm->artist, 255));
            if (g_shm->state_seq == a) break;
        }
        return st;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    return g_state;
}

} // namespace fm

// Entry point of the helper process: rundll32 "<plugin>.asi",SpotifyHelper <game pid>.
// It runs the same controller and mirrors everything through the shared memory; it ends with the game.
extern "C" __declspec(dllexport) void CALLBACK SpotifyHelperW(HWND, HINSTANCE, LPWSTR args, int)
{
    using namespace fm;
    const DWORD pid = wcstoul(args, nullptr, 10);
    HANDLE game = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!game || !map_shared(pid, false)) return;
    g_in_helper = true;
    g_log = &helper_log;
    // Arguments: <game pid> <player: auto|app|browser> <launch: 0|1>
    wchar_t player[16] = L"auto";
    int launch = 1;
    swscanf(args, L"%*lu %15ls %d", player, &launch);
    g_cfg.player = narrow(player);
    g_cfg.launch = launch != 0;
    g_quit = false;
    std::thread worker(run);
    LONG cmd_r = 0;
    while (WaitForSingleObject(game, 30) == WAIT_TIMEOUT) {
        g_shm->helper_ms = GetTickCount64();
        g_active = g_shm->active != 0;
        g_want_play = g_shm->want_play != 0;
        g_volume = g_shm->volume;
        if (const LONG ms = InterlockedExchange(&g_shm->seek_ms, 0)) g_seek_ms += ms;
        while (cmd_r < g_shm->cmd_w) {
            const LONG c = g_shm->cmds[cmd_r % 16];
            ++cmd_r;
            if (c == kCmdNext) queue([](auto& s) { s.TrySkipNextAsync().get(); });
            else if (c == kCmdPrev) queue([](auto& s) { s.TrySkipPreviousAsync().get(); });
            else if (c == kCmdShuffleOn || c == kCmdShuffleOff) {
                const bool on = c == kCmdShuffleOn;
                queue([on](auto& s) { s.TryChangeShuffleActiveAsync(on).get(); });
            }
        }
        SpotifyState st;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            st = g_state;
        }
        InterlockedIncrement(&g_shm->state_seq);
        g_shm->found = st.found;
        g_shm->playing = st.playing;
        g_shm->song_id = st.song_id;
        g_shm->pos_s = st.pos_s;
        g_shm->len_s = st.len_s;
        strncpy(g_shm->title, st.title.c_str(), 255);
        g_shm->title[255] = 0;
        strncpy(g_shm->artist, st.artist.c_str(), 255);
        g_shm->artist[255] = 0;
        InterlockedIncrement(&g_shm->state_seq);
    }
    g_active = false;   // pause Spotify and give it its volume back on the way out
    Sleep(400);
    g_quit = true;
    worker.join();
    CloseHandle(game);
}

namespace fm {

} // namespace fm
