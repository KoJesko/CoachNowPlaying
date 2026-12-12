# EtsNowPlaying for Linux (ETS2 / ATS under Proton)

A Linux build of [EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch. The radio side works like on
Windows. The difference is the player side: on Windows the plugin reads the Windows media controls, which Wine/Proton
doesn't have, so under Linux the "Spotify and other players" page stayed empty.

This build swaps that one part (`src/media_mpris.cpp` instead of `src/media.cpp`) for the native helper
**`coach-mpris-bridge`**, which lives in the [Linux port of Local Radio](https://github.com/KoJesko/ets2-local-radio/tree/linux/linux/bridge)
(`linux/bridge/`). It reads the "now playing" info of your Linux desktop (MPRIS):

- **Any player:** Spotify, VLC, a YouTube tab, … Title, artist, cover, progress bar and the ⏮ ⏯ ⏭ buttons work.
- **[ETS2/ATS Local Radio](https://github.com/KoJesko/ets2-local-radio)** (Linux port): station name and logo, and the
  song from the stream's own title or, when the station doesn't send one, from [SongRec](https://github.com/marin-m/SongRec)
  (Shazam) on ~12 s of the browser's audio. ⏮ ⏭ switch the station. In ATS the source reads "ATS Local Radio".

The in-game radio still wins: radio on shows the radio, radio off shows what your system plays.

It's the **same bridge** (same service, port and protocol) that CoachNowPlaying's Linux build uses. If that's installed
already, EtsNowPlaying uses the running service as it is. See CoachNowPlaying's
[README](https://github.com/KoJesko/CoachNowPlaying/blob/linux/linux/README.md) for what the bridge shows for Local Radio.

## Install

Needs: the game running under Proton, Python 3 with PyGObject (preinstalled on KDE/GNOME), and optionally `songrec`
and PipeWire's `pw-record` for song recognition.

```bash
sudo pacman -S songrec          # optional; Debian/Ubuntu/Fedora: see SongRec's README or its Flatpak
git clone -b linux https://github.com/KoJesko/EtsNowPlaying.git
cd EtsNowPlaying
./linux/install.sh              # --game-dir "<path to the game>" if it isn't in a standard Steam library
```

The installer:
1. **Builds the DLL** if [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) is in `~/.local/opt/`. Otherwise put
   `EtsNowPlaying.dll` from the Linux release into `linux/` first.
2. **Copies it** into `bin/win_x64/plugins/` of **ETS2 and ATS** (each one it finds), backing up an existing build.
3. **Starts the bridge** as a systemd user service at login (talk detection with YAMNet is optional, `NO_YAMNET=1`).
   It uses the bridge from your clone of [Local Radio's Linux port](https://github.com/KoJesko/ets2-local-radio/tree/linux)
   (found through its `ets2-local-radio` launcher, `~/ets2-local-radio` or `~/GitHub/ets2-local-radio`; or set
   `BRIDGE_DIR`). Without a clone it downloads the bridge from that repo's `linux-v1.1.0` release and checks it against
   a pinned SHA-256.

Don't load EtsNowPlaying together with other plugins that change the GPS screen (CoachNowPlaying,
PrismTextureStreamer): they'd get in each other's way.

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

## Building by hand

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=linux/toolchain-llvm-mingw.cmake
cmake --build build-linux
```

The Windows (MSVC) build is unchanged: `build.bat` still produces the original version with the Windows media
controls and `app_filter=spotify`.

## Credits

[EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch (MIT). The MPRIS backend and the hardening of covers,
logos and song text come from the Linux build of [CoachNowPlaying](https://github.com/KoJesko/CoachNowPlaying/tree/linux);
the bridge from the [Linux port of Local Radio](https://github.com/KoJesko/ets2-local-radio/tree/linux/linux/bridge). Local Radio:
[Koenvh1/ets2-local-radio](https://github.com/Koenvh1/ets2-local-radio) (MPL-2.0), Linux port
[KoJesko/ets2-local-radio](https://github.com/KoJesko/ets2-local-radio). Song recognition:
[SongRec](https://github.com/marin-m/SongRec) (GPL-3.0, used as a separate program).
