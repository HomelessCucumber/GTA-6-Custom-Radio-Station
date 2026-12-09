// spotify.hpp  --  Spotify (desktop app or web player) as a music source on Custom.
//
// Spotify plays its own audio; the mod controls it through Windows' media controls (the same
// ones the keyboard media keys and the volume pop-up use) and sets the player's volume through
// Windows' per-app volume mixer. No Spotify account access, API key or Premium is involved.
#pragma once

#include <string>

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct SpotifyConfig {
    std::string player = "auto";   // auto | app | browser
    bool launch = true;            // start the Spotify app if no player is open
};

struct SpotifyState {
    bool found = false;            // a player session is open
    bool playing = false;
    std::string title, artist;
    double pos_s = 0, len_s = 0;
    unsigned song_id = 0;          // changes with every new song
};

void spotify_start(LogFn log, const SpotifyConfig& cfg);
void spotify_stop();

// Called by the engine while Spotify is Custom's source.
void spotify_set_active(bool active);     // false = not the source (paused, volume restored)
void spotify_set_playing(bool playing);   // pause / resume with the game, radio, car
void spotify_next();
void spotify_prev();
void spotify_seek_by(int ms);
void spotify_set_shuffle(bool on);
void spotify_set_volume(float v);         // 0..1, the player's volume in the Windows mixer
SpotifyState spotify_state();

} // namespace fm
