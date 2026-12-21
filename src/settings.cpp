#include "settings.h"

#include "log.h"

#include <algorithm>
#include <cstdio>

namespace ep {
namespace {

Settings g_settings;

void EnsureKey(const std::wstring& ini, const wchar_t* section, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[8];
    GetPrivateProfileStringW(section, key, L"\x01", buf, 8, ini.c_str());
    if (buf[0] == L'\x01') WritePrivateProfileStringW(section, key, value, ini.c_str());
}

// Keys of older builds that are not user settings any more: removed unless somebody changed them.
void DropIfDefault(const std::wstring& ini, const wchar_t* section, const wchar_t* key, int defaultValue) {
    const int marker = -987654;
    int v = static_cast<int>(GetPrivateProfileIntW(section, key, marker, ini.c_str()));
    if (v == defaultValue) WritePrivateProfileStringW(section, key, nullptr, ini.c_str());
}

}  // namespace

const Settings& GetSettings() { return g_settings; }

void LoadSettings(const std::wstring& dir) {
    std::wstring ini = dir + L"\\EtsNowPlaying.ini";
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        FILE* f = _wfopen(ini.c_str(), L"wb");
        if (f) {
            const char text[] =
                "; EtsNowPlaying settings\r\n"
                "\r\n"
                "[settings]\r\n"
                "; format of this file, do not change\r\n"
                "version=2\r\n"
                "\r\n"
                "[screen]\r\n"
                "; With a CarPlay mod (\"[Trucks] Car Play\" / \"[Coaches] Car Play\" in ETS2, EtsNowPlaying's Road Trip screens\r\n"
                "; in ATS) the music page and the now-playing bar are drawn into the mod's screen; nothing to set here.\r\n"
                "; Without such a mod: auto = show the picture on the game's own cab screen (off by itself once a CarPlay\r\n"
                "; mod's screen loads), 1 = always, 0 = never. Ctrl+Shift+F10 picks the next screen texture / the stock GPS.\r\n"
                "; In reverse gear the game's own screen (park/backup camera) always shows.\r\n"
                "gps_takeover=auto\r\n"
                "; 1 = flip the picture vertically. Set to 1 if the music picture is upside down.\r\n"
                "flip_vertical=0\r\n"
                "; Without a CarPlay mod: 1 = fit the picture to the shape of each vehicle's display. 0 = off. 2 = only measure and log.\r\n"
                "auto_fit=1\r\n"
                "; Without a CarPlay mod: vehicles whose screen shows a backup camera in reverse (parts of the vehicle id,\r\n"
                "; comma separated). Only these get the game's screen back while reversing. Empty = never.\r\n"
                "reverse_camera=ford.f150_23,ford.bronco_24,dodge.challengr_23,ram.1500_25\r\n"
                "\r\n"
                "[media]\r\n"
                "; Only show media from apps whose name contains this text. Empty = any player.\r\n"
                "app_filter=" ETSNP_DEFAULT_APP_FILTER "\r\n"
                "\r\n"
                "[radio]\r\n"
                "; 1 = look up song covers and station logos online (iTunes, Deezer, radio-browser.info). 0 = off.\r\n"
                "cover_lookup=1\r\n"
                "; cover = song covers (the station's logo when none is found). logo = always the station's logo, never a song cover.\r\n"
                "; Own pictures for stations: put Station Name.png into the folder logos\\custom next to this file.\r\n"
                "cover_mode=cover\r\n"
                "; 1 = use the optional file EtsNowPlaying.sources.ini (extra song sources for stations that only send a show name).\r\n"
                "; 0 = never use it.\r\n"
                "extra_sources=1\r\n"
                "\r\n"
                "[touch]\r\n"
                "; Without a CarPlay mod: 1 = the buttons on the screen can be clicked with the mouse. (A CarPlay mod's screen\r\n"
                "; cannot be clicked; switch its pages with the \"Infotainment Display Mode\" key.)\r\n"
                "enabled=1\r\n";
            fwrite(text, 1, sizeof(text) - 1, f);
            fclose(f);
        }
    }
    // Upgrades from older builds (EtsNowPlaying 1.x keeps its INI; keys it did not have are added).
    if (GetPrivateProfileIntW(L"settings", L"version", 1, ini.c_str()) < 2) {
        // 1.x drew into the redirected GPS texture, which the game samples upside down, so it shipped flip_vertical=1.
        // 2.x draws through the CarPlay mods' UI or the cab screen render target, both upright: the old default would
        // now turn the picture over. Reset once; a later change by the player stays.
        if (GetPrivateProfileIntW(L"screen", L"flip_vertical", 0, ini.c_str()) == 1) {
            WritePrivateProfileStringW(L"screen", L"flip_vertical", L"0", ini.c_str());
            Logf("SETTINGS upgraded from 1.x: flip_vertical 1 -> 0 (the picture is no longer drawn upside down)");
        }
        WritePrivateProfileStringW(L"settings", L"version", L"2", ini.c_str());
    }
    EnsureKey(ini, L"screen", L"gps_takeover", L"auto");
    EnsureKey(ini, L"screen", L"flip_vertical", L"0");
    EnsureKey(ini, L"screen", L"auto_fit", L"1");
    EnsureKey(ini, L"screen", L"reverse_camera", L"ford.f150_23,ford.bronco_24,dodge.challengr_23,ram.1500_25");
    EnsureKey(ini, L"media", L"app_filter", ETSNP_DEFAULT_APP_FILTER_W);
    EnsureKey(ini, L"radio", L"cover_lookup", L"1");
    EnsureKey(ini, L"radio", L"cover_mode", L"cover");
    EnsureKey(ini, L"radio", L"extra_sources", L"1");
    EnsureKey(ini, L"touch", L"enabled", L"1");
    WritePrivateProfileStringW(L"beta", L"touch", nullptr, ini.c_str());
    WritePrivateProfileStringW(L"radio", L"stale_ms", nullptr, ini.c_str());
    WritePrivateProfileStringW(L"radio", L"hold_ms", nullptr, ini.c_str());
    DropIfDefault(ini, L"radio", L"pause_after_ms", 2500);
    DropIfDefault(ini, L"radio", L"switch_hold_ms", 600);
    DropIfDefault(ini, L"features", L"force_stage", -1);

    g_settings.flipVertical = GetPrivateProfileIntW(L"screen", L"flip_vertical", 0, ini.c_str()) != 0;
    g_settings.coverLookup = GetPrivateProfileIntW(L"radio", L"cover_lookup", 1, ini.c_str()) != 0;
    {
        wchar_t mode[16] = {};
        GetPrivateProfileStringW(L"radio", L"cover_mode", L"cover", mode, 16, ini.c_str());
        g_settings.logoOnly = _wcsicmp(mode, L"logo") == 0;
    }
    g_settings.radioStaleMs = static_cast<int>(GetPrivateProfileIntW(L"radio", L"pause_after_ms", 2500, ini.c_str()));
    g_settings.radioHoldMs = static_cast<int>(GetPrivateProfileIntW(L"radio", L"switch_hold_ms", 600, ini.c_str()));
    g_settings.extraSources = GetPrivateProfileIntW(L"radio", L"extra_sources", 1, ini.c_str()) != 0;
    g_settings.touch = GetPrivateProfileIntW(L"touch", L"enabled", 1, ini.c_str()) != 0;
    g_settings.textureFinder = GetPrivateProfileIntW(L"debug", L"texture_finder", 0, ini.c_str()) != 0;
    {
        wchar_t v[16] = {};
        GetPrivateProfileStringW(L"screen", L"gps_takeover", L"auto", v, 16, ini.c_str());
        g_settings.gpsTakeoverAuto = _wcsicmp(v, L"auto") == 0;
        g_settings.gpsTakeover = g_settings.gpsTakeoverAuto || _wtoi(v) != 0;
    }
    g_settings.gpsTakeoverPick = static_cast<int>(GetPrivateProfileIntW(L"screen", L"gps_takeover_pick", 0, ini.c_str()));
    {
        wchar_t hide[512] = {};
        GetPrivateProfileStringW(L"screen", L"gps_takeover_hide", L"", hide, 512, ini.c_str());
        g_settings.gpsTakeoverHide = hide;
    }
    {
        wchar_t cams[512] = {};
        GetPrivateProfileStringW(L"screen", L"reverse_camera", L"ford.f150_23,ford.bronco_24,dodge.challengr_23,ram.1500_25", cams, 512, ini.c_str());
        std::string c;
        for (const wchar_t* p = cams; *p; ++p) {
            if (*p < 128) c += static_cast<char>(tolower(static_cast<int>(*p)));
        }
        g_settings.reverseCameraVehicles = c;
    }
    {
        wchar_t full[512] = {};
        GetPrivateProfileStringW(L"screen", L"takeover_fullscreen", L"ford.f150_23:1280x800,ford.bronco_24:1280x800,dodge.challengr_23:1280x800,ram.1500_25:560x900", full, 512, ini.c_str());
        std::string c;
        for (const wchar_t* p = full; *p; ++p) {
            if (*p < 128) c += static_cast<char>(tolower(static_cast<int>(*p)));
        }
        g_settings.takeoverFullscreen = c;
    }
    g_settings.ini = ini;
    g_settings.autoFit = static_cast<int>(GetPrivateProfileIntW(L"screen", L"auto_fit", 1, ini.c_str()));

    wchar_t filter[128] = {};
    GetPrivateProfileStringW(L"media", L"app_filter", ETSNP_DEFAULT_APP_FILTER_W, filter, 128, ini.c_str());
    int n = WideCharToMultiByte(CP_UTF8, 0, filter, -1, nullptr, 0, nullptr, nullptr);
    std::string f(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, filter, -1, f.data(), n, nullptr, nullptr);
    for (auto& c : f) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    g_settings.appFilter = f;

    Logf("SETTINGS gps_takeover=%s flip_vertical=%d auto_fit=%d app_filter='%s' cover_lookup=%d cover_mode=%s touch=%d",
         g_settings.gpsTakeoverAuto ? "auto" : g_settings.gpsTakeover ? "1" : "0", g_settings.flipVertical, g_settings.autoFit,
         g_settings.appFilter.c_str(), g_settings.coverLookup, g_settings.logoOnly ? "logo" : "cover", g_settings.touch);
}

}  // namespace ep
