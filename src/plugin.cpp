#include "common.h"

#include "cover_lookup.h"
#include "d3d11_hooks.h"
#include "eta_screen.h"
#include "extra_sources.h"
#include "job.h"
#include "log.h"
#include "media.h"
#include "net_hooks.h"
#include "radio_tracker.h"
#include "renderer.h"
#include "safe_mode.h"
#include "screen_fit.h"
#include "settings.h"
#include "station_logo.h"
#include "version.h"

// The SDK header declares the entry points without extern "C"; the game looks them up by plain name.
extern "C" {
#include <scssdk_telemetry.h>
#include <common/scssdk_telemetry_common_channels.h>
#include <common/scssdk_telemetry_common_configs.h>
#include <common/scssdk_telemetry_truck_common_channels.h>
}

#include <MinHook.h>

#include <atomic>
#include <thread>
#include <shlobj.h>

// EtsNowPlaying 2 is built on CoachNowPlaying (by videtess, itself based on EtsNowPlaying 1.1.4). It no longer patches
// game code. Two ways onto the cab screen, both through the D3D11 hooks (d3d11_hooks.cpp):
//  * with a CarPlay mod ("[Trucks] Car Play" / "[Coaches] Car Play" in ETS2, EtsNowPlaying's Road Trip screens in ATS)
//    the mod's own UI draws placeholder textures (/material/ui/cpc_np/*.dds) and we only swap their views for our
//    pictures: the game lights and places them like every other part of its screen, and its park camera page still
//    shows when reversing;
//  * without one ([screen] gps_takeover=auto, the default) the picture replaces the game's cab screen render target,
//    except in reverse gear, where the game's own screen (and its park/backup camera) shows.
// A game update can therefore at most stop the picture from showing; the game's own GPS is never switched off.

namespace {

scs_log_t g_scsLog = nullptr;

void GameLog(scs_log_type_t type, const char* msg) {
    if (g_scsLog) g_scsLog(type, msg);
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

double NumberOf(const scs_value_t& v) {
    switch (v.type) {
        case SCS_VALUE_TYPE_u32: return v.value_u32.value;
        case SCS_VALUE_TYPE_s32: return v.value_s32.value;
        case SCS_VALUE_TYPE_u64: return static_cast<double>(v.value_u64.value);
        case SCS_VALUE_TYPE_s64: return static_cast<double>(v.value_s64.value);
        case SCS_VALUE_TYPE_float: return v.value_float.value;
        case SCS_VALUE_TYPE_double: return v.value_double.value;
        default: return 0.0;
    }
}

// Telemetry for the arrival time, speed limit and trip fields (eta_screen.cpp). A null value means the channel has no
// value right now.
SCSAPI_VOID OnGameTime(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    if (v && v->type == SCS_VALUE_TYPE_u32) ep::EtaSetGameTime(v->value_u32.value);
}
SCSAPI_VOID OnNavTime(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    ep::EtaSetNavigationTime(v && v->type == SCS_VALUE_TYPE_float ? v->value_float.value : 0.0f);
}
SCSAPI_VOID OnSpeedLimit(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    ep::EtaSetSpeedLimit(v && v->type == SCS_VALUE_TYPE_float ? v->value_float.value : 0.0f);
}
SCSAPI_VOID OnNavDistance(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    ep::EtaSetNavigationDistance(v && v->type == SCS_VALUE_TYPE_float ? v->value_float.value : 0.0f);
}

// Electrics on/off: the CarPlay screen plays its start-up animation when the vehicle is switched on.
SCSAPI_VOID OnElectric(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    if (v && v->type == SCS_VALUE_TYPE_bool) ep::EtaSetElectric(v->value_bool.value != 0);
}

// Gear as the dashboard shows it: negative = reverse. Without a CarPlay mod the game's own screen (park/backup camera)
// is shown while reversing, on the vehicles listed in [screen] reverse_camera; with a mod the game handles that itself
// (park camera page, UI group 910/911).
SCSAPI_VOID OnGear(const scs_string_t, const scs_u32_t, const scs_value_t* const v, const scs_context_t) {
    ep::TakeoverSetReverse(v && v->type == SCS_VALUE_TYPE_s32 && v->value_s32.value < 0);
}

SCSAPI_VOID OnConfiguration(const scs_event_t, const void* const info, const scs_context_t) {
    const auto* c = static_cast<const scs_telemetry_configuration_t*>(info);
    if (!c || !c->id) return;
    if (strcmp(c->id, SCS_TELEMETRY_CONFIG_truck) == 0) {
        // Only logged: which vehicle the diag.log belongs to (Road Trip car, truck, coach).
        // The id is the model: two trucks of the same model differ in their licence plate.
        std::string ident, id, plate;
        for (const scs_named_value_t* a = c->attributes; a && a->name; ++a) {
            if (a->value.type != SCS_VALUE_TYPE_string || !a->value.value_string.value) continue;
            if (strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_brand_id) == 0) ident += std::string(a->value.value_string.value) + " ";
            else if (strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_id) == 0) {
                id = a->value.value_string.value;
                ident += id + " ";
            } else if (strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_license_plate) == 0 ||
                       strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_license_plate_country_id) == 0) {
                if (!plate.empty()) plate += " / ";
                plate += a->value.value_string.value;
            }
        }
        if (!ident.empty()) ep::Logf("VEHICLE %s", ident.c_str());
        if (!id.empty()) ep::TakeoverSetVehicle(id, plate);  // backup camera in reverse only where the screen has one
    } else if (strcmp(c->id, SCS_TELEMETRY_CONFIG_job) == 0) {
        std::string src, dst;
        float km = 0.0f;
        for (const scs_named_value_t* a = c->attributes; a && a->name; ++a) {
            const bool str = a->value.type == SCS_VALUE_TYPE_string && a->value.value_string.value;
            if (str && strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_source_city) == 0) src = a->value.value_string.value;
            else if (str && strcmp(a->name, SCS_TELEMETRY_CONFIG_ATTRIBUTE_destination_city) == 0) dst = a->value.value_string.value;
            else if (strcmp(a->name, "planned_distance.km") == 0) km = static_cast<float>(NumberOf(a->value));
        }
        ep::JobSet(src, dst, km);  // empty attribute set = no job
    }
}

}  // namespace

// Background retries of the D3D11 hooks when they could not be installed at start-up (see scs_telemetry_init).
std::thread g_gfxRetry;
std::atomic<bool> g_gfxRetryStop{false};

extern "C" SCSAPI_RESULT scs_telemetry_init(const scs_u32_t version,
                                            const scs_telemetry_init_params_t* const params) {
    if (version != SCS_TELEMETRY_VERSION_1_00 && version != SCS_TELEMETRY_VERSION_1_01) return SCS_RESULT_unsupported;
    const auto* p = static_cast<const scs_telemetry_init_params_v100_t*>(params);
    g_scsLog = p->common.log;

    // Never let the game unload us while hooks point into this module.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&scs_telemetry_init), &self);

    std::string gameId = p->common.game_id ? p->common.game_id : "";
    const wchar_t* docsName = gameId == "ats" ? L"American Truck Simulator" : L"Euro Truck Simulator 2";
    std::wstring docs = KnownFolder(FOLDERID_Documents) + L"\\" + docsName;
    std::wstring dir = docs + L"\\EtsNowPlaying";
    ep::SetGameDirs(docs, dir);
    ep::LogInit(dir);
    ep::Logf("EtsNowPlaying v" ETSNP_VERSION ", game_id='%s' game_name='%s' telemetry=%u.%u", gameId.c_str(),
             p->common.game_name ? p->common.game_name : "", SCS_GET_MAJOR_VERSION(version),
             SCS_GET_MINOR_VERSION(version));

    try {
        MH_STATUS st = MH_Initialize();
        if (st != MH_OK) {
            ep::Logf("MH_Initialize failed: %s", MH_StatusToString(st));
            GameLog(SCS_LOG_TYPE_error, "[EtsNowPlaying] MinHook init failed");
            return SCS_RESULT_ok;  // never block the game because of us
        }
        ep::LoadSettings(dir);
        const ep::Settings& settings = ep::GetSettings();
        ep::Features features = ep::SafeModeBegin(dir);
        ep::RadioTrackerInit();
        // Network hooks detect the in-game radio stream (station, song). ON by default. If joining a Convoy session
        // fails with "DLCs do not match", set [radio] stream_titles=0 in EtsNowPlaying.ini (no radio info then).
        const std::wstring iniPath = dir + L"\\EtsNowPlaying.ini";
        int streamTitles = static_cast<int>(GetPrivateProfileIntW(L"radio", L"stream_titles", -1, iniPath.c_str()));
        if (streamTitles < 0) {
            WritePrivateProfileStringW(L"radio", L"stream_titles", L"1", iniPath.c_str());
            streamTitles = 1;
        }
        bool net = streamTitles != 0 && ep::NetHooksInstall();
        ep::Logf("NET radio stream titles %s (EtsNowPlaying.ini [radio] stream_titles=%d)", net ? "on" : "off", streamTitles);
        // With a CarPlay mod the picture is drawn inside the game's UI pass: the game places it, so neither the fit nor
        // the mouse mapping is needed (and the mod's screen cannot be clicked). Without a mod (GPS takeover) the picture
        // replaces the whole cab screen texture, of which the display only shows a window: the fit ([screen] auto_fit)
        // finds that window and the display's shape, and the buttons can be clicked ([touch] enabled).
        const bool takeover = settings.gpsTakeover;
        ep::FitInit(takeover ? settings.autoFit : 0);
        if (takeover) ep::kScreenHeight = 1024;
        const bool touch = takeover && features.touch && settings.touch;
        bool gfx = ep::D3D11HooksInstall(features.screen, features.upload, touch);
        if (!gfx) {
            // Something in the process refused the throwaway device at start-up (seen in ATS sessions started through a
            // launcher that also starts TruckersMP). Try again in the background for two minutes: hooks installed late
            // still catch the next cab screen the game makes (vehicle change, Infotainment, switching the power).
            g_gfxRetry = std::thread([screen = features.screen, upload = features.upload, touch] {
                for (int i = 1; i <= 40; ++i) {
                    for (int t = 0; t < 30; ++t) {
                        if (g_gfxRetryStop.load()) return;
                        Sleep(100);
                    }
                    if (ep::D3D11HooksInstall(screen, upload, touch)) {
                        ep::Logf("D3D11 hooks installed on try %d (%d s after start)", i + 1, i * 3);
                        return;
                    }
                }
                ep::Logf("D3D11 hooks: gave up after 2 minutes, no screen features in this session");
            });
        }
        ep::MediaStart();  // Windows media controls (Spotify, ...) or, on Linux, the MPRIS bridge
        ep::CoverLookupStart();
        ep::ExtraSourcesStart();
        ep::StationLogoStart();
        ep::RendererStart();
        ep::Logf("init done: net=%d d3d11=%d takeover=%s touch=%d", net, gfx,
                 settings.gpsTakeoverAuto ? "auto" : takeover ? "on" : "off", touch);
        GameLog(SCS_LOG_TYPE_message, "[EtsNowPlaying] started, see Documents\\...\\EtsNowPlaying\\diag.log");
        if (p->register_for_event) {
            p->register_for_event(SCS_TELEMETRY_EVENT_configuration, OnConfiguration, nullptr);
        }
        if (p->register_for_channel) {
            p->register_for_channel(SCS_TELEMETRY_CHANNEL_game_time, SCS_U32_NIL, SCS_VALUE_TYPE_u32,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnGameTime, nullptr);
            p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_time, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnNavTime, nullptr);
            p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_distance, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnNavDistance, nullptr);
            p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_navigation_speed_limit, SCS_U32_NIL, SCS_VALUE_TYPE_float,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnSpeedLimit, nullptr);
            p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_electric_enabled, SCS_U32_NIL, SCS_VALUE_TYPE_bool,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnElectric, nullptr);
            p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_displayed_gear, SCS_U32_NIL, SCS_VALUE_TYPE_s32,
                                    SCS_TELEMETRY_CHANNEL_FLAG_none, OnGear, nullptr);
        }
    } catch (...) {
        ep::Logf("exception during init");
    }
    return SCS_RESULT_ok;
}

extern "C" SCSAPI_VOID scs_telemetry_shutdown(void) {
    ep::Logf("shutdown");
    g_gfxRetryStop = true;
    if (g_gfxRetry.joinable()) g_gfxRetry.join();
    ep::NetHooksDisable();
    ep::D3D11HooksDisable();
    ep::EtaStop();
    ep::RendererStop();
    ep::MediaStop();
    ep::ExtraSourcesStop();
    ep::StationLogoStop();
    ep::CoverLookupStop();
    ep::RadioTrackerShutdown();
    ep::SafeModeEndClean();
    // Hooks stay installed (they pass through) because the module is pinned and the game is exiting.
}

BOOL APIENTRY DllMain(HMODULE, DWORD, LPVOID) { return TRUE; }
