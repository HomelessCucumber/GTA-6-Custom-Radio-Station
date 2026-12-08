# GTA6 Custom Radio

Your own radio station on GTA VI's radio wheel (PC, game version 1.0.2.1, VISE).

GTA6 Custom Radio adds a **Custom** station to the radio wheel. On it you can play your own music
(MP3, FLAC, WAV, OGG) or internet radio streams while you drive. Custom is a separate station
with its own name, so the game's real stations aren't changed.

**[Download the latest release](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/releases/latest)**

## Credits

This mod is a PC/VISE port of **GTA6-FM** by **mastersword64**, originally a PS5 mod:
https://github.com/mastersword64/GTA6-FM

It's built on his work: the idea, the radio-wheel approach, the internet radio and music player
design, and the default station list all come from GTA6-FM. The audio decoders (dr_mp3, dr_flac,
dr_wav by David Reid, stb_vorbis by Sean Barrett) come with his project.
It runs on **VISE** by letilav0: https://github.com/letilav0/VISE

---

## Requirements

- GTA VI **1.0.2.1** on a PC runner that VISE supports (Larp / CNF-Larp, LARPSLOP, VIctory,
  ReVIctory, Vesper)
- **VISE** installed: `xinput1_4.dll`, `vise_core.dll` and a `plugins` folder next to your runner `.exe`

## Install

1. Download `GTA6-Custom-Radio.zip` from the [releases](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/releases/latest) and unzip it.
2. Copy the `plugins` folder from the zip into the folder that holds your runner `.exe`
   (for Larp that's `Larp\bin\`). It merges with the `plugins` folder that's already there.
   You should end up with:

   ```
   <runner folder>\plugins\gta6-custom-radio.asi
   <runner folder>\plugins\gta6-custom-radio\radio.ini
   <runner folder>\plugins\gta6-custom-radio\stations.txt
   <runner folder>\plugins\gta6-custom-radio\music\
   ```

3. Put your music in `plugins\gta6-custom-radio\music\`. Sub-folders are fine.
4. Start the game, get in a car, open the radio wheel and pick the new station.

**Updating:** replace `gta6-custom-radio.asi` only. Keep your own `radio.ini` and `stations.txt`;
settings added in newer versions are appended to your `radio.ini` automatically.

**Coming from the earlier test version (`gta6-fm.asi`):** delete `plugins\gta6-fm.asi`. The first
time the game starts, your `plugins\gta6-fm` folder (settings, music, stations) is moved to
`plugins\gta6-custom-radio` automatically. The mod stays off while the old `gta6-fm.asi` is still there.

**Uninstalling:** delete `plugins\gta6-custom-radio.asi` and the `plugins\gta6-custom-radio` folder.
The mod doesn't change any game files or saves; everything happens in memory while the game runs.

---

## How to use

- **Pick Custom on the radio wheel** in any car to hear your music. Pick another station to switch back.
- Custom **pauses** when you pause the game, get out of the car or switch away from the game window,
  and resumes where it left off. (A live internet station reconnects instead.)
- After you **load a save**, your car goes back to Custom if that was your last choice.
- The music only plays while you're in a vehicle.

### Controls (defaults)

| Action | Controller | Keyboard |
| :--- | :--- | :--- |
| Next song | RB + A | End |
| Previous song (restarts the song if more than 3 s in) | RB + B | Home |
| Pause / play | RB + X | Pause |
| Next / previous source (Local Music, internet stations) | LB + D-Pad Up / Down | Page Down / Page Up |
| Volume up / down | (not set) | `]` / `[` |
| Custom on / off without the wheel | (not set) | F8 |

The song and pause buttons only work while Custom is playing, so they don't get in the way of the
game's own controls. On an internet station, next/previous song switches to the next/previous source.

### Music sources

Custom has a list of sources, and you switch between them with LB + D-Pad Up / Down:

1. **Local Music**: everything in `plugins\gta6-custom-radio\music\` (only listed if the folder has files)
2. **Internet stations** from `plugins\gta6-custom-radio\stations.txt`, in file order

`stations.txt` has one station per line, as `Name=URL`. Lines starting with `#` are comments.
`http://` and `https://` both work, and `.m3u` / `.pls` playlist links are followed. Streams must be
**MP3** (AAC and OGG streams aren't supported). The default list is the one from the original GTA6-FM.

---

## Settings (`plugins\gta6-custom-radio\radio.ini`)

Settings are read when the game starts, so **restart the game after editing**. Lines starting
with `;` are comments.

### General

| Setting | Default | What it does |
| :--- | :--- | :--- |
| `mode` | `wheel` | `wheel`: Custom is a station on the radio wheel. `hotkey`: no wheel entry, switch Custom on/off with the toggle key/button. `radio_off`: Custom plays whenever the radio wheel is set to OFF. |
| `station_name` | `Custom` | The name shown on the radio wheel. |
| `station_icon` | `0` | Logo on the wheel. `0` = default, `1`-`22` = use the logo of that wheel station (copied, that station keeps its own). The numbers follow the game's internal station order, so try a few. |
| `volume` | `35` | Starting volume, `0`-`100`. |
| `shuffle` | `1` | `1` = play Local Music in random order (each song once before any repeats), `0` = folder order. |
| `start_station` | `0` | Source to start on the first time: `0` = first (Local Music if `music\` has files). After that, the mod remembers your last source. |
| `pause_when_unfocused` | `1` | `1` = pause when you switch away from the game window. |
| `mute_game_radio` | `1` | `1` = turn the car's own radio volume down while Custom plays. Not needed in `wheel` mode, since Custom has no songs of its own; set `0` if a car's radio ever stays quieter than usual. |
| `silence_clone` | `1` | `1` = Custom has no game songs of its own, so only your music plays. Leave on. |
| `custom_text` | `1` | `1` = Custom has its own name. `0` = safe mode: Custom shows a hidden station's name instead (use only if the game has trouble loading). |

### Keyboard

Values: `F1`-`F12`, `PGUP`, `PGDN`, `HOME`, `END`, `INSERT`, `DELETE`, `PAUSE`, `NUMPLUS`, `NUMMINUS`,
a letter or digit, `[` `]` `-` `=` `,`, or a key code like `0x77`. Leave empty to turn a key off.

| Setting | Default | Action |
| :--- | :--- | :--- |
| `key_next_track` | `END` | Next song |
| `key_prev_track` | `HOME` | Previous song |
| `key_pause` | `PAUSE` | Pause / play |
| `key_next` | `PGDN` | Next source |
| `key_prev` | `PGUP` | Previous source |
| `key_vol_up` | `]` | Volume up |
| `key_vol_down` | `[` | Volume down |
| `key_shuffle` | (empty) | Shuffle on / off |
| `key_toggle` | `F8` | Custom on / off (mainly for `hotkey` mode) |
| `key_probe` | `F7` | Diagnostics: write radio-wheel details to `radio.log` |

### Controller (Xbox / XInput)

Values: buttons joined with `+`: `RB` `LB` `A` `B` `X` `Y` `UP` `DOWN` `LEFT` `RIGHT` `BACK` `START` `LS` `RS`
(for example `RB+A` or `LB+UP`). Leave empty to turn a button combo off.

| Setting | Default | Action |
| :--- | :--- | :--- |
| `pad_next_track` | `RB+A` | Next song |
| `pad_prev_track` | `RB+B` | Previous song |
| `pad_pause` | `RB+X` | Pause / play |
| `pad_next` | `LB+UP` | Next source |
| `pad_prev` | `LB+DOWN` | Previous source |
| `pad_vol_up` | (empty) | Volume up |
| `pad_vol_down` | (empty) | Volume down |
| `pad_shuffle` | (empty) | Shuffle on / off |
| `pad_toggle` | (empty) | Custom on / off (mainly for `hotkey` mode) |
| `pad_probe` | `RB+BACK` | Diagnostics: write radio-wheel details to `radio.log` |

---

## Files the mod writes

- `plugins\gta6-custom-radio\radio.log`: what the mod did this session (also mirrored into VISE's `vise.log`).
  Include it when reporting a problem.
- `plugins\gta6-custom-radio\state.ini`: remembers whether your last station was Custom and which source it was on.
  Safe to delete.

## Troubleshooting

- **Custom isn't on the wheel:** get out of the car and back in. Check `radio.log` for lines starting with `wheel:`.
- **The game stays on a black screen while loading:** set `custom_text=0` in `radio.ini`.
- **No music:** make sure `music\` has supported files (the first line of `radio.log` says how many were found)
  or that your stream URL is an MP3 stream.
- **A song plays under your music:** check that `silence_clone=1`.
- **Saves:** with the mod installed, a save made on Custom loads back onto Custom. Without the mod, the game
  most likely just picks a normal station for that car. To be safe, switch to a normal station before saving.

## Technical notes

- No game files are modified. The mod runs entirely in memory through VISE.
- It hooks two game functions, the text lookup and the audio data lookup. Both hooks only answer for Custom's
  own name and hand every other lookup straight back to the game.
- Custom is a copy of a station in the mod's own memory, with its songs removed. The game's real stations
  aren't modified.
- Built for GTA VI 1.0.2.1 only. If the game functions aren't where the mod expects, it turns those
  parts off and says so in `radio.log`.

---

## Building from source

The plugin is a VISE C++ plugin built with CMake and MSVC (Windows, x64). The GitHub Actions workflow in
`.github/workflows/build.yml` builds it on every push. When `VERSION` changes on `main`, it publishes a release (`v` + VERSION)
with the zip.

To build locally (Visual Studio 2022, CMake 3.24+):

```
git clone https://github.com/letilav0/VISE vise-sdk-src
cmake -S . -B build -A x64 -DVISE_ROOT=vise-sdk-src
cmake --build build --config Release
```

The plugin ends up in `build\modules\Release\gta6-custom-radio.asi`.

| Folder | Contents |
| :--- | :--- |
| `src/` | The plugin: audio engine, radio-wheel station, text and audio-data hooks, settings |
| `third_party/` | dr_mp3, dr_flac, dr_wav (David Reid) and stb_vorbis (Sean Barrett), public domain / MIT-0, as shipped with GTA6-FM |
| `package/` | The files that go into the release zip next to the built plugin |

The original GTA6-FM is provided as-is for educational and personal use.
