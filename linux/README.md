# EtsNowPlaying for Linux (ETS2 / ATS under Proton)

The Linux build of EtsNowPlaying 2 (built on [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying)'s Linux
build). Everything works like on Windows; the difference is where the player info comes from. On Windows the plugin
reads the Windows media controls, which Wine/Proton doesn't have, so this build swaps that one part
(`src/media_mpris.cpp` instead of `src/media.cpp`) for the native helper **`coach-mpris-bridge`** from the
[Linux port of Local Radio](https://github.com/KoJesko/ets2-local-radio/tree/linux/linux/bridge) (`linux/bridge/`). It
reads the "now playing" info of your Linux desktop (MPRIS):

- **Any player:** Spotify, VLC, a YouTube tab, … Title, artist, cover, progress bar and the ⏮ ⏯ ⏭ buttons work.
- **[ETS2/ATS Local Radio](https://github.com/KoJesko/ets2-local-radio)** (Linux port): station name and logo, and the
  song from the stream's own title or, when the station doesn't send one, from [SongRec](https://github.com/marin-m/SongRec)
  (Shazam) on ~12 s of the browser's audio. ⏮ ⏭ switch the station. In ATS the source reads "ATS Local Radio".

The in-game radio still wins: radio on shows the radio, radio off shows what your system plays.

It's the **same bridge** (service, port and protocol) as CoachNowPlaying's Linux build. If it runs already,
EtsNowPlaying uses it as it is. See CoachNowPlaying's
[README](https://github.com/KoJesko/CoachNowPlaying/blob/linux/linux/README.md) for what it shows for Local Radio.

## Which version to use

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

On Linux, `./linux/install.sh` installs EtsNowPlaying and the Road Trip screens; it skips a game that has
CoachNowPlaying.dll (see below).

## Install

Needs: the game under Proton, Python 3 with PyGObject (preinstalled on KDE/GNOME), and optionally `songrec` and
PipeWire's `pw-record` for song recognition.

```bash
sudo pacman -S songrec          # optional; Debian/Ubuntu/Fedora: see SongRec's README or its Flatpak
git clone -b linux https://github.com/KoJesko/EtsNowPlaying.git
cd EtsNowPlaying
./linux/install.sh              # --game-dir "<path to the game>" if it isn't in a standard Steam library
```

The installer:
1. **Builds the DLL** if [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) is in `~/.local/opt/`. Otherwise download
   `EtsNowPlaying-linux.dll` from the [release](https://github.com/KoJesko/EtsNowPlaying/releases/tag/v2.0.0-beta.1) and
   save it as `linux/EtsNowPlaying.dll` first.
2. **Copies it** into `bin/win_x64/plugins/` of **ETS2 and ATS** (each one it finds), backing up an existing build as
   `EtsNowPlaying.dll.bak-<date>`. A game that has **CoachNowPlaying.dll** is skipped, because both plugins draw onto the
   same screens; remove CoachNowPlaying there or pass `--with-coach`.
3. **ATS:** makes the **Road Trip screens mod** from your Road Trip DLC files (`tools/gen_roadtrip_mod.py`) and puts
   `EtsNowPlaying_RoadTrip.scs` into the game's Proton `Documents/American Truck Simulator/mod`. Enable
   "EtsNowPlaying Road Trip screens" in the Mod Manager. Re-run the installer after a game update.
4. **Starts the bridge** as a systemd user service at login (talk detection with YAMNet is optional, `NO_YAMNET=1`;
   `--no-bridge` leaves a running service alone). It uses the bridge from your clone of
   [Local Radio's Linux port](https://github.com/KoJesko/ets2-local-radio/tree/linux) (found through its
   `ets2-local-radio` launcher, `~/ets2-local-radio` or `~/GitHub/ets2-local-radio`; or set `BRIDGE_DIR`). Without a
   clone it downloads the bridge from that repo's `linux-v1.1.0` release and checks it against a pinned SHA-256.

For ETS2 trucks, subscribe to the Workshop mod
[[Trucks] Car Play](https://steamcommunity.com/sharedfiles/filedetails/?id=3839757500) for the CarPlay screen. Without
a CarPlay mod the picture goes onto the game's own cab screen (see the main [README](../README.md#which-screen)).

## The screen without a CarPlay mod (ATS trucks, TruckersMP)

The game draws its cab screen into a 1024x1024 render target; with `[screen] gps_takeover=auto` (default) the plugin
shows its picture there instead, fitted to the display and clickable. **Ctrl+Shift+F10** moves the picture to the next
texture that looks like a cab screen, and after the last one back to the stock GPS; `gps_takeover_pick` is the one it
starts with. Where two displays share the texture, **Ctrl+Shift+F11** picks the one that shows the picture; on a car
with one screen (phone mounts) it switches between the picture and the game's navigation, and so does the
Infotainment button there. Portrait screens (phones) get the portrait layout, like the RAM 1500's. The choice is kept per
vehicle, and a display showing the game's navigation gets the now-playing strip along its bottom.

**Infotainment on phone mounts (Mustang, Charger):** their screen doesn't react to the button, so the plugin reads the
button itself: your own binding from the active profile's `controls.sii` (`mix infotainment`, with the modifiers and
devices it uses: wheel/controller buttons, hats, axes, keyboard keys, mouse buttons), checked against what the game
reads from DirectInput. It follows profile changes and edits in the Controls menu. diag.log (`INPUT` lines) shows the
binding as read, which device each `joyN` is, every controller button change as SCS numbers it (`b1` = DirectInput
"Button 0") and each press. Bindings that only exist in the game's controller templates (`semantical.…`) can't be read:
bind Infotainment in Options → Controls, or use Ctrl+Shift+F11. `[screen] infotainment_button=0` switches this off.

Pages, like the CarPlay mods': the game's **Infotainment** button blanks the screen, and every time it comes back the
next page shows: **Map** (the game's map with the now-playing bar), **Music**, **Trip**.

**Reverse gear:** on a vehicle with a backup camera (by default the Road Trip F-150, Bronco, Challenger and RAM 1500,
`[screen] reverse_camera` in the INI), without a mod the game's own screen shows while reverse is engaged. With the
Road Trip screens mod the plugin does nothing: the mod puts the game's camera page above the music, so the game
shows its camera for as long as it wants. Other vehicles keep the picture. With a CarPlay mod the game does this itself.

**Full screen:** without a mod the Road Trip cars draw their own interface (Ford SYNC menus, top bar, tabs) over the
cab screen picture. On the vehicles in `[screen] takeover_fullscreen` (by default the same four, with the size of their
screen's UI) the music and trip pages are copied over the whole screen after the game drew it, so that interface is
hidden. The map page becomes a generic one: a small shader pass draws the game's map over the whole screen (cropped to
its shape, not stretched) with the now-playing bar on top, or a small clock when nothing plays. Its shaders are
compiled at run time with Proton's `d3dcompiler_47.dll`; if that fails, or until the plugin has measured which part of
the game's texture the screen shows, the map page keeps the vehicle's interface. Reverse still shows the camera.
`diag.log` says what happened in its `TAKEOVER fullscreen:` and `TAKEOVER fullscreen map:` lines.

## Where the code lives

Develop on this repository's `linux` branch. CoachNowPlaying keeps a copy as its branch
[`etsnowplaying`](https://github.com/KoJesko/CoachNowPlaying/tree/etsnowplaying), fast-forwarded from here every hour by
its workflow `sync-etsnowplaying.yml`; don't commit there. To bring in CoachNowPlaying fixes:
`git fetch <coachnowplaying> && git merge <coachnowplaying>/linux`.

## Settings

The INI is the same as on Windows, but inside the game's Proton prefix:

```text
~/.local/share/Steam/steamapps/compatdata/227300/pfx/drive_c/users/steamuser/Documents/Euro Truck Simulator 2/EtsNowPlaying/EtsNowPlaying.ini
```

(ATS: `compatdata/270880/…/Documents/American Truck Simulator/…`.)

- `[media] app_filter=` is **empty** by default in this build (= any player). Put e.g. `spotify` there to show only
  Spotify. Local Radio is always shown.
- Bridge port: `CNP_BRIDGE_PORT` (default 8332), set for both the game and the service.
- Local Radio server: `LOCAL_RADIO_URL` (default `http://127.0.0.1:8330`).

## Troubleshooting

- `diag.log` (next to the INI) says `MEDIA bridge not reachable` → `systemctl --user status coach-mpris-bridge`.
- To see what the bridge sees: `curl http://127.0.0.1:8332/nowplaying` and `journalctl --user -u coach-mpris-bridge -f`.
- Roll back to the previous plugin: rename the newest `EtsNowPlaying.dll.bak-<date>` in `bin/win_x64/plugins/` to
  `EtsNowPlaying.dll`, and disable or delete `EtsNowPlaying_RoadTrip.scs`.

## Building by hand

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=linux/toolchain-llvm-mingw.cmake
cmake --build build-linux
python3 tools/gen_roadtrip_mod.py --check     # build and validate the Road Trip screens without writing them
```

The Windows (MSVC) build is unchanged: `build.bat` produces the version with the Windows media controls and
`app_filter=spotify`.

## Credits

[EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch and [CoachNowPlaying](https://github.com/videtess/CoachNowPlaying)
by videtess (MIT); its Linux build [KoJesko/CoachNowPlaying](https://github.com/KoJesko/CoachNowPlaying/tree/linux). The
bridge comes from the [Linux port of Local Radio](https://github.com/KoJesko/ets2-local-radio/tree/linux/linux/bridge).
Local Radio: [Koenvh1/ets2-local-radio](https://github.com/Koenvh1/ets2-local-radio) (MPL-2.0). Song recognition:
[SongRec](https://github.com/marin-m/SongRec) (GPL-3.0, used as a separate program).
