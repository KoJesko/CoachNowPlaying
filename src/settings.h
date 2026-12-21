#pragma once

// Windows: Spotify by default (the Windows media controls list every app). Linux/Proton build: any player, i.e.
// whatever the system plays (Local Radio in the browser, Spotify, ...), see media_mpris.cpp.
#ifdef _MSC_VER
#define ETSNP_DEFAULT_APP_FILTER "spotify"
#define ETSNP_DEFAULT_APP_FILTER_W L"spotify"
#else
#define ETSNP_DEFAULT_APP_FILTER ""
#define ETSNP_DEFAULT_APP_FILTER_W L""
#endif
#include "common.h"

namespace ep {

// User settings from <plugin folder>\EtsNowPlaying.ini. Missing keys are added with their defaults.
struct Settings {
    bool flipVertical = false;      // [screen] flip_vertical: the game samples the screen texture upside down
    std::string appFilter = ETSNP_DEFAULT_APP_FILTER;  // [media] app_filter: only show media from apps containing this text ("" = any)
    bool coverLookup = true;        // [radio] cover_lookup: look up song covers for radio titles on iTunes
    bool logoOnly = false;          // [radio] cover_mode=logo: always the station logo (or your own picture), never a song cover
    int radioStaleMs = 2500;        // [radio] pause_after_ms: no stream data for this long = radio paused
    int radioHoldMs = 600;          // [radio] switch_hold_ms: keep the radio screen this long after a stream ends
    bool touch = true;              // [touch] enabled: click the buttons on the screen with the mouse
    int autoFit = 1;                // [screen] auto_fit: 0 off, 1 fit the picture to each truck's display, 2 measure only
    bool extraSources = true;       // [radio] extra_sources: use the optional EtsNowPlaying.sources.ini
    bool textureFinder = false;     // [debug] texture_finder: developer tool (Ctrl+Shift+F6..F9), not in the default ini
    // [screen] gps_takeover: 1 = without a CarPlay mod (ATS trucks, TruckersMP, ...), show the picture on the game's own
    // cab screen (its 1024x1024 render target). Ctrl+Shift+F10 cycles: candidate 0, 1, ..., off (stock GPS).
    // auto (default) = like 1, but it switches itself off as soon as a CarPlay mod's screen loads. In reverse gear the
    // game's own screen (park/backup camera) shows for as long as the gear is in.
    // gpsTakeover: prepared at start (1 or auto); whether it is still in use: TakeoverActive() (d3d11_hooks.h).
    bool gpsTakeover = false;
    bool gpsTakeoverAuto = false;
    int gpsTakeoverPick = 0;        // [screen] gps_takeover_pick: which matching texture to use first (-1 = start off)
    // [screen] gps_takeover_hide: displays (meshes "indices:start:base", comma separated) that share the cab screen
    // texture but keep the game's own picture, e.g. the middle of a Volvo 9700's instrument cluster. Ctrl+Shift+F11.
    std::wstring gpsTakeoverHide;
    // [screen] reverse_camera: vehicles (parts of the telemetry vehicle id, comma separated) whose own screen has a
    // park/backup camera. Without a CarPlay mod, only these get the game's screen back while reversing; other vehicles
    // keep the picture. Default: the ATS Road Trip cars with a camera.
    std::string reverseCameraVehicles = "ford.f150_23,ford.bronco_24,dodge.challengr_23,ram.1500_25";
    // [screen] takeover_fullscreen: vehicles (part of the vehicle id) whose screen has a render texture of its own, with
    // the size of the screen's UI ("id:WxH", comma separated). Without a mod the pages then cover the whole screen, the
    // vehicle's own interface included (it is drawn there, then overwritten; the map page with the game's map filling
    // it). Default: the Road Trip cars.
    std::string takeoverFullscreen = "ford.f150_23:1280x800,ford.bronco_24:1280x800,dodge.challengr_23:1280x800,ram.1500_25:560x900";
    std::wstring ini;               // full path of EtsNowPlaying.ini
};

void LoadSettings(const std::wstring& dir);
const Settings& GetSettings();

}  // namespace ep
