#pragma once
// Default [media] app_filter. Windows: Spotify, read from the Windows media controls. Linux (Proton) build: any
// player, because there the source is whatever the system plays (Local Radio in the browser, Spotify, ...), see
// media_mpris.cpp.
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
    bool flipVertical = true;       // [screen] flip_vertical: the game samples the screen texture upside down
    std::string appFilter = ETSNP_DEFAULT_APP_FILTER;  // [media] app_filter: only show media from apps containing this text ("" = any)
    bool coverLookup = true;        // [radio] cover_lookup: look up song covers for radio titles on iTunes
    bool logoOnly = false;          // [radio] cover_mode=logo: always the station logo (or your own picture), never a song cover
    int radioStaleMs = 2500;        // [radio] pause_after_ms: no stream data for this long = radio paused
    int radioHoldMs = 600;          // [radio] switch_hold_ms: keep the radio screen this long after a stream ends
    bool touch = true;              // [touch] enabled: click the buttons on the screen with the mouse
    int autoFit = 1;                // [screen] auto_fit: 0 off, 1 fit the picture to each truck's display, 2 measure only
    bool extraSources = true;       // [radio] extra_sources: use the optional EtsNowPlaying.sources.ini
    bool textureFinder = false;     // [debug] texture_finder: developer tool (Ctrl+Shift+F6..F9), not in the default ini
};

void LoadSettings(const std::wstring& dir);
const Settings& GetSettings();

}  // namespace ep
