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
void set_mixer_volume(const std::vector<std::wstring>& names, float v)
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

void run()
{
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    GlobalSystemMediaTransportControlsSessionManager mgr{nullptr};
    try {
        mgr = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
    } catch (...) {
        L("spotify: Windows media controls aren't available");
        return;
    }
    std::wstring last_key, last_aumid;
    unsigned song_id = 0;
    bool was_active = false, launched = false, logged_none = false;
    float applied_vol = -1.f;
    int last_play = -1;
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
                // Play / pause with the game, the car and the radio.
                const int want = g_want_play ? 1 : 0;
                if (want != last_play) {
                    last_play = want;
                    if (want) s.TryPlayAsync().get(); else s.TryPauseAsync().get();
                }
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
                if (std::fabs(v - applied_vol) > 0.004f) {
                    applied_vol = v;
                    set_mixer_volume(names, v);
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
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
}

void spotify_set_active(bool a) { g_active = a; }
void spotify_set_playing(bool p) { g_want_play = p; }
void spotify_next() { queue([](auto& s) { s.TrySkipNextAsync().get(); }); }
void spotify_prev() { queue([](auto& s) { s.TrySkipPreviousAsync().get(); }); }
void spotify_seek_by(int ms) { g_seek_ms += ms; }
void spotify_set_shuffle(bool on) { queue([on](auto& s) { s.TryChangeShuffleActiveAsync(on).get(); }); }
void spotify_set_volume(float v) { g_volume = v; }

SpotifyState spotify_state()
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_state;
}

} // namespace fm
