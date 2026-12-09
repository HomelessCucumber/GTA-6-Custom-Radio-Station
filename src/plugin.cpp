// plugin.cpp  --  GTA6 Custom Radio, a VISE plugin (GTA VI 1.0.2.1, PC runners)
//
// Built on mastersword64/GTA6-FM (PS5 payload), ported to a VISE .asi plugin.
//
// What changed from the PS5 version and why:
//   * PS5 game hooks (radio-wheel clone, silent-audio cave, name-capture cave, pad reads) used
//     hard-coded PPSA38500 eboot addresses. PC runners execute the Xbox build of 1.0.2.1, where
//     every one of those addresses is different, so none of them are used here.
//   * Instead the game side uses VISE's verified natives:
//       PLAYER_PED_ID / GET_VEHICLE_PED_IS_USING   -> "am I in a vehicle"
//       AUDIO::_SET_ENTITY_RADIO_VOLUME (h,f32,b)  -> silence the car radio while Custom plays
//       AUDIO::_GET_PLAYER_RADIO_STATION_HASH (->u32) -> optional "Radio Off = Custom" mode
//   * Audio plays straight from the game process (waveOut), see radio_engine.cpp.
//
// Files (created on first run next to the plugin):   plugins\gta6-custom-radio\
//   radio.ini     settings + key/button bindings
//   music\        your own mp3 / flac / wav / ogg files (sub-folders scanned)
//   radio.log     this plugin's log (also mirrored into vise.log)

#include "radio_engine.hpp"
#include "wheel_probe.hpp"
#include "wheel_inject.hpp"
#include "text_hook.hpp"
#include "meta_hook.hpp"
#include "song_hook.hpp"
#include "overlay.hpp"
#include "radio_volume_hook.hpp"
#include "youtube.hpp"
#include "spotify.hpp"

#include <vise_game.hpp>

#include <windows.h>
#include <xinput.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace {

namespace N = vise::natives;

// ---- logging (thread-safe; worker thread lines are forwarded to vise.log from the tick) ------
vise::Host g_host(nullptr);
std::mutex g_log_mx;
std::deque<std::string> g_log_queue;
FILE* g_log_file = nullptr;

void logf(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(g_log_mx);
    if (g_log_file) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        std::fprintf(g_log_file, "[%02d:%02d:%02d] %s\n", t.wHour, t.wMinute, t.wSecond, buf);
        std::fflush(g_log_file);
    }
    if (g_log_queue.size() < 256) g_log_queue.emplace_back(buf);
}

void flush_log_to_host()
{
    std::deque<std::string> q;
    {
        std::lock_guard<std::mutex> lk(g_log_mx);
        q.swap(g_log_queue);
    }
    for (auto& s : q) g_host.log(VISE_LOG_INFO, s);
}

// ---- config ------------------------------------------------------------------------------
struct Config {
    bool radio_off_mode = false;     // mode=radio_off
    bool wheel_mode = true;          // mode=wheel: Custom station on the radio wheel
    std::string station_name = "Custom";
    bool silence_clone = true;
    bool custom_text = true;
    int  station_icon = 0;
    bool mute_game_radio = true;
    bool shuffle = true;
    int  volume = 35;
    int  start_station = 0;
    bool pause_unfocused = true;
    bool show_song = true;               // put the song playing on Custom in its wheel label
    bool song_lines = true;              // the wheel's own song title / artist lines for Custom
    std::string wheel_text = "{station}";   // Custom's wheel label while a song plays
    int  song_max_chars = 40;            // longest title / artist / song text on the wheel (0 = no limit)
    int  key_toggle = VK_F8, key_pause = VK_PAUSE, key_next = VK_NEXT, key_prev = VK_PRIOR;
    int  key_next_track = VK_END, key_prev_track = VK_HOME;
    int  key_vol_up = VK_OEM_6, key_vol_down = VK_OEM_4;
    WORD pad_toggle = 0;   // not needed in wheel mode
    WORD pad_pause = XINPUT_GAMEPAD_RIGHT_SHOULDER | XINPUT_GAMEPAD_X;
    WORD pad_next_track = XINPUT_GAMEPAD_RIGHT_SHOULDER | XINPUT_GAMEPAD_A;
    WORD pad_prev_track = XINPUT_GAMEPAD_RIGHT_SHOULDER | XINPUT_GAMEPAD_B;
    WORD pad_next = 0;   // next music source (Local / YouTube links), any time; X on the open wheel does it too
    WORD pad_prev = 0;
    WORD pad_vol_up = 0, pad_vol_down = 0, pad_shuffle = 0;
    WORD pad_scrub_hold = XINPUT_GAMEPAD_DPAD_LEFT;   // hold this, then RT/LT scrub
    int  scrub_step = 5;                              // seconds per step
    int  key_scrub_fwd = 0, key_scrub_back = 0;
    int  key_shuffle = 0;
    bool song_bar = true;                             // progress bar (needs the .luau script)
    float bar_x = 0.4490f, bar_y = 0.2800f, bar_w = 0.0940f, bar_h = 0.0042f, bar_text = 0.0190f;
    uint32_t bar_color = 0xFF8C00FF;                  // RRGGBBAA
    bool wheel_volume = true;                         // Y/B on the open radio wheel = volume
    bool show_controls = true;                        // controls box in the bottom-left while the wheel is open
    WORD pad_wheel_vol_up = XINPUT_GAMEPAD_Y, pad_wheel_vol_down = XINPUT_GAMEPAD_B;
    WORD pad_wheel_source = XINPUT_GAMEPAD_X;          // next music source while the wheel is open
    int  volume_step = 5;
    int  game_radio_volume = 100;                     // game stations, 0..100
    float vol_bar_height = 0.085f;
    float vol_bar_seconds = 2.0f;
    int  media_slider = 1;                            // which game volume slider is Media (radio)
    bool play_outside = true;                         // keep playing from the car after getting out
    float outside_range = 35.0f;                      // metres until it fades out
    float outside_volume = 0.7f;                      // level just outside the car
    bool yt_auto_download = true, yt_auto_update = true;
    int  yt_cache_mb = 2048;
    bool spotify = true;                              // "Spotify" source on Custom
    std::string spotify_player = "auto";              // auto | app | browser
    bool spotify_launch = true;
    bool apple_music = true;                          // "Apple Music" source on Custom
    std::string apple_music_player = "auto";
    bool apple_music_launch = true;
};

const char kDefaultIni[] =
    "; GTA6 Custom Radio - settings\n"
    ";\n"
    "; mode = wheel      adds a Custom station to the radio wheel (the toggle key also works)\n"
    "; mode = hotkey     press the toggle key/button in a vehicle to switch the Custom radio on/off\n"
    "; mode = radio_off  Custom plays whenever the game radio is set to OFF on the radio wheel\n"
    "mode=wheel\n"
    "; wheel mode: name shown on the radio wheel\n"
    "station_name=Custom\n"
        "; 1 = remove the copied station's songs so only your music plays on Custom\n"
    "silence_clone=1\n"
    "; 1 = give Custom its own name via a text hook (0 = safe mode, borrows a hidden station's name)\n"
    "custom_text=1\n"
    "; wheel mode: logo. 0 = default, or 1-22 = use the logo of that station on the wheel\n"
    "; (numbered in the order the game lists its stations; try a few)\n"
    "station_icon=0\n"
    "; silence the car's own radio while Custom is on\n"
    "mute_game_radio=1\n"
    "shuffle=1\n"
    "volume=35\n"
    "pause_when_unfocused=1\n"
    "; wheel mode: 1 = show the song title and artist on the radio wheel's own song lines\n"
    "; (the smaller text under the station name), like the game's stations. Needs custom_text=1.\n"
    "song_lines=1\n"
    "; wheel mode: 1 = also put the song in Custom's name on the wheel (see wheel_text).\n"
    "; Needs custom_text=1.\n"
    "show_song=1\n"
    "; Custom's name on the wheel while a song plays. {station} = station_name,\n"
    "; {title} / {artist} = from the file's tags, {song} = Artist - Title. ~n~ = new line.\n"
    "; With song_lines=0, try wheel_text=\"{station} | {song}\" or \"{station}~n~{title}~n~{artist}\"\n"
    "wheel_text=\"{station}\"\n"
    "; longest title / artist / song on the wheel, in characters (0 = no limit)\n"
    "song_max_chars=40\n"
    ";\n"
    "; Keyboard: F1-F12, PGUP, PGDN, HOME, END, INSERT, DELETE, PAUSE, NUMPLUS, NUMMINUS,\n"
    "; a letter/digit, [ ] - = , or a hex virtual-key code like 0x77. Leave empty to disable.\n"
    "key_toggle=F8\n"
    "key_pause=PAUSE\n"
    "key_next_track=END\n"
    "key_prev_track=HOME\n"
    "key_vol_up=]\n"
    "key_vol_down=[\n"
    ";\n"
    "; Controller (XInput): RB LB A B X Y UP DOWN LEFT RIGHT BACK START LS RS joined with +\n"
"; (toggle is only needed in hotkey mode, e.g. pad_toggle=LB+B)\n"
    "pad_toggle=\n"
    "pad_pause=RB+X\n"
    "pad_next_track=RB+A\n"
    "pad_prev_track=RB+B\n"
    "; volume / shuffle on the controller (empty = not bound), e.g. LB+RIGHT\n"
    "pad_vol_up=\n"
    "pad_vol_down=\n"
    "pad_shuffle=\n"
    "; scrubbing: hold pad_scrub_hold, then RT = forward, LT = back.\n"
    "; half press = 1-second steps, full press = scrub_step_seconds steps\n"
    "pad_scrub_hold=LEFT\n"
    "scrub_step_seconds=5\n"
    "; keyboard scrubbing (held keys repeat), e.g. key_scrub_fwd=0x27 for the right arrow\n"
    "key_scrub_fwd=\n"
    "key_scrub_back=\n"
    "key_shuffle=\n"
    ";\n"
    "; progress bar under the song title/artist while the radio wheel is open, with the\n"
    "; position on the left and the song length on the right. Position/size are fractions of\n"
    "; the game window (0.5 = middle); bar_text = height of the times.\n"
    "song_bar=1\n"
    "bar_x=0.4490\n"
    "bar_y=0.2800\n"
    "bar_width=0.0940\n"
    "bar_height=0.0042\n"
    "bar_text=0.0190\n"
    "; RRGGBB or RRGGBBAA\n"
    "bar_color=FF8C00\n"
    ";\n"
    "; volume on the radio wheel: while the wheel is open, Y/B changes the volume of the\n"
    "; station playing (Custom's own volume, or the game radio's). A vertical bar under the song\n"
    "; bar shows it for vol_bar_seconds, then fades.\n"
    "wheel_volume=1\n"
    "; 1 = show the controller controls in the bottom-left corner while the radio wheel is open\n"
    "show_controls=1\n"
    "pad_wheel_vol_up=Y\n"
    "pad_wheel_vol_down=B\n"
    "volume_step=5\n"
    "; game stations' volume, 0-100 (changed in game with Y/B on the wheel; this is the start value)\n"
    "game_radio_volume=100\n"
    "vol_bar_height=0.085\n"
    "vol_bar_seconds=2\n"
    ";\n"
    "; keep Custom playing from the car after you get out while the engine and radio stay on,\n"
    "; fading out with distance like the game's radio (range in metres; level just outside, 0-1)\n"
    "play_outside_car=1\n"
    "outside_range=35\n"
    "outside_volume=0.7\n"
    ";\n"
    "; YouTube / YouTube Music: put video, album or playlist links in youtube.txt (one per line).\n"
    "; Each link becomes a music source on Custom, after Local Music; switch with the source buttons.\n"
    "; The first time, the mod downloads the tools it needs (yt-dlp, deno, ffmpeg; about 150 MB)\n"
    "; into the tools folder. 0 = don't download them (put yt-dlp.exe, deno.exe and ffmpeg.exe there yourself)\n"
    "youtube_auto_download=1\n"
    "; 1 = update yt-dlp at each start (YouTube changes often; an old yt-dlp stops working)\n"
    "youtube_auto_update=1\n"
    "; songs are kept in the cache folder after their first play, up to this many MB (0 = no cache)\n"
    "youtube_cache_mb=2048\n"
    "; switch music source on Custom (Local Music / each YouTube link): X with the radio wheel open,\n"
    "; or these buttons / keys at any time\n"
    "pad_wheel_source=X\n"
    "pad_next_source=\n"
    "pad_prev_source=\n"
    "key_next_source=PGDN\n"
    "key_prev_source=PGUP\n"
    ";\n"
    "; Spotify: a \"Spotify\" music source on Custom that steers the Spotify app or the web player\n"
    "; (play / pause, next, previous, scrubbing, song info, volume) through Windows' media controls.\n"
    "; No login or Premium needed. spotify_player: auto (app first, else a browser), app, or browser\n"
    "spotify=1\n"
    "spotify_player=auto\n"
    "; 1 = start the Spotify app when you pick the Spotify source and no player is open\n"
    "spotify_launch=1\n"
    ";\n"
    "; Apple Music: an \"Apple Music\" source that steers the Apple Music app or the web player\n"
    "; (music.apple.com) the same way. apple_music_player: auto (app first, else a browser), app, browser, or window (reads the\n"
    "; app's own window instead of Windows' media controls)\n"
    "apple_music=1\n"
    "apple_music_player=auto\n"
    "; 1 = start the Apple Music app when you pick the source and no player is open\n"
    "apple_music_launch=1\n";

std::string trim(std::string s)
{
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = s.find_last_not_of(" \t\r\n");
    s = s.substr(a, b - a + 1);
    const size_t c = s.find(" ;");
    if (c != std::string::npos) s = trim(s.substr(0, c));
    return s;
}

std::string upper(std::string s)
{
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s;
}

int parse_key(std::string v)
{
    v = upper(trim(v));
    if (v.empty()) return 0;
    if (v.rfind("0X", 0) == 0) return (int)strtol(v.c_str(), nullptr, 16);
    if (v[0] == 'F' && v.size() >= 2 && isdigit((unsigned char)v[1])) {
        const int n = atoi(v.c_str() + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    struct { const char* n; int vk; } names[] = {
        {"PGUP", VK_PRIOR}, {"PAGEUP", VK_PRIOR}, {"PGDN", VK_NEXT}, {"PAGEDOWN", VK_NEXT},
        {"HOME", VK_HOME}, {"END", VK_END}, {"PAUSE", VK_PAUSE}, {"INSERT", VK_INSERT}, {"DELETE", VK_DELETE},
        {"NUMPLUS", VK_ADD}, {"NUMMINUS", VK_SUBTRACT}, {"[", VK_OEM_4}, {"]", VK_OEM_6},
        {"-", VK_OEM_MINUS}, {"=", VK_OEM_PLUS}, {",", VK_OEM_COMMA}, {".", VK_OEM_PERIOD},
    };
    for (auto& n : names)
        if (v == n.n) return n.vk;
    if (v.size() == 1 && isalnum((unsigned char)v[0])) return v[0];
    return 0;
}

WORD parse_pad(std::string v)
{
    v = upper(trim(v));
    WORD bits = 0;
    size_t pos = 0;
    while (pos <= v.size()) {
        size_t e = v.find('+', pos);
        if (e == std::string::npos) e = v.size();
        const std::string t = trim(v.substr(pos, e - pos));
        pos = e + 1;
        struct { const char* n; WORD b; } names[] = {
            {"RB", XINPUT_GAMEPAD_RIGHT_SHOULDER}, {"LB", XINPUT_GAMEPAD_LEFT_SHOULDER},
            {"A", XINPUT_GAMEPAD_A}, {"B", XINPUT_GAMEPAD_B}, {"X", XINPUT_GAMEPAD_X}, {"Y", XINPUT_GAMEPAD_Y},
            {"UP", XINPUT_GAMEPAD_DPAD_UP}, {"DOWN", XINPUT_GAMEPAD_DPAD_DOWN},
            {"LEFT", XINPUT_GAMEPAD_DPAD_LEFT}, {"RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT},
            {"BACK", XINPUT_GAMEPAD_BACK}, {"START", XINPUT_GAMEPAD_START},
            {"LS", XINPUT_GAMEPAD_LEFT_THUMB}, {"RS", XINPUT_GAMEPAD_RIGHT_THUMB},
        };
        for (auto& n : names)
            if (t == n.n) bits |= n.b;
    }
    return bits;
}

bool read_text(const std::wstring& path, std::string& out)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    char buf[4096];
    size_t r;
    out.clear();
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, r);
    fclose(f);
    if (out.size() >= 3 && (unsigned char)out[0] == 0xEF && (unsigned char)out[1] == 0xBB && (unsigned char)out[2] == 0xBF)
        out.erase(0, 3);
    return true;
}

void write_text_if_missing(const std::wstring& path, const char* text)
{
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    if (FILE* f = _wfopen(path.c_str(), L"wb")) {
        fputs(text, f);
        fclose(f);
    }
}

template <typename F>
void for_each_line(const std::string& text, F&& fn)
{
    size_t pos = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        fn(line);
    }
}

// Appends settings that a newer plugin version knows about but the user's radio.ini lacks,
// with their default values, so the file never has to be deleted after an update.
void add_missing_ini_keys(const std::wstring& path)
{
    std::string have;
    if (!read_text(path, have)) return;
    std::string have_upper = "\n" + upper(have);
    std::string add;
    for_each_line(kDefaultIni, [&](const std::string& raw) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == ';') return;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return;
        const std::string key = upper(trim(line.substr(0, eq)));
        if (have_upper.find("\n" + key + "=") == std::string::npos) add += raw + "\n";
    });
    if (add.empty()) return;
    if (FILE* f = _wfopen(path.c_str(), L"ab")) {
        if (!have.empty() && have.back() != '\n') fputs("\n", f);
        fputs("; --- added by a GTA6 Custom Radio update ---\n", f);
        fputs(add.c_str(), f);
        fclose(f);
    }
}

Config load_config(const std::wstring& path)
{
    Config c;
    std::string text;
    if (!read_text(path, text)) return c;
    for_each_line(text, [&](const std::string& raw) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == ';' || line[0] == '#') return;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) return;
        const std::string k = upper(trim(line.substr(0, eq)));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "MODE") {
            c.radio_off_mode = upper(v) == "RADIO_OFF";
            c.wheel_mode = upper(v) == "WHEEL";
        }
        else if (k == "STATION_NAME") c.station_name = v;
        else if (k == "CUSTOM_TEXT") c.custom_text = atoi(v.c_str()) != 0;
        else if (k == "SILENCE_CLONE") c.silence_clone = atoi(v.c_str()) != 0;
        else if (k == "STATION_ICON") c.station_icon = atoi(v.c_str());
        else if (k == "MUTE_GAME_RADIO") c.mute_game_radio = atoi(v.c_str()) != 0;
        else if (k == "SHUFFLE") c.shuffle = atoi(v.c_str()) != 0;
        else if (k == "VOLUME") c.volume = atoi(v.c_str());
        else if (k == "START_STATION") c.start_station = atoi(v.c_str());
        else if (k == "PAUSE_WHEN_UNFOCUSED") c.pause_unfocused = atoi(v.c_str()) != 0;
        else if (k == "SHOW_SONG") c.show_song = atoi(v.c_str()) != 0;
        else if (k == "SONG_LINES") c.song_lines = atoi(v.c_str()) != 0;
        else if (k == "WHEEL_TEXT")
            c.wheel_text = v.size() >= 2 && v.front() == '"' && v.back() == '"' ? v.substr(1, v.size() - 2) : v;
        else if (k == "SONG_MAX_CHARS") c.song_max_chars = atoi(v.c_str());
        else if (k == "KEY_TOGGLE") c.key_toggle = parse_key(v);
        else if (k == "KEY_NEXT" || k == "KEY_NEXT_SOURCE") c.key_next = parse_key(v);
        else if (k == "KEY_PREV" || k == "KEY_PREV_SOURCE") c.key_prev = parse_key(v);
        else if (k == "KEY_PAUSE") c.key_pause = parse_key(v);
        else if (k == "KEY_NEXT_TRACK" || k == "KEY_SKIP") c.key_next_track = parse_key(v);
        else if (k == "KEY_PREV_TRACK") c.key_prev_track = parse_key(v);
        else if (k == "KEY_VOL_UP") c.key_vol_up = parse_key(v);
        else if (k == "KEY_VOL_DOWN") c.key_vol_down = parse_key(v);
        else if (k == "PAD_TOGGLE") c.pad_toggle = parse_pad(v);
        else if (k == "PAD_NEXT" || k == "PAD_NEXT_SOURCE") c.pad_next = parse_pad(v);
        else if (k == "PAD_PREV" || k == "PAD_PREV_SOURCE") c.pad_prev = parse_pad(v);
        else if (k == "PAD_WHEEL_SOURCE") c.pad_wheel_source = parse_pad(v);
        else if (k == "SPOTIFY") c.spotify = atoi(v.c_str()) != 0;
        else if (k == "SPOTIFY_PLAYER") { c.spotify_player = v; for (auto& ch : c.spotify_player) ch = (char)tolower((unsigned char)ch); }
        else if (k == "SPOTIFY_LAUNCH") c.spotify_launch = atoi(v.c_str()) != 0;
        else if (k == "APPLE_MUSIC") c.apple_music = atoi(v.c_str()) != 0;
        else if (k == "APPLE_MUSIC_PLAYER") { c.apple_music_player = v; for (auto& ch : c.apple_music_player) ch = (char)tolower((unsigned char)ch); }
        else if (k == "APPLE_MUSIC_LAUNCH") c.apple_music_launch = atoi(v.c_str()) != 0;
        else if (k == "YOUTUBE_AUTO_DOWNLOAD") c.yt_auto_download = atoi(v.c_str()) != 0;
        else if (k == "YOUTUBE_AUTO_UPDATE") c.yt_auto_update = atoi(v.c_str()) != 0;
        else if (k == "YOUTUBE_CACHE_MB") c.yt_cache_mb = atoi(v.c_str());
        else if (k == "PAD_PAUSE") c.pad_pause = parse_pad(v);
        else if (k == "PAD_NEXT_TRACK" || k == "PAD_SKIP") c.pad_next_track = parse_pad(v);
        else if (k == "PAD_PREV_TRACK") c.pad_prev_track = parse_pad(v);
        else if (k == "PAD_VOL_UP") c.pad_vol_up = parse_pad(v);
        else if (k == "PAD_VOL_DOWN") c.pad_vol_down = parse_pad(v);
        else if (k == "PAD_SHUFFLE") c.pad_shuffle = parse_pad(v);
        else if (k == "PAD_SCRUB_HOLD") c.pad_scrub_hold = parse_pad(v);
        else if (k == "SCRUB_STEP_SECONDS") c.scrub_step = atoi(v.c_str());
        else if (k == "KEY_SCRUB_FWD") c.key_scrub_fwd = parse_key(v);
        else if (k == "KEY_SCRUB_BACK") c.key_scrub_back = parse_key(v);
        else if (k == "KEY_SHUFFLE") c.key_shuffle = parse_key(v);
        else if (k == "SONG_BAR") c.song_bar = atoi(v.c_str()) != 0;
        else if (k == "BAR_X") c.bar_x = (float)atof(v.c_str());
        else if (k == "BAR_Y") c.bar_y = (float)atof(v.c_str());
        else if (k == "BAR_WIDTH") c.bar_w = (float)atof(v.c_str());
        else if (k == "BAR_HEIGHT") c.bar_h = (float)atof(v.c_str());
        else if (k == "BAR_TEXT") c.bar_text = (float)atof(v.c_str());
        else if (k == "WHEEL_VOLUME") c.wheel_volume = atoi(v.c_str()) != 0;
        else if (k == "SHOW_CONTROLS") c.show_controls = atoi(v.c_str()) != 0;
        else if (k == "PAD_WHEEL_VOL_UP") c.pad_wheel_vol_up = parse_pad(v);
        else if (k == "PAD_WHEEL_VOL_DOWN") c.pad_wheel_vol_down = parse_pad(v);
        else if (k == "VOLUME_STEP") c.volume_step = atoi(v.c_str());
        else if (k == "GAME_RADIO_VOLUME") c.game_radio_volume = std::clamp(atoi(v.c_str()), 0, 100);
        else if (k == "VOL_BAR_HEIGHT") c.vol_bar_height = (float)atof(v.c_str());
        else if (k == "VOL_BAR_SECONDS") c.vol_bar_seconds = (float)atof(v.c_str());
        else if (k == "MEDIA_SLIDER") c.media_slider = atoi(v.c_str());
        else if (k == "PLAY_OUTSIDE_CAR") c.play_outside = atoi(v.c_str()) != 0;
        else if (k == "OUTSIDE_RANGE") c.outside_range = (float)atof(v.c_str());
        else if (k == "OUTSIDE_VOLUME") c.outside_volume = (float)atof(v.c_str());
        else if (k == "BAR_COLOR") {
            std::string h = v;
            if (!h.empty() && h[0] == '#') h.erase(0, 1);
            uint32_t col = (uint32_t)strtoul(h.c_str(), nullptr, 16);
            if (h.size() <= 6) col = (col << 8) | 0xFF;
            c.bar_color = col;
        }
    });
    return c;
}

std::wstring widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

const char kDefaultYoutube[] =
    "# GTA6 Custom Radio - YouTube / YouTube Music links\n"
    "#\n"
    "# One link per line: a playlist, an album or a single video. YouTube Music links work too.\n"
    "# Each link is a music source on the Custom station (switch with X on the radio wheel, or Page Down).\n"
    "# You can put a name before a link:\n"
    "#   Chill Mix=https://music.youtube.com/playlist?list=...\n"
    "# Lines starting with # are ignored. Restart the game after editing this file.\n"
    "\n";

std::vector<fm::Station> load_youtube(const std::wstring& path)
{
    std::vector<fm::Station> out;
    std::string text;
    if (!read_text(path, text)) return out;
    for_each_line(text, [&](const std::string& raw) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#' || line[0] == ';') return;
        const size_t h = line.find("http");
        if (h == std::string::npos) return;
        std::string url = trim(line.substr(h));
        if (url.find("youtube.com") == std::string::npos && url.find("youtu.be") == std::string::npos) return;
        std::string name = h > 0 ? trim(line.substr(0, h)) : std::string();
        if (!name.empty() && name.back() == '=') name = trim(name.substr(0, name.size() - 1));
        if (name.empty()) name = "YouTube " + std::to_string(out.size() + 1);
        fm::Station s;
        s.name = widen(name);
        s.url = url;
        s.youtube = true;
        out.push_back(std::move(s));
    });
    return out;
}

std::vector<fm::Station> load_stations(const std::wstring& path)
{
    std::vector<fm::Station> out;
    std::string text;
    if (!read_text(path, text)) return out;
    for_each_line(text, [&](const std::string& raw) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#' || line[0] == ';') return;
        // Name=URL  (split at the '=' that precedes "http")
        const size_t h = line.find("=http");
        if (h == std::string::npos) return;
        fm::Station s;
        s.name = widen(trim(line.substr(0, h)));
        s.url = trim(line.substr(h + 1));
        if (!s.name.empty()) out.push_back(std::move(s));
    });
    return out;
}

void scan_music(const std::wstring& dir, std::vector<std::wstring>& out, int depth = 0)
{
    if (depth > 6 || out.size() > 20000) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::wstring full = dir + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_music(full, out, depth + 1);
            continue;
        }
        std::wstring l = name;
        for (auto& c : l) c = (wchar_t)towlower(c);
        for (const wchar_t* ext : {L".mp3", L".flac", L".wav", L".ogg"}) {
            const size_t n = wcslen(ext);
            if (l.size() > n && l.compare(l.size() - n, n, ext) == 0) { out.push_back(full); break; }
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Remembered between game sessions in state.ini
std::wstring g_state_path;
bool g_last_custom = false;            // the player's last radio choice was Custom
std::string g_saved_source;            // its name (preferred over the index)
int g_saved_station = -1;              // Custom's source (Local Music / stream index)
bool g_restore_pending = true;         // tune back to Custom after a load
double g_restore_wait = 0.0;

void save_state()
{
    if (g_state_path.empty()) return;
    if (FILE* f = _wfopen(g_state_path.c_str(), L"wb")) {
        // The source is saved by name too, so adding or removing YouTube links doesn't change it.
        fprintf(f, "; GTA6 Custom Radio state (written by the plugin)\nlast_custom=%d\ncustom_station=%d\ncustom_source=%s\n",
                g_last_custom ? 1 : 0, g_saved_station, g_saved_source.c_str());
        fclose(f);
    }
}

void load_state()
{
    std::string text;
    if (!read_text(g_state_path, text)) return;
    for_each_line(text, [](const std::string& raw) {
        const std::string line = trim(raw);
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == ';') return;
        const std::string k = upper(trim(line.substr(0, eq)));
        const int v = atoi(line.c_str() + eq + 1);
        if (k == "LAST_CUSTOM") g_last_custom = v != 0;
        else if (k == "CUSTOM_SOURCE") g_saved_source = trim(line.substr(eq + 1));
        else if (k == "CUSTOM_STATION") g_saved_station = v;
    });
}

// ---- input -------------------------------------------------------------------------------
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinput = nullptr;

bool game_focused()
{
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

struct EdgeKeys {
    bool prev[256] = {};
    bool pressed(int vk, bool focused)
    {
        if (vk <= 0 || vk > 255) return false;
        const bool down = focused && (GetAsyncKeyState(vk) & 0x8000) != 0;
        const bool e = down && !prev[vk];
        prev[vk] = down;
        return e;
    }
};

WORD g_pad_prev = 0;
WORD g_pad_now = 0;
BYTE g_lt = 0, g_rt = 0;
double g_scrub_timer = 0.0;
bool g_custom_live = false;            // in a vehicle, radio on, Custom tuned (last tick)
int g_song_state = 0;                  // progress bar: 0 = not set up, 1 = running, 2 = unavailable
bool g_bar_show_last = false;

unsigned long long g_source_ms = 0;    // when the music source was switched (shown on screen briefly)
vise::NativeHandle g_custom_veh{};     // the car Custom was playing in (kept after getting out)
bool g_outside_last = false;
double g_outside_grace = 0.0;
int g_game_vol = -1;                   // game stations' volume 0..100 (-1 = not loaded yet)
int g_game_vol_applied = -1;           // last value set on g_game_vol_veh
vise::NativeHandle g_game_vol_veh{};
double g_game_vol_timer = 0.0;
unsigned long long g_vol_ms = 0;       // last volume change (for the volume bar)
int g_vol_shown = 0;                   // value the volume bar shows
int g_vol_dir = 0;                     // D-pad held: +1 / -1
double g_vol_repeat = 0.0;
int g_radio_on_last = -1;

void poll_pad()
{
    g_pad_prev = g_pad_now;
    g_pad_now = 0;
    if (!g_xinput) return;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE st{};
        if (g_xinput(i, &st) == ERROR_SUCCESS) {
            g_pad_now = st.Gamepad.wButtons;
            g_lt = st.Gamepad.bLeftTrigger;
            g_rt = st.Gamepad.bRightTrigger;
            return;
        }
    }
}

bool pad_combo(WORD combo)
{
    if (!combo) return false;
    return (g_pad_now & combo) == combo && (g_pad_prev & combo) != combo;
}

// ---- state ---------------------------------------------------------------------------------
Config g_cfg;
fm::RadioEngine g_engine;

// "RB + A", "D-pad Left", ... for the controls box.
std::string pad_name(WORD w)
{
    static const struct { WORD bit; const char* name; } kNames[] = {
        {XINPUT_GAMEPAD_LEFT_SHOULDER, "LB"},   {XINPUT_GAMEPAD_RIGHT_SHOULDER, "RB"},
        {XINPUT_GAMEPAD_BACK, "View"},          {XINPUT_GAMEPAD_START, "Menu"},
        {XINPUT_GAMEPAD_LEFT_THUMB, "LS"},      {XINPUT_GAMEPAD_RIGHT_THUMB, "RS"},
        {XINPUT_GAMEPAD_DPAD_UP, "D-pad Up"},   {XINPUT_GAMEPAD_DPAD_DOWN, "D-pad Down"},
        {XINPUT_GAMEPAD_DPAD_LEFT, "D-pad Left"}, {XINPUT_GAMEPAD_DPAD_RIGHT, "D-pad Right"},
        {XINPUT_GAMEPAD_A, "A"}, {XINPUT_GAMEPAD_B, "B"}, {XINPUT_GAMEPAD_X, "X"}, {XINPUT_GAMEPAD_Y, "Y"},
    };
    std::string out;
    for (auto& n : kNames)
        if (w & n.bit) out += (out.empty() ? "" : " + ") + std::string(n.name);
    return out;
}

// The controller controls that apply right now (Custom: its own; game stations: volume only).
std::vector<std::pair<std::string, std::string>> controls_list(bool custom)
{
    std::vector<std::pair<std::string, std::string>> c;
    const std::string wheel = "Hold D-pad Left + ";   // the radio wheel is open while D-pad Left is held
    if (custom) {
        if (g_cfg.pad_pause) c.push_back({"Play / pause", pad_name(g_cfg.pad_pause)});
        if (g_cfg.pad_next_track) c.push_back({"Next song", pad_name(g_cfg.pad_next_track)});
        if (g_cfg.pad_prev_track) c.push_back({"Previous song", pad_name(g_cfg.pad_prev_track)});
        if (g_cfg.pad_scrub_hold) {
            const std::string hold = "Hold " + pad_name(g_cfg.pad_scrub_hold) + " + ";
            c.push_back({"Scrub forward", hold + "RT"});
            c.push_back({"Scrub back", hold + "LT"});
        }
    }
    if (g_cfg.wheel_volume) {
        if (g_cfg.pad_wheel_vol_up) c.push_back({"Volume up", wheel + pad_name(g_cfg.pad_wheel_vol_up)});
        if (g_cfg.pad_wheel_vol_down) c.push_back({"Volume down", wheel + pad_name(g_cfg.pad_wheel_vol_down)});
    }
    if (custom && g_cfg.pad_wheel_source && g_engine.station_count() > 1)
        c.push_back({"Next music source", wheel + pad_name(g_cfg.pad_wheel_source)});
    if (custom && g_cfg.pad_next && g_engine.station_count() > 1) c.push_back({"Next music source", pad_name(g_cfg.pad_next)});
    return c;
}
bool g_engine_started = false;
vise_handle_t g_tick{};
bool g_tick_registered = false;
EdgeKeys g_keys;

bool g_custom_on = false;              // hotkey mode toggle
bool g_user_paused = false;            // pause/play button
bool g_game_paused = false;            // pause menu (game timer stopped)
int32_t g_last_game_timer = 0;
double g_timer_still = 0.0;            // real seconds the game timer has not moved
int g_wheel_fails = 0;
int g_text_state = 0;                  // 0 = hook not installed, 1 = waiting for template, 2 = done
int g_text_tries = 0;
unsigned g_song_seq = 0;               // engine now-playing version last put on the wheel
bool g_song_logged = false;

// Cuts text to song_max_chars characters (UTF-8 aware), ending in "...".
std::string cut_text(std::string s)
{
    if (g_cfg.song_max_chars > 0) {
        size_t chars = 0, i = 0;
        for (; i < s.size(); ++i) {
            if (((unsigned char)s[i] & 0xC0) == 0x80) continue;   // UTF-8 continuation byte
            if (chars == (size_t)g_cfg.song_max_chars) break;
            ++chars;
        }
        if (i < s.size()) {
            s.resize(i);
            while (!s.empty() && s.back() == ' ') s.pop_back();
            s += "...";
        }
    }
    return s;
}

void replace_all(std::string& s, const std::string& from, const std::string& to)
{
    for (size_t p = 0; (p = s.find(from, p)) != std::string::npos; p += to.size()) s.replace(p, from.size(), to);
}

// Custom's wheel label from wheel_text: {station}, {title}, {artist}, {song}.
std::string wheel_label(const fm::NowPlaying& np)
{
    const std::string name = g_cfg.station_name.empty() ? std::string("Custom") : g_cfg.station_name;
    if (np.text.empty() || g_cfg.wheel_text.empty()) return name;
    std::string out = g_cfg.wheel_text;
    replace_all(out, "{station}", name);
    replace_all(out, "{title}", cut_text(np.title));
    replace_all(out, "{artist}", cut_text(np.artist));
    replace_all(out, "{song}", cut_text(np.text));
    // A file without an artist leaves a separator or line break dangling at the end: drop it.
    for (bool changed = true; changed;) {
        changed = false;
        while (!out.empty() && (out.back() == ' ' || out.back() == '|' || out.back() == '-')) { out.pop_back(); changed = true; }
        if (out.size() >= 3 && out.compare(out.size() - 3, 3, "~n~") == 0) { out.resize(out.size() - 3); changed = true; }
    }
    return out.empty() ? name : out;
}
constexpr uint32_t kTemplateLabel = 0xFD094486u;   // a real label, only read as a model
double g_wheel_retry = 0.0;
bool g_active = false;                 // Custom audio currently playing
vise::NativeHandle g_muted_veh{};      // vehicle whose radio we silenced
double g_mute_timer = 0.0;
uint32_t g_last_station_hash = 0xFFFFFFFFu;
bool g_logged_mute_result = false;

constexpr uint32_t kRadioOffHash = 0x077E9145u;   // joaat("OFF"), per VISE RE docs

bool same(const vise::NativeHandle& a, const vise::NativeHandle& b) { return a.lo == b.lo && a.hi == b.hi; }

void set_vehicle_radio_volume(const vise::game::NativeInvoker& inv, const vise::NativeHandle& veh, float v)
{
    if (!veh.valid()) return;
    // 3rd argument false: the override is owned like a script's (true used a global owner id
    // and had no audible effect on the game stations).
    const auto r = inv.try_call<bool>(N::AUDIO::_SET_ENTITY_RADIO_VOLUME, veh, v, false);
    static float last = -1.f;
    if (!g_logged_mute_result || v != last) {
        last = v;
        logf("custom-radio: _SET_ENTITY_RADIO_VOLUME(%.1f) -> %s", v, r.has_value() ? (*r ? "true" : "false") : "call failed");
        g_logged_mute_result = true;
    }
}

void announce()
{
    const int i = g_engine.station_index();
    logf("custom-radio: station %d/%zu: %s (volume %d)", i + 1, g_engine.station_count(),
         narrow(g_engine.station_name(i)).c_str(), g_engine.volume());
}

void VISE_CALL on_tick(void*, double dt)
{
    flush_log_to_host();
    if (!g_engine_started) return;
    g_engine.heartbeat();

    const vise::game::NativeInvoker inv(g_host);

    // Game paused? The game timer stops (and frame time drops to 0) while the pause menu is open.
    {
        const int32_t gt = inv.call<int32_t>(N::MISC::GET_GAME_TIMER);
        const float ft = inv.call<float>(N::MISC::GET_FRAME_TIME);
        if (gt + 5000 < g_last_game_timer) {   // game timer went back: a save was (re)loaded
            g_restore_pending = true;
            g_restore_wait = 0.0;
            logf("custom-radio: new game session detected");
        }
        if (gt == g_last_game_timer) g_timer_still += dt; else g_timer_still = 0.0;
        g_last_game_timer = gt;
        const bool paused = ft <= 0.0f || g_timer_still > 0.15;
        if (paused != g_game_paused) {
            g_game_paused = paused;
            logf("custom-radio: game %s (timer %d, frame time %.4f)", paused ? "paused" : "resumed", gt, ft);
        }
    }
    const bool focused = game_focused();
    poll_pad();

    // Vehicle state through natives.
    vise::NativeHandle veh{};
    const auto ped = inv.call<vise::NativeHandle>(N::PLAYER::PLAYER_PED_ID);
    if (ped.valid()) veh = inv.call<vise::NativeHandle>(N::PED::GET_VEHICLE_PED_IS_USING, ped, false);
    const bool in_vehicle = veh.valid();

    // Input.
    const bool k_toggle = g_keys.pressed(g_cfg.key_toggle, focused) || pad_combo(g_cfg.pad_toggle);
    const bool k_next = g_keys.pressed(g_cfg.key_next, focused) || pad_combo(g_cfg.pad_next);
    const bool k_prev = g_keys.pressed(g_cfg.key_prev, focused) || pad_combo(g_cfg.pad_prev);
    const bool k_pause = g_keys.pressed(g_cfg.key_pause, focused) || pad_combo(g_cfg.pad_pause);
    const bool k_ntrack = g_keys.pressed(g_cfg.key_next_track, focused) || pad_combo(g_cfg.pad_next_track);
    const bool k_ptrack = g_keys.pressed(g_cfg.key_prev_track, focused) || pad_combo(g_cfg.pad_prev_track);
    const bool k_up = g_keys.pressed(g_cfg.key_vol_up, focused) || pad_combo(g_cfg.pad_vol_up);
    const bool k_down = g_keys.pressed(g_cfg.key_vol_down, focused) || pad_combo(g_cfg.pad_vol_down);
    const bool k_shuffle = g_keys.pressed(g_cfg.key_shuffle, focused) || pad_combo(g_cfg.pad_shuffle);
    if (k_shuffle) {
        g_cfg.shuffle = !g_cfg.shuffle;
        g_engine.set_shuffle(g_cfg.shuffle);
        logf("custom-radio: shuffle %s", g_cfg.shuffle ? "on" : "off");
    }

    if (k_toggle && !g_cfg.radio_off_mode) {
        g_custom_on = !g_custom_on;
        logf("custom-radio: Custom radio %s", g_custom_on ? "ON" : "OFF");
        if (g_custom_on) announce();
    }
    if ((k_next || k_prev) && g_custom_live && g_engine.station_count() > 1) {
        if (k_next) g_engine.next_station(); else g_engine.prev_station();
        announce();
        g_saved_station = g_engine.station_index();
        g_saved_source = narrow(g_engine.station_name(g_saved_station));
        save_state();
        g_source_ms = GetTickCount64();
    }
    // Song/pause buttons only while Custom is tuned AND the car radio is on (state from the last tick).
    const bool custom_selected_prev = g_custom_live;

    // Scrubbing (only while Custom is playing): hold the scrub button, then RT forward / LT back.
    {
        // Half press = 1-second steps (precise), full press = scrub_step_seconds steps (fast).
        int dir = 0, step = 1;
        const int fast = std::max(1, g_cfg.scrub_step);
        const bool hold = g_cfg.pad_scrub_hold && (g_pad_now & g_cfg.pad_scrub_hold) == g_cfg.pad_scrub_hold;
        if (hold && g_rt > 30) { dir = 1; step = g_rt > 200 ? fast : 1; }
        else if (hold && g_lt > 30) { dir = -1; step = g_lt > 200 ? fast : 1; }
        else if (focused && g_cfg.key_scrub_fwd && (GetAsyncKeyState(g_cfg.key_scrub_fwd) & 0x8000)) dir = 1;
        else if (focused && g_cfg.key_scrub_back && (GetAsyncKeyState(g_cfg.key_scrub_back) & 0x8000)) dir = -1;
        if (dir && g_active) {
            g_scrub_timer -= dt;
            if (g_scrub_timer <= 0.0) {
                g_engine.seek_by(dir * step * 1000);
                g_scrub_timer = 0.25;
            }
        } else {
            g_scrub_timer = 0.0;   // first press acts at once
        }
    }

    if (k_pause && custom_selected_prev) { g_user_paused = !g_user_paused; logf("custom-radio: %s", g_user_paused ? "paused" : "playing"); }
    if (k_ntrack && custom_selected_prev) { g_engine.next_track(); logf("custom-radio: next track"); }
    if (k_ptrack && custom_selected_prev) { g_engine.prev_track(); logf("custom-radio: previous track"); }
    if (k_up) { g_engine.change_volume(5); logf("custom-radio: volume %d", g_engine.volume()); }
    if (k_down) { g_engine.change_volume(-5); logf("custom-radio: volume %d", g_engine.volume()); }

    // Custom's own name: hook the game's text lookup and build a private text object for it.
    if (g_cfg.wheel_mode && g_text_state == 0 && !g_cfg.custom_text) {
        g_text_state = 2;
        fm::wheel_set_label(kTemplateLabel);
        logf("custom-radio: custom_text=0, Custom uses a borrowed name");
    }
    if (g_cfg.wheel_mode && g_text_state == 0) {
        fm::meta_hook_install(&logf);
        g_text_state = fm::text_hook_install(&logf, kTemplateLabel) ? 1 : 2;
        // The song lines answer labels through the text hook, so they need it.
        if (g_text_state == 1 && g_cfg.song_lines) fm::song_hook_install(&logf);
        fm::wheel_set_label(kTemplateLabel);   // fallback until our own label works
    }
    if (g_text_state == 1) {
        // Asking the game whether the model label exists makes it look the label up (read only).
        (void)inv.call<bool>(N::HUD::DOES_TEXT_LABEL_EXIST, kTemplateLabel);
        if (fm::text_hook_have_template()) {
            const std::string name = g_cfg.station_name.empty() ? std::string("Custom") : g_cfg.station_name;
            if (fm::text_hook_build(&logf, name)) {
                // Ask the game itself whether Custom's label now resolves; only use it if it does.
                const bool ok = inv.call<bool>(N::HUD::DOES_TEXT_LABEL_EXIST, fm::kCustomLabel);
                logf("custom-radio: Custom text label check: %s", ok ? "exists" : "MISSING, hook turned off");
                if (ok) fm::wheel_set_label(fm::kCustomLabel);
                else fm::text_hook_disable();
            }
            g_text_state = 2;
        } else if (++g_text_tries > 600) {
            logf("custom-radio: text model never looked up; Custom will show a borrowed name");
            g_text_state = 2;
        }
    }

    // Now playing: put the current song in Custom's wheel label when it changes.
    if (g_cfg.wheel_mode && (g_cfg.show_song || g_cfg.song_lines) && g_text_state == 2 && fm::text_hook_ready()) {
        const unsigned seq = g_engine.now_playing_seq();
        if (seq != g_song_seq) {
            g_song_seq = seq;
            const fm::NowPlaying np = g_engine.now_playing();
            if (g_cfg.show_song) {
                const std::string label = wheel_label(np);
                const bool ok = fm::text_hook_set(label);
                if (!g_song_logged || !ok) {
                    logf("custom-radio: wheel label %s \"%s\"", ok ? "now shows songs, e.g." : "could not be set to", label.c_str());
                    g_song_logged = true;
                }
            }
            if (g_cfg.song_lines) {
                const std::string title = np.text.empty() ? std::string() : cut_text(np.title);
                const std::string artist = np.text.empty() ? std::string() : cut_text(np.artist);
                fm::text_hook_set_song(title, artist);
            }
        }
    }
    fm::song_hook_report(&logf);

    // Radio wheel: add Custom once the name is settled (retries a few times, then gives up).
    if (g_cfg.wheel_mode && g_text_state == 2 && g_wheel_fails < 5) {
        g_wheel_retry -= dt;
        if (g_wheel_retry <= 0.0) {
            g_wheel_retry = 2.0;
            if (!fm::wheel_custom_on_wheel()) {
                if (fm::wheel_inject(&logf)) {
                    g_wheel_fails = 0;
                    fm::meta_hook_set_custom_settings(fm::wheel_custom_settings());
                }
                else if (in_vehicle && ++g_wheel_fails == 5)
                    logf("custom-radio: wheel injection gave up; the toggle key still works");
            }
        }
    }

    // Is Custom selected?
    bool selected = false;
    if (g_cfg.wheel_mode) {
        if (in_vehicle) {
            const uint32_t h = inv.call<uint32_t>(N::AUDIO::_GET_PLAYER_RADIO_STATION_HASH);
            if (h != g_last_station_hash) {
                logf("custom-radio: game radio station %08X%s (wheel current=clone: %d)", h,
                     h == fm::kCustomHash ? " = Custom" : "", fm::wheel_custom_is_current() ? 1 : 0);
                g_last_station_hash = h;
            }
            // The car radio can be switched off with Custom still the tuned station: don't play then.
            const bool on = inv.call<bool>(N::AUDIO::_GET_ENTITY_RADIO_IS_ON, veh);
            if ((int)on != g_radio_on_last) {
                logf("custom-radio: car radio %s", on ? "on" : "off");
                g_radio_on_last = on;
            }
            const bool radio_off = !on;
            selected = (h == fm::kCustomHash && !radio_off) || g_custom_on;
            // The wheel's song lines: only this vehicle, and only while its radio plays Custom.
            if (h == fm::kCustomHash && !radio_off) fm::song_hook_set_vehicle(veh.lo, veh.hi);
            else fm::song_hook_set_vehicle(0, 0);
            // Remember the player's choice (0 = radio still starting / off: ignored).
            if (h != 0 && !g_restore_pending && (h == fm::kCustomHash) != g_last_custom) {
                g_last_custom = h == fm::kCustomHash;
                save_state();
            }
            // After a load: if Custom was the last choice, note whether the game brought it back.
            if (g_restore_pending) {
                if (!g_last_custom) {
                    g_restore_pending = false;
                } else if (fm::wheel_custom_on_wheel()) {
                    g_restore_wait += dt;
                    if (h == fm::kCustomHash) {
                        g_restore_pending = false;
                        logf("custom-radio: the game restored Custom by itself");
                    } else if (g_restore_wait > 1.5) {
                        // Don't force it with _CHANGE_ENTITY_RADIO_STATION: on 1.0.2.1 that call
                        // can fail and then crash the game a moment later (null write in a game
                        // thread). Leave the station alone; Custom is one pick away on the wheel.
                        logf("custom-radio: the game did not restore Custom after the load; pick it on the wheel");
                        g_restore_pending = false;
                    }
                }
            }

        }
    } else if (g_cfg.radio_off_mode) {
        if (in_vehicle) {
            const uint32_t h = inv.call<uint32_t>(N::AUDIO::_GET_PLAYER_RADIO_STATION_HASH);
            if (h != g_last_station_hash) {
                logf("custom-radio: game radio station hash %08X%s", h, h == kRadioOffHash ? " (OFF -> Custom)" : "");
                g_last_station_hash = h;
            }
            selected = h == kRadioOffHash;
        }
    } else {
        selected = g_custom_on;
    }

    g_custom_live = selected && in_vehicle;

    // Out of the car: keep playing from it while its radio stays on (engine running) on Custom,
    // quieter with distance (the game's own car radio does the same).
    bool outside = false;
    float gain = 1.0f;
    if (g_cfg.wheel_mode && in_vehicle) {
        // Remember the car while Custom plays in it. The game can switch the radio's on-flag off
        // while the player is still climbing out, so only forget it for another station / car.
        if (g_custom_live) { g_custom_veh = veh; g_outside_grace = 1.0; }
        else if (!same(g_custom_veh, veh) || (g_last_station_hash != 0 && g_last_station_hash != fm::kCustomHash))
            g_custom_veh = {};
    } else if (g_cfg.wheel_mode && g_cfg.play_outside && g_custom_veh.valid() && ped.valid()) {
        const bool exists = inv.call<bool>(N::ENTITY::DOES_ENTITY_EXIST, g_custom_veh);
        const bool engine = exists && inv.call<bool>(N::VEHICLE::GET_IS_VEHICLE_ENGINE_RUNNING, g_custom_veh);
        const bool on = exists && inv.call<bool>(N::AUDIO::_GET_ENTITY_RADIO_IS_ON, g_custom_veh);
        const uint32_t st = exists ? inv.call<uint32_t>(N::AUDIO::_GET_ENTITY_RADIO_STATION, g_custom_veh) : 0;
        const uint32_t tuned = exists ? inv.call<uint32_t>(N::AUDIO::_GET_ENTITY_TUNED_RADIO_STATION, g_custom_veh) : 0;
        static int s_last_log = -1;
        const int key = exists | engine << 1 | on << 2 | (st == fm::kCustomHash) << 3 | (tuned == fm::kCustomHash) << 4;
        if (key != s_last_log) {
            s_last_log = key;
            logf("custom-radio: out of the car: exists %d engine %d radio on %d station %08X tuned %08X", exists, engine,
                 on, st, tuned);
        }
        // The game's own "radio on" flag follows the car radio (it goes off with the engine);
        // GET_IS_VEHICLE_ENGINE_RUNNING reads 0 for a parked car with the engine left on.
        (void)engine;
        const bool radio = on && (st == fm::kCustomHash || tuned == fm::kCustomHash);
        if (radio) g_outside_grace = 1.0; else g_outside_grace -= dt;   // ride out a brief flicker
        if (g_outside_grace > 0.0) {
            const vise::Vec3 a = inv.call<vise::Vec3>(N::ENTITY::GET_ENTITY_COORDS, ped, true);
            const vise::Vec3 b = inv.call<vise::Vec3>(N::ENTITY::GET_ENTITY_COORDS, g_custom_veh, true);
            const float d = std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z));
            const float range = std::max(5.0f, g_cfg.outside_range);
            const float t = std::clamp((d - 2.0f) / (range - 2.0f), 0.0f, 1.0f);
            gain = std::clamp(g_cfg.outside_volume, 0.0f, 1.0f) * (1.0f - t) * (1.0f - t);
            outside = true;
        } else {
            g_custom_veh = {};
        }
    } else if (!in_vehicle) {
        g_custom_veh = {};
    }
    if (outside != g_outside_last) {
        g_outside_last = outside;
        logf("custom-radio: %s", outside ? "out of the car, Custom keeps playing from it" : "back to normal playback");
    }
    g_engine.set_gain(gain);

    // Progress bar under the wheel's song lines (overlay window, see overlay.cpp).
    if (g_cfg.wheel_mode && (g_cfg.song_bar || g_cfg.wheel_volume) && g_song_state == 0 && g_text_state == 2 &&
        fm::text_hook_ready()) {
        fm::overlay_start(&logf);
        g_song_state = 1;
    }
    if (g_song_state == 1) {
        const fm::NowPlaying np = g_engine.now_playing();
        // Wheel on screen: it asks for Custom's song line every frame while it is open.
        const unsigned long long seen = fm::song_hook_last_answer_ms();
        const bool show = g_cfg.song_bar && g_custom_live && seen && GetTickCount64() - seen < 350;
        // Radio wheel open (any station): D-pad up/down = volume of the station playing.
        const unsigned long long any = fm::song_hook_last_call_ms();
        const bool wheel_open = in_vehicle && any && GetTickCount64() - any < 350;
        // Not while a bumper is held: RB+A / RB+B are the song buttons.
        const WORD shoulders = XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER;
        auto held = [&](WORD c) {
            return c && (g_pad_now & c) == c && (g_pad_now & shoulders & ~c) == 0;
        };
        const bool up = g_cfg.wheel_volume && wheel_open && held(g_cfg.pad_wheel_vol_up);
        const bool down = g_cfg.wheel_volume && wheel_open && held(g_cfg.pad_wheel_vol_down);
        if (!wheel_open) g_vol_ms = 0;   // the volume bar goes with the wheel
        // X on the open wheel: next music source on Custom (not with a bumper: RB+X is pause).
        if (wheel_open && g_custom_live && g_engine.station_count() > 1 && pad_combo(g_cfg.pad_wheel_source) &&
            (g_pad_now & shoulders) == 0) {
            g_engine.next_station();
            announce();
            g_saved_station = g_engine.station_index();
        g_saved_source = narrow(g_engine.station_name(g_saved_station));
            save_state();
            g_source_ms = GetTickCount64();
        }
        const int dir = up == down ? 0 : (up ? 1 : -1);
        bool step_now = false;
        if (dir != g_vol_dir) { g_vol_dir = dir; step_now = dir != 0; g_vol_repeat = 0.45; }
        else if (dir != 0 && (g_vol_repeat -= dt) <= 0.0) { step_now = true; g_vol_repeat = 0.12; }
        if (step_now) {
            const int d = dir * std::max(1, g_cfg.volume_step);
            if (g_custom_live) {
                g_engine.change_volume(d);
                g_vol_shown = g_engine.volume();
                logf("custom-radio: Custom volume %d", g_vol_shown);
            } else {
                g_game_vol = std::clamp(g_game_vol + d, 0, 100);
                g_vol_shown = g_game_vol;
                logf("custom-radio: game radio volume %d", g_vol_shown);
            }
            g_vol_ms = GetTickCount64();
        }
        if (show != g_bar_show_last) {
            g_bar_show_last = show;
            logf("bar: %s", show ? "shown" : "hidden");
        }
        fm::OverlayState o;
        o.show = show;
        o.pos_s = np.pos_s;
        o.len_s = np.len_s;
        o.x = g_cfg.bar_x;
        o.y = g_cfg.bar_y;
        o.w = g_cfg.bar_w;
        o.h = g_cfg.bar_h;
        o.text_size = g_cfg.bar_text;
        o.vol = g_vol_shown;
        o.vol_ms = g_vol_ms;
        o.vol_hold_s = g_cfg.vol_bar_seconds;
        o.vol_h = g_cfg.vol_bar_height;
        o.source = narrow(g_engine.station_name(g_engine.station_index()));
        o.wheel_open = g_cfg.show_controls && wheel_open;
        if (o.wheel_open) {
            o.controls = controls_list(g_custom_live);
            o.controls_title = g_custom_live ? "CUSTOM RADIO CONTROLS" : "RADIO CONTROLS";
        }
        o.source_ms = g_source_ms;
        const uint32_t c = g_cfg.bar_color;
        o.fill[0] = (uint8_t)(c >> 24); o.fill[1] = (uint8_t)(c >> 16);
        o.fill[2] = (uint8_t)(c >> 8);  o.fill[3] = (uint8_t)c;
        fm::overlay_update(o);
    }
    const bool active = ((selected && in_vehicle) || outside) && !g_user_paused && !g_game_paused &&
                        (focused || !g_cfg.pause_unfocused);
    if (active != g_active) {
        g_active = active;
        g_engine.set_playing(active);
    }

    // Keep the car's own radio silent while Custom plays (hotkey mode).
    const bool want_mute = !g_cfg.radio_off_mode && g_cfg.mute_game_radio && selected && in_vehicle;
    if (g_muted_veh.valid() && (!want_mute || !same(g_muted_veh, veh))) {
        set_vehicle_radio_volume(inv, g_muted_veh, 1.0f);
        g_muted_veh = {};
    }
    // Game stations: their own volume on top of the Media slider (see radio_volume_hook.cpp).
    if (g_game_vol >= 0 && g_game_vol != g_game_vol_applied) {
        fm::radio_volume_set(g_game_vol / 100.0f);
        g_game_vol_applied = g_game_vol;
    }
    {
        int sl[6];
        static int last[6] = {-1, -1, -1, -1, -1, -1};
        if (fm::radio_volume_sliders(sl) && memcmp(sl, last, sizeof sl) != 0) {
            memcpy(last, sl, sizeof sl);
            logf("radiovol: game volume sliders %d %d %d %d %d %d", sl[0], sl[1], sl[2], sl[3], sl[4], sl[5]);
        }
    }
    if (want_mute) {
        g_mute_timer -= dt;
        if (!same(g_muted_veh, veh) || g_mute_timer <= 0.0) {
            set_vehicle_radio_volume(inv, veh, 0.0f);
            g_muted_veh = veh;
            g_mute_timer = 1.0;   // re-apply every second in case the game resets it
        }
    }
}

std::wstring module_dir()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module_dir), &self);
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(self, buf, (DWORD)std::size(buf));
    std::wstring p = buf;
    const size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"." : p.substr(0, s);
}

} // namespace


VISE_PLUGIN_ENTRY(const vise_host_api_v1* host, vise_plugin_info_v1* info)
{
    const vise::Host api(host);
    if (const auto status = api.check(); status != VISE_OK) return status;
    if (const auto status = vise::fill_info(info, "gta6-custom-radio", "1.2.0", "based on GTA6-FM by mastersword64"); status != VISE_OK)
        return status;
    g_host = api;

    const std::wstring mdir = module_dir();
    const std::wstring dir = mdir + L"\\gta6-custom-radio";
    // An older install (GTA6-FM for VISE) used plugins\\gta6-fm: take its settings and music over.
    const std::wstring old_dir = mdir + L"\\gta6-fm";
    bool migrated = false;
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES &&
        (GetFileAttributesW(old_dir.c_str()) & FILE_ATTRIBUTE_DIRECTORY) &&
        GetFileAttributesW(old_dir.c_str()) != INVALID_FILE_ATTRIBUTES)
        migrated = MoveFileW(old_dir.c_str(), dir.c_str()) != 0;
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"\\music").c_str(), nullptr);
    write_text_if_missing(dir + L"\\radio.ini", kDefaultIni);
    add_missing_ini_keys(dir + L"\\radio.ini");
    g_log_file = _wfopen((dir + L"\\radio.log").c_str(), L"w");

    if (migrated) logf("custom-radio: moved your settings and music from plugins\\gta6-fm to plugins\\gta6-custom-radio");
    // The old plugin file must not run at the same time (both would hook the same game functions).
    if (GetFileAttributesW((mdir + L"\\gta6-fm.asi").c_str()) != INVALID_FILE_ATTRIBUTES) {
        logf("custom-radio: the old plugins\\gta6-fm.asi is still installed. Delete it and restart; "
             "GTA6 Custom Radio stays off until then.");
        flush_log_to_host();
        return VISE_OK;
    }
    g_cfg = load_config(dir + L"\\radio.ini");
    fm::wheel_set_icon_slot(g_cfg.station_icon);
    fm::wheel_set_silence(g_cfg.silence_clone);

    std::vector<std::wstring> files;
    scan_music(dir + L"\\music", files);
    std::vector<fm::Station> stations;
    if (!files.empty()) stations.push_back({L"Local Music", ""});
    if (g_cfg.spotify) {
        fm::Station sp;
        sp.name = L"Spotify";
        sp.media = 1;
        stations.push_back(std::move(sp));
    }
    if (g_cfg.apple_music) {
        fm::Station am;
        am.name = L"Apple Music";
        am.media = 2;
        stations.push_back(std::move(am));
    }
    write_text_if_missing(dir + L"\\youtube.txt", kDefaultYoutube);
    std::vector<std::string> yt_urls;
    std::vector<int> yt_station;
    for (auto& s : load_youtube(dir + L"\\youtube.txt")) {
        yt_station.push_back((int)stations.size());
        yt_urls.push_back(s.url);
        stations.push_back(std::move(s));
    }

    logf("custom-radio: %zu music files, mode=%s, data folder %s", files.size(),
         g_cfg.wheel_mode ? "wheel" : g_cfg.radio_off_mode ? "radio_off" : "hotkey", narrow(dir).c_str());

    if (HMODULE xi = LoadLibraryW(L"xinput1_4.dll"))
        g_xinput = reinterpret_cast<XInputGetStateFn>(GetProcAddress(xi, "XInputGetState"));

    if (!api.has_natives()) {
        logf("custom-radio: host has no natives capability; plugin idle");
        flush_log_to_host();
        return VISE_OK;
    }
    if (!api.has_capability("script_tick")) {
        logf("custom-radio: host has no script_tick capability; plugin idle");
        flush_log_to_host();
        return VISE_OK;
    }
    if (stations.empty()) {
        logf("custom-radio: no music files or YouTube links found; put music in %s\\music or links in "
             "youtube.txt and restart", narrow(dir).c_str());
        flush_log_to_host();
        return VISE_OK;
    }

    g_state_path = dir + L"\\state.ini";
    load_state();
    int start = g_saved_station >= 0 && g_saved_station < (int)stations.size() ? g_saved_station : 0;
    for (size_t i = 0; i < stations.size(); ++i)
        if (!g_saved_source.empty() && narrow(stations[i].name) == g_saved_source) start = (int)i;
    logf("custom-radio: Custom starts on its last source: %s", narrow(stations[start].name).c_str());
    g_engine.start(&logf, std::move(stations), std::move(files), g_cfg.shuffle, g_cfg.volume, start);
    if (g_cfg.spotify || g_cfg.apple_music) {
        fm::SpotifyConfig sc;
        sc.player = g_cfg.spotify_player;
        sc.launch = g_cfg.spotify_launch;
        sc.apple_player = g_cfg.apple_music_player;
        sc.apple_launch = g_cfg.apple_music_launch;
        fm::spotify_start(&logf, sc);
    }
    if (!yt_urls.empty()) {
        fm::YtConfig yc;
        yc.dir = dir;
        yc.auto_download = g_cfg.yt_auto_download;
        yc.auto_update = g_cfg.yt_auto_update;
        yc.cache_mb = g_cfg.yt_cache_mb;
        fm::yt_start(&logf, yc, yt_urls, [yt_station](int i, std::vector<fm::YtTrack> t) {
            if (i >= 0 && i < (int)yt_station.size()) g_engine.set_tracks(yt_station[i], std::move(t));
        });
    }
    g_game_vol = g_cfg.game_radio_volume;
    if (g_cfg.media_slider >= 0 && g_cfg.media_slider < 6)
        fm::radio_volume_hook_install(&logf, fm::kSliderVars[g_cfg.media_slider]);
    logf("custom-radio: remembered: last choice %s", g_last_custom ? "Custom" : "another station");
    g_engine_started = true;

    if (api.register_tick(&on_tick, nullptr, &g_tick) == VISE_OK) {
        g_tick_registered = true;
        logf("custom-radio: ready. %s", g_cfg.wheel_mode ? "Pick Custom on the radio wheel in a vehicle (F8 also toggles)."
                                   : g_cfg.radio_off_mode ? "Set the radio wheel to OFF in a vehicle to hear Custom."
                                   : "In a vehicle press the toggle key (default F8).");
    }
    flush_log_to_host();
    return VISE_OK;
}

VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* host)
{
    if (g_host.get() != host) return;
    if (g_tick_registered) g_host.unregister_tick(g_tick);
    g_tick_registered = false;
    if (g_muted_veh.valid()) {
        const vise::game::NativeInvoker inv(g_host);
        set_vehicle_radio_volume(inv, g_muted_veh, 1.0f);
        g_muted_veh = {};
    }
    fm::overlay_stop();
    fm::yt_stop();
    if (g_engine_started) g_engine.stop();
    fm::spotify_stop();
    g_engine_started = false;
    flush_log_to_host();
    if (g_log_file) { fclose(g_log_file); g_log_file = nullptr; }
    g_host = vise::Host(nullptr);
}
