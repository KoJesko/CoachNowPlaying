# CoachNowPlaying for Linux (ETS2 under Proton)

A Linux build of [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying) by videtess, the plugin for the
**"CarPlay-Style Infotainment for Coaches"** mod. Everything works like on Windows. The difference is the music page:
it shows **whatever your system is playing**, including songs on **[ETS2/ATS Local Radio](https://github.com/Koenvh1/ets2-local-radio)**.

## Why a Linux build

On Windows, the music page reads the Windows media controls. Wine/Proton doesn't have those, so under Linux the page
stayed empty. This build swaps that one part (`src/media_mpris.cpp` instead of `src/media.cpp`) for a small native
helper, **`coach-mpris-bridge`**, which reads the "now playing" info of your Linux desktop (MPRIS). The bridge lives in
the [Linux port of Local Radio](https://github.com/KoJesko/ets2-local-radio/tree/linux/linux/bridge) (`linux/bridge/`)
and is shared with the [Linux build of EtsNowPlaying](https://github.com/KoJesko/EtsNowPlaying/tree/linux) (the same for
trucks, ETS2 and ATS):

- **Any player:** Spotify, VLC, a YouTube tab, … The title, artist, cover, progress bar and the play/pause/next/previous
  buttons all work.
- **ETS2/ATS Local Radio:** works with the [Linux version of Local Radio](https://github.com/KoJesko/ets2-local-radio)
  (a port of [Koenvh's Local Radio](https://github.com/Koenvh1/ets2-local-radio)). Local Radio only knows the station,
  not the song, so the bridge finds the song itself:
  1. If the station sends the song in its stream ("Artist - Title"), that's used. It's exact and instant.
  2. If it doesn't, the bridge records about 12 s of **the browser's audio only** (not the game) and identifies the song
     with [SongRec](https://github.com/marin-m/SongRec) (Shazam). This repeats every 30 s while needed.

  The screen **alternates every 15 s** between the song (with its album cover) and the **station name** (with the
  station logo). **Next/Previous** on the screen switch the Local Radio station, and **Play/Pause** pauses it.

### What the screen shows for Local Radio

The second line while the **station name** shows (first rule that matches):

| Station | Line |
|---|---|
| North Korea (평양FM방송) | 존경하는 동지께서 깊은 존경을 담아 전합니다. |
| World of Trucks Christmas / Halloween channels | The Official North Pole Station / The Official Station of Witches Brew |
| Radio Vinci Autoroutes | *Vous n'êtes jamais à 3 chansons de Traffic.* · Vinci Autoroutes Radio. |
| American public radio (NPR, "Public Radio", WNYC, KQED, OPB) | Your listener supported radio |
| ESPN | The Worldwide Leader in Sports |
| Other sports stations | Your home of sports |
| Talk / news (detected) | Your trusted news and talk station |
| EDM (Shazam genre or name) | The Station with Real DJs |
| Everything else | *Iceland's* best *Pop* station (region from Local Radio, genre from Shazam) |

The **song** half: the identified song (stream title or Shazam). Nothing for talk shows or when nothing could be
identified, except on EDM stations: *No song identified · Likely DJ mix*.

- **Talk detection:** Shazam misses at least twice in a row and [YAMNet](https://huggingface.co/qualcomm/YamNet) hears
  mostly speech in the recent clips (or the name says news/talk/info, until songs get identified). Traffic stations
  (Vinci, Sanef 107.7, Autoroute Info, Rai Isoradio, Traffic FM, ...) are never treated as talk; their songs are shown.
- **Genres:** Shazam's "Christian & Gospel" is only used for Christian stations, so Quran stations (e.g. Ramallah,
  ERTU, Diyanet) and Jewish religious stations (Kan Moreshet) never read as Christian.
- **Regions:** each station is labelled with its own Local Radio region, e.g. Israel and West Bank stations each
  under their own name; Gaza / Palestine are named properly if such regions are added.

The rest of the plugin (arrival clock, speed limit, passenger TV, announcements, number plate, start-up animation) is
unchanged upstream code.

## Install

Needs: ETS2 running under Proton, Python 3 with PyGObject (preinstalled on KDE/GNOME), and optionally `songrec` and
PipeWire's `pw-record` for song recognition. For talk detection the installer creates a small Python environment with ONNX
Runtime and downloads the YAMNet model (14 MB; skip with `NO_YAMNET=1`).

```bash
sudo pacman -S songrec          # Debian/Ubuntu/Fedora: see SongRec's README, or the Flatpak re.fossplant.songrec
git clone -b linux https://github.com/KoJesko/CoachNowPlaying.git
cd CoachNowPlaying
./linux/install.sh              # --game-dir "<path>/Euro Truck Simulator 2" if it's not in ~/.local/share/Steam
```

The installer:
1. **Builds the DLL** if [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) is in `~/.local/opt/`. Otherwise, put
   `CoachNowPlaying.dll` from the Linux release into `linux/` first.
2. **Copies it** into `bin/win_x64/plugins/`, backing up an existing Windows build.
3. **Starts the bridge** as a systemd user service at login. It uses the bridge from your clone of
   [Local Radio's Linux port](https://github.com/KoJesko/ets2-local-radio/tree/linux) (found through its
   `ets2-local-radio` launcher, `~/ets2-local-radio` or `~/GitHub/ets2-local-radio`; or set `BRIDGE_DIR`). Without a
   clone it downloads the bridge from that repo's `linux-v1.1.0` release and checks it against a pinned SHA-256.

For the voice announcements, run `./linux/get-piper.sh` (or `get-piper.sh` from the release). It downloads Piper
with the German and British English voice from upstream's release into `plugins/CoachNowPlaying_piper/`. Add the
languages you want: `./linux/get-piper.sh fr pl` (`--list` shows them, `all` takes every voice, about 2 GB). Every
file is checked against a pinned sha256; nothing is bundled with this fork.

### Announcements on coach jobs

Since upstream 0.9.0, upstream and this build share the same coach-job code: the plugin reads the game's `bus_job` data,
estimates the time to the next stop (the GPS only knows the final one), announces **every stop by name** a few minutes
before it, and shows it on the CarPlay screen, the passenger TV and the trip page.

This fork adds **local and dual-language announcements**. With `[announce] language=local` the announcement uses the
language of the country the bus is driving to. With `language=dual` (= `local,auto`) it comes in the local language
first, then in the game's: "Nächster Halt: München" then "Next stop: Munich". Each language uses its own name for the
city. With the game's "translate city names" option off, the TV and the CarPlay screen show local names too. The city
table (`src/city_names_data.inc`) is generated from the game files by `tools/gen_city_names.py`; re-run it after a new
map DLC (see the script's header).

### Without the mod (TruckersMP): CarPlay on the game's own cab screen

TruckersMP does not load Workshop mods, so the mod's placeholder textures never appear there. With
`[screen] gps_takeover=1` the plugin instead shows its picture on the game's own cab screen. The game draws that
screen into a 1024x1024 RGBA8 render target, found with upstream's texture finder (`[debug] texture_finder=1`).
A coach has two textures that look like it, so **Ctrl+Shift+F10** moves the picture to the next one, and after the
last one back to the stock GPS. The same key switches between CarPlay and the map while driving.
`gps_takeover_pick` (default 0) is the one it starts with. Leave this off when the mod is loaded, or use
`gps_takeover=auto`: on like `1`, but it switches itself off as soon as the mod's own CarPlay screen loads (single
player with the mod), so one setting works for both. Don't let PrismTextureStreamer take over the GPS screen at the same
time either.

On the coaches tested (Volvo 9700, MAN Lion's Coach, Scania Touring) use `gps_takeover_pick=1`: the game keeps the cab
screen texture in pairs, and the second one is what the displays show, so CarPlay can be limited to one display there.
Where two displays show it (Volvo 9700: the centre screen and the middle of the instrument cluster),
**Ctrl+Shift+F11** picks which one shows CarPlay; the other keeps the game's picture (saved as `gps_takeover_hide`).
The picture is fitted to the display by itself.

Pages, like the mod's: the game's **Infotainment** button blanks the screen, and every time it comes back the next
page shows: **Map** (the game's map with the now-playing bar), **Music**, **Trip** (arrival time, distance and time
left, next coach stop, speed limit). On Music and Trip the game's own buttons and signs on that screen are hidden. The
blank page in between comes from the game and cannot be skipped without the mod.

Credit: [PrismTextureStreamer](https://github.com/Baldywaldy09/PrismTextureStreamer) by Baldywaldy09 showed that a
plain SDK plugin can take over a cab screen on TruckersMP. Its code was not used (it has no licence). This build
reuses CoachNowPlaying's own view swap. For Prism itself on Linux/Wayland, see
[gabors0's fork](https://github.com/gabors0/PrismTextureStreamer) (issue #9 upstream).

### English announcements

Since 0.8.0 the plugin picks the Piper voice for each announcement language from `CoachNowPlaying_piper/voice/`
(see upstream's README for the language list). `get-piper.sh` installs British English (Alan); `get-piper.sh en_US`
adds upstream's US voice. For another English voice, put both the `.onnx` and the `.onnx.json` file there. One example is "Ryan" (high quality, US English, CC BY-NC-SA 4.0, so it isn't included here):

- [en_US-ryan-high.onnx](https://huggingface.co/rhasspy/piper-voices/resolve/v1.0.0/en/en_US/ryan/high/en_US-ryan-high.onnx)
- [en_US-ryan-high.onnx.json](https://huggingface.co/rhasspy/piper-voices/resolve/v1.0.0/en/en_US/ryan/high/en_US-ryan-high.onnx.json)

Other voices: [rhasspy/piper-voices](https://huggingface.co/rhasspy/piper-voices/tree/v1.0.0/en). Then set
`[announce] language=en` in the INI (or keep `auto` with the game in English). Coach stops along the line get
"our next stop is …" in English and German. Other languages use the normal arrival text, which also names the stop.
Without a Piper voice for the language, the Windows speech voice is used. Under Proton that needs the Steam tool "Proton Voice Files" (`steam://install/3086180`).

For Local Radio, use the Linux port linked above (it tells the bridge which station plays). With **Plasma browser
integration** (KDE) the bridge also sees the stream address and can use the station's own song titles; without it,
songs are identified with SongRec only.

## Settings

The INI is the same as on Windows (`Documents/Euro Truck Simulator 2/CoachNowPlaying/CoachNowPlaying.ini`):

- `[media] app_filter=` is empty by default in this build (= any player). Put e.g. `spotify` there to show only Spotify.
  Local Radio is always shown.
- Bridge port: `CNP_BRIDGE_PORT` (default 8332), set for both the game and the service.
- Local Radio server: `LOCAL_RADIO_URL` (default `http://127.0.0.1:8330`).

## Troubleshooting

- `diag.log` (next to the INI) shows `MEDIA bridge not reachable` → `systemctl --user status coach-mpris-bridge`.
- To see what the bridge sees: `curl http://127.0.0.1:8332/nowplaying` and `journalctl --user -u coach-mpris-bridge -f`.

## Building by hand

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=linux/toolchain-llvm-mingw.cmake
cmake --build build-linux
```

The Windows (MSVC) build is unchanged. `build.bat` still produces the original SMTC version.

## Trucks, ATS and the Road Trip cars

[EtsNowPlaying 2](https://github.com/KoJesko/EtsNowPlaying) is built on this plugin (Linux build included, same bridge):
ETS2 trucks with [[Trucks] Car Play](https://steamcommunity.com/sharedfiles/filedetails/?id=3839757500), ATS trucks on
the game's own cab screen, and the ATS Road Trip cars with its generated Road Trip screens mod. It is also kept in this
repository as the branch [`etsnowplaying`](https://github.com/KoJesko/CoachNowPlaying/tree/etsnowplaying) (updated
hourly from EtsNowPlaying). Its installer skips a game that has CoachNowPlaying.dll: load only one of the two per game.

```mermaid
flowchart TD
    start(["Which game?"]) --> ets2{"ETS2: what do you drive?"}
    start --> atsp["ATS<br/>Plugin: EtsNowPlaying"]

    ets2 -- "coach" --> extras{"Do you want the coach extras?<br/>(stop announcements, passenger TV)"}
    extras -- "yes" --> cnp["Plugin: CoachNowPlaying"]
    extras -- "no" --> etsnpc["Plugin: EtsNowPlaying"]
    cnp --> ctmp{"Coach on TruckersMP?"}
    etsnpc --> ctmp
    ctmp -- "yes (no Workshop mods)" --> cnomod["No mod: picture on the<br/>game's own cab screen"]
    ctmp -- "no" --> coaches["Mod: [Coaches] Car Play"]

    ets2 -- "truck" --> etsnpt["Plugin: EtsNowPlaying"]
    etsnpt --> ttmp{"Truck on TruckersMP?"}
    ttmp -- "yes (no Workshop mods)" --> tnomod["No mod: picture on the<br/>game's own cab screen"]
    ttmp -- "no" --> trucks["Mod: [Trucks] Car Play"]

    atsp --> atstmp{"ATS on TruckersMP?"}
    atstmp -- "yes (no mods)" --> atsnomod["No mod: picture on the<br/>game's own cab screen"]
    atstmp -- "no" --> ats{"What do you drive?"}
    ats -- "Road Trip car<br/>(F-150, Bronco, Challenger, RAM 1500)" --> rt["Mod: EtsNowPlaying Road Trip screens<br/>(tools/gen_roadtrip_mod.py)"]
    ats -- "truck or other car" --> atsnomod2["No mod: picture on the<br/>game's own cab screen"]
```

## Credits

[CoachNowPlaying](https://github.com/videtess/CoachNowPlaying) by videtess, based on
[EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch (MIT). Local Radio:
[Koenvh1/ets2-local-radio](https://github.com/Koenvh1/ets2-local-radio) (MPL-2.0); Linux port
[KoJesko/ets2-local-radio](https://github.com/KoJesko/ets2-local-radio). Song recognition:
[SongRec](https://github.com/marin-m/SongRec) (GPL-3.0, used as a separate program).
