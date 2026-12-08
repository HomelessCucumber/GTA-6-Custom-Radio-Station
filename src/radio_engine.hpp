// radio_engine.hpp  --  GTA6 Custom Radio: audio side (no game code here).
//
// Owns one worker thread that decodes the current station and feeds it to the
// Windows waveOut device. The game thread only sends commands through the
// thread-safe methods below; nothing here touches game memory.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct Station {
    std::wstring name;   // shown in the log
    std::string  url;    // empty = local music station
};

struct NowPlaying {
    std::string title, artist;   // UTF-8, empty when nothing is loaded
    unsigned    song_id = 0;     // changes whenever a new song starts
    double      pos_s = 0, len_s = 0;
};

class RadioEngine {
public:
    void start(LogFn log, std::vector<Station> stations, std::vector<std::wstring> local_files,
               bool shuffle, int volume, int start_station);
    void stop();

    // Commands (any thread).
    void set_playing(bool playing);   // false = paused (device paused, stream dropped after a while)
    void next_station();
    void prev_station();
    void next_track();                // local music: next file; stream: next station
    void prev_track();                // local music: previous file (restart if >3 s in); stream: previous station
    void change_volume(int delta);
    void seek_by(int ms);             // scrub the current song (local files); negative = back
    void set_shuffle(bool on) { shuffle_ = on; reshuffle_req_ = true; }
    void heartbeat();                 // called every game tick; audio pauses if ticks stop (game paused)

    int          volume() const { return volume_.load(); }
    int          station_index() const { return station_.load(); }
    size_t       station_count() const { return stations_.size(); }
    std::wstring station_name(int i) const;
    NowPlaying   now_playing() const;

private:
    void worker();

    LogFn log_ = nullptr;
    std::vector<Station> stations_;
    std::vector<std::wstring> files_;
    std::atomic<bool> shuffle_{true};
    std::atomic<bool> reshuffle_req_{false};

    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::atomic<bool> playing_{false};
    std::atomic<int>  volume_{35};
    std::atomic<int>  station_{0};
    std::atomic<int>  station_gen_{0};   // bumped on station change / skip
    std::atomic<unsigned long long> hb_ms_{0};
    std::atomic<int>  track_cmd_{0};
    std::atomic<int>  seek_ms_{0};     // 0 = next file, 2 = previous file
    mutable std::mutex np_mu_;
    std::string np_title_, np_artist_;
    std::atomic<unsigned> np_id_{0};
    std::atomic<unsigned long long> np_pos_{0}, np_len_{0};   // frames
    std::atomic<unsigned> np_rate_{0};
    bool is_stream(int i) const { return i >= 0 && i < (int)stations_.size() && !stations_[i].url.empty(); }
};

} // namespace fm
