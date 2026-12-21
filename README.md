<h1 align="center">EtsNowPlaying</h1>

<p align="center">
  <strong>See what you're listening to on your vehicle's infotainment screen.</strong><br>
  For Euro Truck Simulator 2 and American Truck Simulator (trucks and the Road Trip cars): the game's radio, Spotify and other players.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/games-ETS2%20%7C%20ATS-1a2133?style=flat-square" alt="Games: ETS2 and ATS">
  <img src="https://img.shields.io/badge/version-2.0.0-c9484f?style=flat-square" alt="Version 2.0.0">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-1a2133?style=flat-square" alt="License: MIT"></a>
</p>

<p align="center">
  <a href="https://github.com/KoJesko/EtsNowPlaying/releases/tag/v2.0.0-beta.1"><img src="https://img.shields.io/badge/Download-2.0.0%20beta%201-c9484f?style=for-the-badge" alt="Download EtsNowPlaying 2.0.0 beta 1"></a>
</p>

<p align="center">
  <a href="#whats-new-in-2">What's new</a> ·
  <a href="#which-screen">Which screen</a> ·
  <a href="#install">Install</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#settings">Settings</a> ·
  <a href="#something-wrong">Help</a> ·
  <a href="#privacy-policy--terms-of-use">Privacy</a>
</p>

## What's new in 2

EtsNowPlaying 2 is rebuilt on [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying) by videtess, which was
itself split off EtsNowPlaying 1.1.4. EtsNowPlaying 1.x redirected the GPS texture inside the game's code. 2.x doesn't touch game code:

- **Lit like the rest of the dashboard.** With a CarPlay mod the picture is drawn by the game's own UI, like every other
  element of that screen, instead of being pushed into the GPS texture from outside.
- **The backup camera keeps working.** When you reverse, the game shows its park camera page as usual (the mods keep
  it above every page, so it stays exactly as long as the game shows it). Without a mod
  the plugin hands the screen back to the game while reverse is engaged, on the vehicles that have a camera (the Road
  Trip cars; see `reverse_camera`).
- **ATS Road Trip cars**: F-150 2023, Bronco 2024, Challenger 2023 and RAM 1500 2025 get a music page and a now-playing bar
  on their own screens, cameras included.
- A game update can at most stop the picture from showing; the normal GPS is never switched off.

Everything from 1.x stays: radio with covers and logos, Spotify and other players with buttons and seeking, logo
mode, your own station pictures and extra song sources. The coach-only extras (passenger TV, stop announcements,
number plate) are in CoachNowPlaying; use that one for coaches.

## Which screen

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

Only one of the two plugins can be in a game's `plugins` folder, so the plugin is chosen per game and the mod per
vehicle. If you drive both trucks and coaches in ETS2, either plugin works with both CarPlay mods; CoachNowPlaying
adds the coach extras, EtsNowPlaying shows Spotify and other players on Windows too. Every way keeps the backup camera: the CarPlay mods leave the game's park camera page alone, and without a mod
the game's own screen shows while you reverse.

| You drive | Use | What you get |
|---|---|---|
| **ETS2 trucks** | Workshop mod [**[Trucks] Car Play**](https://steamcommunity.com/sharedfiles/filedetails/?id=3839757500) by dias | CarPlay-style screen: map with now-playing bar, music page, arrival time as a clock time, speed limit sign |
| **ETS2 coaches** | [**[Coaches] Car Play**](https://steamcommunity.com/sharedfiles/filedetails/?id=3838630540) with [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying) (or with EtsNowPlaying, without the coach extras) | The same, plus passenger TV and announcements with CoachNowPlaying |
| **ATS Road Trip cars** | **EtsNowPlaying Road Trip screens**, made by `tools/gen_roadtrip_mod.py` (see [Install](#install)) | Now-playing bar on the car's map page, music page, park camera unchanged |
| **Anything else** (ATS trucks, TruckersMP, other mods) | Nothing extra | The picture on the game's own cab screen, fitted to the display and clickable |

The plugin finds out by itself: as soon as a CarPlay screen loads, it uses that; otherwise it uses the game's cab
screen (`gps_takeover=auto`).

## Install

1. Close the game.
2. Download **`EtsNowPlaying-2.0.0-beta.1-windows.zip`** from the [release](https://github.com/KoJesko/EtsNowPlaying/releases/tag/v2.0.0-beta.1)
   (beta: not driven in the game yet, please report what you see) and unzip it.
   Put **`EtsNowPlaying.dll`** into the game's `plugins` folder (create it if it doesn't exist):

   ```text
   ...\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\plugins\
   ...\Steam\steamapps\common\American Truck Simulator\bin\win_x64\plugins\
   ```

3. Optional, for the screens:
   - ETS2: subscribe to [[Trucks] Car Play](https://steamcommunity.com/sharedfiles/filedetails/?id=3839757500) and enable it.
   - ATS Road Trip: with Python 3 installed, run this in the EtsNowPlaying folder, then enable
     **EtsNowPlaying Road Trip screens** in the Mod Manager:

     ```bat
     py tools\gen_roadtrip_mod.py
     ```

     It reads the Road Trip DLC files on your PC and writes `EtsNowPlaying_RoadTrip.scs` into
     `Documents\American Truck Simulator\mod`. Run it again after a game update.
4. Start the game and confirm the message about SDK plugins.

**Linux (Proton):** `./linux/install.sh` does all of this for ETS2 and ATS, see [linux/README.md](linux/README.md).

> [!IMPORTANT]
> Load only one plugin that draws onto the cab screen: not EtsNowPlaying together with CoachNowPlaying, and don't
> let PrismTextureStreamer take over the same screen.

## Controls

| You want | Do this |
|---|---|
| **Spotify** | Just play something |
| **Another player** | Change [`app_filter`](#settings) |
| **Radio** | Switch on the radio in the game (radio on shows the radio, radio off your player) |
| **Change the CarPlay page** | The **Infotainment Display Mode** key (bind it in Options → Controls) |
| **Previous, play/pause, next** (without a CarPlay mod) | Click ⏮ ⏯ ⏭ on the screen; the mouse pointer must be visible (don't hold the right mouse button) |
| **Seek** (without a CarPlay mod) | Click or drag on the progress bar |
| **Without a CarPlay mod: other screen / stock GPS** | Ctrl+Shift+F10 cycles through the screens the picture can go on, then the stock GPS |

CarPlay mod screens cannot be clicked in the game; there the buttons only show the player's state.

Apple Music, Deezer, Tidal and Amazon Music are shown with their own names. Players are read through the Windows media
controls (on Linux through MPRIS).

## Settings

The file is created on the first start (for ATS in the `American Truck Simulator` folder); a 1.x file is upgraded in place:

```text
Documents\Euro Truck Simulator 2\EtsNowPlaying\EtsNowPlaying.ini
```

| Setting | Default | What it does |
|---|---|---|
| `[screen] gps_takeover` | `auto` | Without a CarPlay mod: put the picture on the game's cab screen. `auto` = until a CarPlay screen loads, `1` = always, `0` = never |
| `[screen] reverse_camera` | the 4 Road Trip cars | Without a CarPlay mod: vehicles (parts of the vehicle id, comma separated) that get the game's screen back in reverse for their backup camera. Others keep the picture |
| `[screen] takeover_fullscreen` | the 4 Road Trip cars | Without a CarPlay mod: vehicles whose screen has a render texture of its own, as `id:WxH` (part of the vehicle id, then the size of the screen's UI, e.g. `ford.f150_23:1280x800`), comma separated. Their pages cover the whole screen, the vehicle's own interface included: the music and trip pages, and the map page as the game's map filling the screen with the now-playing bar (or a small clock) on top (needs `d3dcompiler_47.dll`, which Proton ships; without it the map page keeps the interface). The backup camera keeps it. Empty = off |
| `[screen] auto_fit` | `1` | Without a CarPlay mod: fit the picture to each vehicle's display. `0` = off |
| `[screen] flip_vertical` | `0` | Set `1` if the picture is upside down (1.x's old `1` is reset once on upgrade) |
| `[media] app_filter` | `spotify` | Only show this app (part of its name). Empty = any player |
| `[radio] cover_lookup` | `1` | Look up song covers and station logos online. `0` = off |
| `[radio] cover_mode` | `cover` | `cover` = song covers, or the station logo when none is found. `logo` = always the station logo |
| `[radio] extra_sources` | `1` | Use the optional file `EtsNowPlaying.sources.ini`. `0` = never |
| `[radio] stream_titles` | `1` | Read station and song from the radio stream. `0` if joining a Convoy says "DLCs do not match" |
| `[touch] enabled` | `1` | Without a CarPlay mod: mouse buttons on the screen. `0` = off |

## Covers, logos and your own pictures

For radio, the plugin shows the first of these it has:

1. The song's **cover**, found online by artist and title. Short titles must match exactly, so unrelated covers are rare. Skipped with `cover_mode=logo`.
2. The station's **logo** from radio-browser.info.
3. The station's **initials**.

**Your own picture** for a station: name the file like the station (as in your `live_streams.sii`), e.g.
`Real Hardstyle.png`, and put it into `Documents\Euro Truck Simulator 2\EtsNowPlaying\logos\custom\`. PNG, JPG, WEBP,
GIF, BMP and ICO work. It replaces the online logo, is read from your PC only, and works with `cover_lookup=0` too.
Restart the game after adding a file.

## Extra song sources

*Optional.* Some stations only send the name of a **show**, not the song. If such a station offers the current song
on a web address, add it to `EtsNowPlaying.sources.ini` next to the settings file. The plugin creates the file with one
example (Real Hardstyle Radio) and explains the format inside. `enabled=0` switches off one entry, `extra_sources=0`
all of them.

## Something wrong?

Please open an issue and attach `Documents\Euro Truck Simulator 2\EtsNowPlaying\diag.log`. It says which way the
picture took (`SCREEN` lines for a CarPlay mod, `TAKEOVER` lines for the cab screen) and what was playing.

- **Nothing on a CarPlay page:** the mod and the plugin must both be loaded; the music page shows a hint without the plugin.
- **Without a mod, the picture is on the wrong display or missing:** Ctrl+Shift+F10 picks the next screen texture; the
  choice for the next start is `gps_takeover_pick` in the INI.
- **ATS Road Trip after a game update:** run `tools/gen_roadtrip_mod.py` again.
- **Switching vehicles:** with `gps_takeover=auto` the cab screen takeover pauses while the game draws a CarPlay mod's
  screen (a Road Trip car with the mod) and resumes on the next vehicle change, so trucks and the cars without the mod
  (phone mount) get the picture in the same session.

## Where the code lives

EtsNowPlaying 2 is built on [CoachNowPlaying's Linux branch](https://github.com/KoJesko/CoachNowPlaying/tree/linux) and
developed here, on the `linux` branch (the default). CoachNowPlaying keeps a copy as its branch
[`etsnowplaying`](https://github.com/KoJesko/CoachNowPlaying/tree/etsnowplaying), updated from here every hour: commit
here, not there. CoachNowPlaying fixes come in with a plain `git merge` of its `linux` branch. The `main` branch is
still the original EtsNowPlaying 1.x by jxhnch.

## Build it yourself

Windows: Visual Studio (or the Build Tools) with "Desktop development with C++", then `build.bat`. The plugin is then in
`build\EtsNowPlaying.dll`. Linux: see [linux/README.md](linux/README.md).

Included are [MinHook](https://github.com/TsudaKageyu/minhook) and the SCS SDK headers, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Credits

[EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch and [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying)
by videtess, both MIT. The CarPlay Workshop mods ([Trucks] / [Coaches] Car Play) are by dias and are not part of this
repository. The GPS takeover idea comes from [PrismTextureStreamer](https://github.com/Baldywaldy09/PrismTextureStreamer)
by Baldywaldy09 (no code taken).

## Privacy Policy & Terms of Use

**Privacy.** EtsNowPlaying has no accounts, no analytics and no telemetry of its own. It reads what is playing from the
game's radio stream and the Windows media controls (Linux: the local MPRIS bridge) on your PC. For covers, logos and
extra song sources it makes these web requests:

| Purpose | Sent to | What is sent | Switch off |
|---|---|---|---|
| Radio song cover | iTunes Search (Apple) and Deezer | Artist and song title | `cover_lookup=0` or `cover_mode=logo` |
| Station logo | radio-browser.info | Station name, stream address and, if your station list has a two-letter code for it, that code | `cover_lookup=0` |
| Image download | The server hosting the image. For logos, this is the address listed by radio-browser.info | A request for the image | `cover_lookup=0` |
| Extra song source, only while that station plays (every few seconds) | The address in `EtsNowPlaying.sources.ini` (one for Real Hardstyle Radio is included and enabled) | A request without data about you | `extra_sources=0`, or `enabled=0` for the entry |

As with any web request, each of these servers sees your IP address. No personal data, game data or Spotify data is sent.

**To switch off all of these online requests, set both `cover_lookup=0` and `extra_sources=0`.** Your own pictures in
`logos\custom` never leave your PC. Logos are cached in `Documents\Euro Truck Simulator 2\EtsNowPlaying\logos`, and
`diag.log` stays on your PC unless you send it yourself. `tools/gen_roadtrip_mod.py` works offline on your game files.

**Terms.** Free software under the [MIT License](LICENSE), provided "as is" without warranty. The plugin hooks the
game's Direct3D 11 and network functions in memory (it does not change game code): use it at your own risk and follow
the rules of the servers you play on (e.g. TruckersMP). Covers and logos belong to their rights holders and are only
displayed, not stored beyond the logo cache; the terms of iTunes, Deezer and radio-browser.info apply to their data.
Not affiliated with SCS Software, TruckersMP, Spotify, Apple, Deezer, Tidal or Amazon.

[MIT License](LICENSE)
