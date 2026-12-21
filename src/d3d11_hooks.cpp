#include "d3d11_hooks.h"
#include "input_watch.h"

#include "eta_screen.h"
#include "log.h"
#include "renderer.h"
#include "screen_assets.h"
#include "screen_fit.h"
#include "settings.h"
#include "touch.h"

#include <MinHook.h>
#include <d3d11.h>
#include <d3dcompiler.h>  // types only: D3DCompile is loaded at run time (FullscreenMapInit)
#include <dxgi1_2.h>

#include <algorithm>
#include <bitset>
#include <cmath>
#include <cwchar>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ep {
namespace {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using PSSetSRVFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using CreateSRVFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, ID3D11Resource*,
                                                const D3D11_SHADER_RESOURCE_VIEW_DESC*,
                                                ID3D11ShaderResourceView**);
using CreateTex2DFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*,
                                                  const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);

PresentFn g_present;
Present1Fn g_present1;
PSSetSRVFn g_psSetSrv;
using OMSetRTFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, ID3D11RenderTargetView* const*, ID3D11DepthStencilView*);
OMSetRTFn g_omSetRt;
CreateSRVFn g_createSrv;
CreateTex2DFn g_createTex2D;
std::atomic<bool> g_off{false};

// ---------------------------------------------------------------------------------------------
// Cabin screen. The CarPlay mod's music page draws a 60x1996 BC3 placeholder (see screen_assets.h) inside the game's
// UI pass. We leave that texture completely alone and only swap the view at bind
// time: whenever the game binds a shader resource view of the placeholder, the pixel shader gets a view
// of our own BGRA texture instead. The renderer's frames are copied into that texture from Present.
// ---------------------------------------------------------------------------------------------
std::mutex g_screenMx;
// GPS takeover in use ([screen] gps_takeover=1, or auto until the mod's screen loads). Read on the render thread, set at
// start; with gps_takeover=auto it pauses while a mod's screen is in use (TakeoverPauseForMod / TakeoverResume).
std::atomic<bool> g_takeover{false};
// Reverse gear (telemetry). With a CarPlay mod (the Road Trip screens mod too) the plugin does nothing: the mod puts
// the game's park camera page (UI groups 910/911) above every page, so the game shows its camera over the music for
// exactly as long as it wants, as with the CarPlay mods for coaches. Without a mod, in a vehicle with a backup camera
// ([screen] reverse_camera), the takeover lets the game's own cab screen show while reverse is in.
std::atomic<bool> g_reverse{false};
std::atomic<bool> g_cameraVehicle{false};  // the current vehicle is listed in [screen] reverse_camera

bool PassThroughForCamera() {
    return g_cameraVehicle.load(std::memory_order_relaxed) && g_reverse.load(std::memory_order_relaxed) &&
           g_takeover.load(std::memory_order_relaxed);
}
ID3D11Texture2D* g_placeholder = nullptr;  // the game's texture (we keep one reference to compare pointers safely)
ID3D11Texture2D* g_ourTex = nullptr;       // our private BGRA texture
ID3D11ShaderResourceView* g_ourSrv = nullptr;
std::atomic<ID3D11ShaderResourceView*> g_ourSrvAtomic{nullptr};
// last time the game bound the MUSIK placeholder (= the music page is being drawn); uploads pause while it is hidden
std::atomic<ULONGLONG> g_screenBoundTick{0};
// gps_takeover=auto with a CarPlay mod (Road Trip screens): the takeover pauses while the game draws the mod's screen
// and resumes on the next vehicle change, so a truck or a car without the mod gets the picture again in the same session.
std::atomic<bool> g_takeoverPaused{false};
std::atomic<ULONGLONG> g_modBoundTick{0};     // last time the game bound one of the mod's placeholders
std::atomic<ULONGLONG> g_takeoverSince{0};    // the takeover (re)started: only later mod binds pause it
std::atomic<unsigned> g_vehicleSerial{0};     // counts vehicle changes
std::atomic<unsigned> g_pausedSerial{0};      // ... the count when the takeover paused
std::atomic<unsigned> g_seqAtVehicle{0};      // g_gpsSeq at the last vehicle change: newer cab screens are its own
// While paused, until this time the next cab screen pair counts as a vehicle change (0 = never): set when the same
// vehicle's configuration comes again (a reload, or a truck the telemetry can't tell apart), and when the takeover paused
// before the new vehicle had made its own screen (the mod's screen drawn then was the old vehicle's).
std::atomic<ULONGLONG> g_pairIsNewVehicleUntil{0};
// The mod's music placeholders (np, np_a<k>, ...) and the game's views of them: kept apart from the takeover's own
// lists, which forget them, so the mod's picture can come back after a pause.
constexpr int kMaxMod = 8;
std::atomic<ID3D11ShaderResourceView*> g_modViews[kMaxMod];
std::atomic<float> g_modViewAspect[kMaxMod];
ID3D11Texture2D* g_modPlaceholder[kMaxMod] = {};  // one reference each, g_screenMx; the newest is g_modNewest
D3D11_TEXTURE2D_DESC g_modDesc[kMaxMod] = {};
int g_modNewest = -1;
bool g_placeholderSrgb = false;

constexpr int kMaxSwap = 8;
std::atomic<ID3D11ShaderResourceView*> g_swap[kMaxSwap];  // the game's views of the placeholder
std::atomic<float> g_swapAspect[kMaxSwap];                 // ... and the music page shape of that view (0 = standard)
std::atomic<float> g_screenAspect{0.0f};                   // shape of the view bound last
float g_placeholderAspect = 0.0f;                          // shape of the placeholder in g_placeholder

uint64_t g_screenUploaded = 0;
ID3D11Texture2D* g_screenUploadedTo = nullptr;
bool g_replaceTexture = true;
bool g_uploadFrames = true;
uint64_t g_uploadCount = 0;
ULONGLONG g_lastHeartbeat = 0;
bool g_removedLogged = false;

const char* RemovedReasonName(HRESULT hr) {
    switch (hr) {
        case S_OK: return "S_OK";
        case DXGI_ERROR_DEVICE_HUNG: return "DEVICE_HUNG";
        case DXGI_ERROR_DEVICE_REMOVED: return "DEVICE_REMOVED";
        case DXGI_ERROR_DEVICE_RESET: return "DEVICE_RESET";
        case DXGI_ERROR_DRIVER_INTERNAL_ERROR: return "DRIVER_INTERNAL_ERROR";
        case DXGI_ERROR_INVALID_CALL: return "INVALID_CALL";
        default: return "other";
    }
}

void LogDesc(const char* what, const D3D11_TEXTURE2D_DESC& d, bool hasInit) {
    Logf("SCREEN %s: %ux%u fmt=%u mips=%u array=%u samples=%u usage=%u bind=0x%x cpu=0x%x misc=0x%x init=%d", what, d.Width,
         d.Height, static_cast<unsigned>(d.Format), d.MipLevels, d.ArraySize, d.SampleDesc.Count,
         static_cast<unsigned>(d.Usage), d.BindFlags, d.CPUAccessFlags, d.MiscFlags, hasInit ? 1 : 0);
}

// The placeholder is the CarPlay mod's own file /material/ui/cpc_np/np.dds, a BC3 texture with one mip level
// and the deliberately odd size 60x1996 that no game texture uses. The game creates it without data (it streams the
// pixels in later), so it can only be recognised by its description: every field has to match.
bool IsPlaceholder(const D3D11_TEXTURE2D_DESC* d) {
    return IsMusicPlaceholderWidth(d->Width) && d->Height == kPlaceholderHeight &&
           d->ArraySize == 1 && d->MipLevels == 1 &&
           d->SampleDesc.Count == 1 && d->Usage == D3D11_USAGE_DEFAULT && d->BindFlags == D3D11_BIND_SHADER_RESOURCE &&
           d->CPUAccessFlags == 0 && d->MiscFlags == 0 &&
           (d->Format == DXGI_FORMAT_BC3_UNORM || d->Format == DXGI_FORMAT_BC3_UNORM_SRGB ||
            d->Format == DXGI_FORMAT_BC3_TYPELESS);
}

bool IsSrgbFormat(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_BC3_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

// GPS takeover (no mod, e.g. TruckersMP): the game draws its cab screen into a 1024x1024 RGBA8 render target that is
// also sampled (bind = shader resource | render target). Found with the texture finder on 2026-11-25: on a coach only
// 2 of ~1750 bound textures look like this, so the user picks the right one with Ctrl+Shift+F10.
// Idea credit: PrismTextureStreamer by Baldywaldy09 showed that a plugin can take over a cab screen on TruckersMP
// (https://github.com/Baldywaldy09/PrismTextureStreamer). No code taken from it; this reuses the placeholder swap.
bool IsGpsRenderTarget(const D3D11_TEXTURE2D_DESC* d) {
    return d->Width == 1024 && d->Height == 1024 && d->ArraySize == 1 && d->MipLevels == 1 && d->SampleDesc.Count == 1 &&
           d->Usage == D3D11_USAGE_DEFAULT && d->BindFlags == (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET) &&
           d->CPUAccessFlags == 0 && d->MiscFlags == 0 &&
           (d->Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d->Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
            d->Format == DXGI_FORMAT_R8G8B8A8_TYPELESS);
}

int SwapSlot(ID3D11ShaderResourceView* s) {
    for (size_t i = 0; i < kMaxSwap; ++i) {
        if (g_swap[i].load(std::memory_order_relaxed) == s) return static_cast<int>(i);
    }
    return -1;
}

bool IsSwapSrv(ID3D11ShaderResourceView* s) { return SwapSlot(s) >= 0; }

void AddSwapSrv(ID3D11ShaderResourceView* s, float aspect = 0.0f) {
    for (size_t i = 0; i < kMaxSwap; ++i) {
        if (g_swap[i].load() == s) {
            g_swapAspect[i].store(aspect);
            return;
        }
    }
    for (size_t i = 0; i < kMaxSwap; ++i) {
        ID3D11ShaderResourceView* expected = nullptr;
        g_swapAspect[i].store(aspect);  // before the view appears in its slot: a bind never sees the old value
        if (g_swap[i].compare_exchange_strong(expected, s)) return;
    }
    Logf("SCREEN too many views of the placeholder, ignoring one");
}

void RemoveSwapSrv(ID3D11ShaderResourceView* s) {
    for (auto& slot : g_swap) {
        ID3D11ShaderResourceView* expected = s;
        slot.compare_exchange_strong(expected, nullptr);
    }
}

// The game created its placeholder texture: make our private texture next to it.
void OnPlaceholderCreated(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC& d, ID3D11Texture2D* placeholder, bool hasInit) {
    LogDesc("placeholder created by the game", d, hasInit);

    D3D11_TEXTURE2D_DESC nd{};
    nd.Width = kScreenWidth;
    nd.Height = kScreenHeight;
    nd.MipLevels = 1;
    nd.ArraySize = 1;
    // GPS takeover: the same format family as the game's cab screen texture (RGBA8), so the map page can copy the game's
    // map into ours on the GPU. The renderer's BGRA frames are converted when they are uploaded.
    nd.Format = g_takeover ? DXGI_FORMAT_R8G8B8A8_TYPELESS : DXGI_FORMAT_B8G8R8A8_TYPELESS;
    nd.SampleDesc.Count = 1;
    nd.Usage = D3D11_USAGE_DEFAULT;
    nd.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    ID3D11Texture2D* tex = nullptr;
    HRESULT hr = g_createTex2D(dev, &nd, nullptr, &tex);  // the original function: do not re-enter our hook
    if (FAILED(hr) || !tex) {
        Logf("SCREEN could not create our texture: 0x%08lx", static_cast<unsigned long>(hr));
        return;
    }
    std::lock_guard<std::mutex> lock(g_screenMx);
    if (g_ourSrv) {
        g_ourSrvAtomic = nullptr;
        g_ourSrv->Release();
        g_ourSrv = nullptr;
    }
    if (g_ourTex) g_ourTex->Release();
    if (g_placeholder) g_placeholder->Release();
    g_ourTex = tex;
    g_placeholder = placeholder;
    g_placeholder->AddRef();
    g_placeholderSrgb = IsSrgbFormat(d.Format);
    g_placeholderAspect = g_takeover ? 0.0f : PlaceholderAspect(d.Width);
    Logf("SCREEN our %ux%u texture created next to the game's placeholder %p (thread %lu)", nd.Width, nd.Height,
         static_cast<void*>(placeholder), GetCurrentThreadId());
    FitReset("new screen texture");  // a new truck / reload: measure the display again
    TouchResetScan();
}

// The game made a view of the placeholder: make the matching view of our texture.
void OnPlaceholderViewCreated(ID3D11Device* dev, ID3D11ShaderResourceView* gameView,
                              const D3D11_SHADER_RESOURCE_VIEW_DESC* desc) {
    std::lock_guard<std::mutex> lock(g_screenMx);
    if (!g_ourTex) return;
    bool srgb = desc && desc->Format != DXGI_FORMAT_UNKNOWN ? IsSrgbFormat(desc->Format) : g_placeholderSrgb;

    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    if (g_takeover) vd.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    else vd.Format = srgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    vd.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView* ours = nullptr;
    HRESULT hr = g_createSrv(dev, g_ourTex, &vd, &ours);
    if (FAILED(hr) || !ours) {
        Logf("SCREEN could not create our view: 0x%08lx", static_cast<unsigned long>(hr));
        return;
    }
    ID3D11ShaderResourceView* old = g_ourSrv;
    g_ourSrv = ours;
    g_ourSrvAtomic = ours;
    TouchSetScreenView(ours);
    if (old) old->Release();  // leaked bind slots keep their own reference
    AddSwapSrv(gameView, g_placeholderAspect);
    Logf("SCREEN game view %p of the placeholder will show our texture (%s%s)", static_cast<void*>(gameView),
         srgb ? "sRGB" : "linear", g_placeholderAspect > 0.0f ? (g_placeholderAspect < 1.0f ? ", tall music page" : ", wide music page") : "");
}

// ---- GPS takeover ---------------------------------------------------------------------------------------------------
// The game makes these render targets in pairs (cab screen first, then a second one of the same size) and throws them
// away and makes new ones whenever the bus is switched off and on again. So the picture follows the screen itself:
// when the texture we show is released, the first one the game makes next is the new screen.
struct GpsCand {
    ID3D11Texture2D* tex;  // one reference held by us
    D3D11_TEXTURE2D_DESC desc;
    std::vector<ID3D11ShaderResourceView*> views;  // the game's views of it (keys only, no reference)
    unsigned seq;  // creation number: the game makes them in pairs, odd = second of a pair (the flipped copy)
};
unsigned g_gpsSeq = 0;
std::vector<GpsCand> g_gps;            // under g_screenMx, in creation order
std::atomic<bool> g_drawsReset{false};
std::atomic<int> g_page{kPageMusic};  // GPS takeover page (see TakeoverPage)
ULONGLONG g_shownPairTick = 0;        // when the screen texture now in use was made
void OnScreenCameBack(ULONGLONG oldPairTick);
std::atomic<bool> g_takeoverFlip{false};  // shown texture is the second of its pair (a flipped copy of the first)  // a new screen texture: the displays drawn from it are found again
ID3D11Texture2D* g_gpsShown = nullptr;  // candidate showing our picture, nullptr = none
bool g_gpsOff = false;                 // switched off with Ctrl+Shift+F10: the stock screen stays until switched on
bool g_gpsManual = false;              // picked with Ctrl+Shift+F10 for the current pair: no automatic move
int g_gpsSkip = 0;                     // [screen] gps_takeover_pick: skip this many first candidates at the start
int g_gpsLogged = 0;

// Only we still hold it (our candidate reference, plus the placeholder reference if it is shown): the game let go.
bool OnlyWeHold(ID3D11Texture2D* t) {
    const ULONG ours = 1 + (t == g_placeholder ? 1 : 0);
    t->AddRef();
    return t->Release() <= ours;
}

void ClearSwapSrvs() {
    for (auto& slot : g_swap) slot.store(nullptr);
}

// Show our picture on `tex` (a known candidate) or on nothing (nullptr). Called without g_screenMx held.
void GpsSelect(ID3D11Texture2D* tex, const char* why) {
    GpsCand cand{};
    size_t index = 0, count = 0;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        ClearSwapSrvs();
        g_gpsShown = nullptr;
        g_takeoverFlip.store(false);
        g_drawsReset.store(true);
        count = g_gps.size();
        for (size_t i = 0; tex && i < g_gps.size(); ++i) {
            if (g_gps[i].tex == tex) {
                cand = g_gps[i];
                index = i;
            }
        }
        if (!cand.tex) {
            Logf("TAKEOVER off (%s): the stock cab screen shows (%zu candidates known)", why, count);
            return;
        }
        g_gpsShown = cand.tex;
        g_takeoverFlip.store(cand.seq % 2 == 1);
        cand.tex->AddRef();
    }
    ID3D11Device* dev = nullptr;
    cand.tex->GetDevice(&dev);
    if (dev) {
        OnPlaceholderCreated(dev, cand.desc, cand.tex, false);  // our BGRA texture + this texture as "placeholder"
        for (ID3D11ShaderResourceView* v : cand.views) OnPlaceholderViewCreated(dev, v, nullptr);
        Logf("TAKEOVER CarPlay on candidate #%zu of %zu = %p (%s, %zu views%s)", index, count,
             static_cast<void*>(cand.tex), why, cand.views.size(), cand.seq % 2 == 1 ? ", second of a pair: drawn flipped" : "");
        dev->Release();
    }
    cand.tex->Release();
}

void OnGpsTargetCreated(const D3D11_TEXTURE2D_DESC& d, ID3D11Texture2D* tex) {
    bool select = false, lostShown = false, secondHalf = false;
    size_t index = 0;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        for (size_t i = 0; i < g_gps.size();) {  // forget screens the game has let go of
            if (OnlyWeHold(g_gps[i].tex)) {
                if (g_gps[i].tex == g_gpsShown) {
                    g_gpsShown = nullptr;
                    ClearSwapSrvs();
                    lostShown = true;
                }
                g_gps[i].tex->Release();
                g_gps.erase(g_gps.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
        const unsigned seq = g_gpsSeq++;  // counted even when not kept, so the pair halves stay right
        const ULONGLONG until = g_pairIsNewVehicleUntil.load();
        if (until != 0 && g_takeoverPaused.load()) {
            g_pairIsNewVehicleUntil = 0;
            if (GetTickCount64() <= until) {
                g_seqAtVehicle = seq;
                ++g_vehicleSerial;  // TakeoverAutoTick resumes on this pair
                Logf("TAKEOVER a new cab screen pair after the vehicle's configuration: counted as a vehicle change");
            }
        }
        if (g_gps.size() >= 8) return;
        tex->AddRef();
        g_gps.push_back({tex, d, {}, seq});
        if (lostShown) {
            g_gpsSkip = std::max(0, GetSettings().gpsTakeoverPick);  // a new pair: same pick as at the start
            g_gpsManual = false;                                       // an older Ctrl+Shift+F10 pick was for the old pair
        }
        index = g_gps.size() - 1;
        if (!g_takeover) {
            // paused (auto, the mod's screen in use): only kept, for when the takeover resumes
        } else if (!g_gpsOff && !g_gpsShown) {
            if (g_gpsSkip > 0) --g_gpsSkip;
            else select = true;
        } else if (g_gpsShown && !g_gpsOff && !g_gpsManual && GetSettings().gpsTakeoverPick == 0 && seq % 2 == 1) {
            // The game makes its cab screen textures in pairs and the displays show the second one (a flipped copy of
            // the first): seen on the coaches and the ATS Kenworth W900, where the picture on the first stayed
            // invisible. The first was picked automatically, so move on to its second half as soon as it exists.
            for (const GpsCand& c : g_gps) {
                if (c.tex == g_gpsShown && c.seq + 1 == seq) select = secondHalf = true;
            }
        }
    }
    if (lostShown) {
        Logf("TAKEOVER the shown screen was released by the game (Infotainment, bus switched off/on, reload)");
    }
    if (select || lostShown) g_shownPairTick = GetTickCount64();
    if (g_gpsLogged < 16 || select) {
        ++g_gpsLogged;
        LogDesc("TAKEOVER cab screen candidate", d, false);
        Logf("TAKEOVER candidate #%zu = %p%s", index, static_cast<void*>(tex), select ? " (shown)" : "");
    }
    if (select) {
        GpsSelect(tex, secondHalf ? "second of the pair: the one the game draws"
                                  : lostShown ? "new screen after the old one was released" : "first screen");
    }
}

// A new view may reuse the address of a released one: drop it from every candidate's list.
void GpsForgetView(ID3D11ShaderResourceView* view) {
    std::lock_guard<std::mutex> lock(g_screenMx);
    for (GpsCand& c : g_gps) c.views.erase(std::remove(c.views.begin(), c.views.end(), view), c.views.end());
}

// A view of a known candidate: remember it, and swap it at once if that candidate is the one shown.
void OnGpsViewCreated(ID3D11Device* dev, ID3D11Resource* res, ID3D11ShaderResourceView* view,
                      const D3D11_SHADER_RESOURCE_VIEW_DESC* desc) {
    bool shown = false;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        for (GpsCand& c : g_gps) {
            if (c.tex != res) continue;
            c.views.push_back(view);
            shown = c.tex == g_gpsShown && g_placeholder == c.tex;
            break;
        }
    }
    if (shown) OnPlaceholderViewCreated(dev, view, desc);
}

// Ctrl+Shift+F10: next candidate -> ... -> off (stock screen) -> first candidate
void GpsCycle() {
    ID3D11Texture2D* next = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        size_t at = g_gps.size();
        for (size_t i = 0; i < g_gps.size(); ++i) {
            if (g_gps[i].tex == g_gpsShown) at = i;
        }
        if (!g_gpsShown) next = g_gps.empty() ? nullptr : g_gps[0].tex;
        else if (at + 1 < g_gps.size()) next = g_gps[at + 1].tex;
        g_gpsOff = next == nullptr;
        g_gpsManual = true;
    }
    GpsSelect(next, "Ctrl+Shift+F10");
}

bool IsModView(ID3D11ShaderResourceView* s) {
    for (int i = 0; i < kMaxMod; ++i) {
        if (g_modViews[i].load(std::memory_order_relaxed) == s) {
            return true;
        }
    }
    return false;
}

void ModViewAdd(ID3D11ShaderResourceView* s, float aspect) {
    if (IsModView(s)) return;
    for (int i = 0; i < kMaxMod; ++i) {
        ID3D11ShaderResourceView* expected = nullptr;
        g_modViewAspect[i].store(aspect);
        if (g_modViews[i].compare_exchange_strong(expected, s)) return;
    }
}

void ModViewForget(ID3D11ShaderResourceView* s) {
    for (auto& slot : g_modViews) {
        ID3D11ShaderResourceView* expected = s;
        slot.compare_exchange_strong(expected, nullptr);
    }
}

// The game made one of the mod's music placeholders: remember it (the takeover may replace g_placeholder later).
void ModPlaceholderAdd(const D3D11_TEXTURE2D_DESC& d, ID3D11Texture2D* tex) {
    std::lock_guard<std::mutex> lock(g_screenMx);
    int k = -1;
    for (int i = 0; i < kMaxMod && k < 0; ++i) {  // a free slot or one the game has let go of
        if (!g_modPlaceholder[i] || OnlyWeHold(g_modPlaceholder[i])) k = i;
    }
    if (k < 0) k = (g_modNewest + 1) % kMaxMod;
    if (g_modPlaceholder[k]) g_modPlaceholder[k]->Release();
    g_modPlaceholder[k] = tex;
    tex->AddRef();
    g_modDesc[k] = d;
    g_modNewest = k;
}

// The music page shape of a view's resource if it is one of the mod's placeholders, else a negative number.
float ModPlaceholderAspect(ID3D11Resource* res) {
    if (!res) return -1.0f;
    std::lock_guard<std::mutex> lock(g_screenMx);
    for (int k = 0; k < kMaxMod; ++k) {
        if (g_modPlaceholder[k] && res == g_modPlaceholder[k]) return PlaceholderAspect(g_modDesc[k].Width);
    }
    return -1.0f;
}

// The mod's music page shows our picture again: our texture next to its placeholder, and its views swapped.
void ModScreenRestore() {
    ID3D11Texture2D* ph = nullptr;
    D3D11_TEXTURE2D_DESC d{};
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        if (g_modNewest >= 0 && g_modPlaceholder[g_modNewest]) {
            ph = g_modPlaceholder[g_modNewest];
            d = g_modDesc[g_modNewest];
        }
        if (ph) ph->AddRef();
    }
    if (!ph) return;
    ID3D11Device* dev = nullptr;
    ph->GetDevice(&dev);
    if (dev) {
        OnPlaceholderCreated(dev, d, ph, false);
        for (int i = 0; i < kMaxMod; ++i) {
            ID3D11ShaderResourceView* v = g_modViews[i].load();
            if (!v) continue;
            {
                std::lock_guard<std::mutex> lock(g_screenMx);
                g_placeholderAspect = g_modViewAspect[i].load();
            }
            OnPlaceholderViewCreated(dev, v, nullptr);  // the view is only a key here, never used
        }
        dev->Release();
    }
    ph->Release();
}

// gps_takeover=auto and the mod's own screen is in use (Road Trip car with the mod): give the game's cab screen back and
// let the mod path work as without the takeover, until the next vehicle change. The cab screen candidates stay known.
void TakeoverPauseForMod(const char* why, bool restoreMod) {
    if (!g_takeover.exchange(false)) return;
    g_takeoverPaused = true;
    g_pausedSerial = g_vehicleSerial.load();
    bool early = false;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        early = g_gpsSeq == g_seqAtVehicle.load();
    }
    // No cab screen made since the vehicle changed: the mod's screen drawn now may still be the old vehicle's (while the
    // new one loads), so the new vehicle's first cab screen counts as the change again.
    g_pairIsNewVehicleUntil = early ? ~0ull : 0;
    GpsSelect(nullptr, why);
    FitDisable();
    if (restoreMod) ModScreenRestore();
    Logf("TAKEOVER paused (auto): %s; it resumes on the next vehicle change%s", why,
         early ? " (or on this vehicle's first cab screen: none made yet)" : "");
}

// After a vehicle change: the takeover again, on the newest cab screen pair the new vehicle made (or the next one).
void TakeoverResume() {
    if (!g_takeoverPaused.exchange(false)) return;
    ClearSwapSrvs();  // the mod's views: its placeholder stays transparent until the mod is drawn again
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        g_screenAspect = 0.0f;
        g_gpsShown = nullptr;
        g_gpsManual = false;
        g_gpsSkip = std::max(0, GetSettings().gpsTakeoverPick);
    }
    g_takeoverSince = GetTickCount64();
    g_takeover = true;
    FitInit(GetSettings().autoFit);
    ID3D11Texture2D* pick = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        const unsigned since = g_seqAtVehicle.load();
        const GpsCand* best = nullptr;
        for (const GpsCand& c : g_gps) {
            if (c.seq < since || OnlyWeHold(c.tex)) continue;
            if (!best || (c.seq % 2 == 1 && (best->seq % 2 == 0 || c.seq > best->seq)) ||
                (best->seq % 2 == 0 && c.seq > best->seq))
                best = &c;
        }
        if (best) pick = best->tex;
    }
    Logf("TAKEOVER resumed (auto, vehicle change)%s", pick ? "" : ": CarPlay on the next cab screen the game makes");
    if (pick) GpsSelect(pick, "resumed after a vehicle change");
}

// Once a frame (Present): pause while the mod's screen is drawn, resume after a vehicle change.
void TakeoverAutoTick() {
    if (!GetSettings().gpsTakeoverAuto) return;
    if (g_takeover.load()) {
        const ULONGLONG bound = g_modBoundTick.load(std::memory_order_relaxed);
        if (bound != 0 && bound > g_takeoverSince.load()) TakeoverPauseForMod("the mod's screen is drawn", true);
    } else if (g_takeoverPaused.load() && g_vehicleSerial.load() != g_pausedSerial.load()) {
        TakeoverResume();
    }
}

// ---- GPS takeover: which displays show the picture ------------------------------------------------------------------
// Some vehicles draw two displays from the same cab screen texture: on the Volvo 9700 the centre screen AND the middle
// of the instrument cluster (where the game shows the map). Swapping the texture puts CarPlay on both. Each display is
// drawn on its own: a small quad from a vertex buffer the UI refills all the time (so its offsets change whenever the UI
// does), into the display's own render target. So a display is recognised by that render target's size and the
// viewport in it, which stay the same for a vehicle model. For a hidden display the draw hook binds the game's own view again, draws, and rebinds ours.
// [screen] gps_takeover_hide lists the hidden meshes; Ctrl+Shift+F11 cycles: all displays -> only #0 -> only #1 -> ...
// Everything here runs on the render thread (immediate context: binds, draws and Present).
struct ScreenDraw {  // where a display is drawn: render target size, viewport, clip rectangle, order in the frame
    int rtW, rtH, x, y, w, h;
    int sx, sy, sw, sh;  // scissor rectangle (all 0 = none set)
    int ord;             // n-th draw of the screen texture in this frame; -1 unless the order is needed to tell them apart
    int px0, py0, px1, py1;  // the quad's corners on the dashboard target (pixels, or -1..1 x 1000); all 0 = unknown
    bool operator==(const ScreenDraw& o) const {
        return rtW == o.rtW && rtH == o.rtH && x == o.x && y == o.y && w == o.w && h == o.h && sx == o.sx &&
               sy == o.sy && sw == o.sw && sh == o.sh && ord == o.ord && px0 == o.px0 && py0 == o.py0 && px1 == o.px1 &&
               py1 == o.py1;
    }
};
// On the Volvo 9700 both displays are drawn into the same 1024x512 target with the same viewport. If everything above
// but the order is the same while two or more draws per frame show the screen, the order in the frame is used too.
bool g_useOrder = false;
int g_frameDraws = 0;       // screen draws so far in this frame
int g_framesWithMany = 0;   // frames that drew the screen at least twice
constexpr int kMaxDraws = 8;
std::vector<ScreenDraw> g_draws;    // displays seen drawing the current screen texture, in first-seen order
ULONGLONG g_drawTick[kMaxDraws] = {};  // last time each display was drawn with the screen texture
std::atomic<ULONGLONG> g_rtTick{0};    // last time the game rendered into the shown screen texture
// [screen] gps_takeover_hide: "vehicle:display" entries apply to that vehicle only; entries without a vehicle (older
// builds) to vehicles with two or more displays only, so a one-screen car with the same phone as another (Mustang 67 and
// Crown Victoria) keeps CarPlay there.
struct HiddenEntry {
    ScreenDraw d;
    std::string vehicle;  // empty = any vehicle with 2+ displays
    size_t hash = 0;      // std::hash of vehicle
};
std::vector<HiddenEntry> g_hidden;
std::atomic<size_t> g_vehicleHash{0};  // std::hash of the current vehicle's id (lower case)
std::mutex g_vehicleMx;
std::string g_vehicleKey;              // the current vehicle's id (lower case), under g_vehicleMx
ScreenDraw g_hiddenDraw{};             // the display of the current hidden draw (render thread)
ID3D11DeviceContext* g_screenCtx = nullptr;   // the immediate context that binds the screen (no reference)
std::bitset<128> g_screenSlots;                // PS slots where we put our view instead of the game's
ID3D11ShaderResourceView* g_screenOrig[128];   // the game's view in those slots (one of g_swap, no reference)

void LoadHidden() {
    g_hidden.clear();
    const wchar_t* p = GetSettings().gpsTakeoverHide.c_str();
    while (*p) {
        ScreenDraw d{};
        std::string vehicle;
        const wchar_t* colon = wcschr(p, L':');
        const wchar_t* at = wcschr(p, L'@');
        const wchar_t* comma = wcschr(p, L',');
        if (colon && at && colon < at && (!comma || colon < comma)) {
            for (const wchar_t* c = p; c < colon; ++c) vehicle += static_cast<char>(*c < 128 ? *c : '?');
            p = colon + 1;
        }
        int used = 0;
        if (swscanf(p, L" %dx%d@%d,%d,%d,%d/s%d,%d,%d,%d/o%d/p%d,%d,%d,%d%n", &d.rtW, &d.rtH, &d.x, &d.y, &d.w, &d.h, &d.sx,
                    &d.sy, &d.sw, &d.sh, &d.ord, &d.px0, &d.py0, &d.px1, &d.py1, &used) == 15 && used > 0) {
            // Only displays known by their position: an entry without one (from older builds) would match every display
            // before the positions are in, hide them all and so stop the fit from ever measuring one.
            if (d.px1 > d.px0 && d.py1 > d.py0) g_hidden.push_back({d, vehicle, std::hash<std::string>{}(vehicle)});
            p += used;
        } else {
            ++p;
        }
        while (*p == L',' || *p == L' ') ++p;
    }
}

bool IsHidden(const ScreenDraw& d) {
    const size_t veh = g_vehicleHash.load(std::memory_order_relaxed);
    for (const HiddenEntry& e : g_hidden) {
        if (!(e.d == d)) continue;
        if (e.vehicle.empty() ? g_draws.size() >= 2 : e.hash == veh) return true;
    }
    return false;
}

void SaveHidden() {
    std::wstring v;
    for (const HiddenEntry& e : g_hidden) {
        const ScreenDraw& d = e.d;
        if (!(d.px1 > d.px0 && d.py1 > d.py0)) continue;  // see LoadHidden
        wchar_t one[128];
        swprintf(one, 128, L"%dx%d@%d,%d,%d,%d/s%d,%d,%d,%d/o%d/p%d,%d,%d,%d", d.rtW, d.rtH, d.x, d.y, d.w, d.h, d.sx, d.sy,
                 d.sw, d.sh, d.ord, d.px0, d.py0, d.px1, d.py1);
        if (!v.empty()) v += L",";
        if (!e.vehicle.empty()) {
            for (char c : e.vehicle) v += static_cast<wchar_t>(c);
            v += L":";
        }
        v += one;
    }
    WritePrivateProfileStringW(L"screen", L"gps_takeover_hide", v.c_str(), GetSettings().ini.c_str());
}

// Called from the screen bind (HookPSSetSRV) on the immediate context: remember where our view went.
void NoteScreenSlots(ID3D11DeviceContext* ctx, UINT start, UINT n, ID3D11ShaderResourceView* const* game, const bool* isScreen) {
    if (g_screenCtx != ctx) {
        if (ctx->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE) return;
        g_screenCtx = ctx;
        g_screenSlots.reset();
    }
    for (UINT i = 0; i < n && start + i < 128; ++i) {
        g_screenSlots.set(start + i, isScreen[i]);
        if (isScreen[i]) g_screenOrig[start + i] = game[i];
    }
}

// ---- where each display quad sits ------------------------------------------------------------------------------------
// Once the fit has worked out the quad's vertex layout, the corners of every screen draw are copied into small staging
// buffers and read kRing frames later (never waiting for the GPU). Draw number k of a frame is then known to be the quad
// at that position, so a display keeps its identity whatever else is shown (cluster mode, infotainment page).
constexpr int kRing = 4, kOrds = 4;
ID3D11Buffer* g_posStage[kRing][kOrds] = {};
bool g_posPending[kRing][kOrds] = {};
int g_posFrame = 0;
struct OrdPos {
    bool ok = false;
    int x0, y0, x1, y1;
};
OrdPos g_ordPos[kOrds];
// What a copy was taken from: a position is only used for a draw into a target of the same size and viewport, so the
// position of one display (or of the previous vehicle's) never names another one. On the Actros after the FH the first
// draw (a 512x256 target) took the FH's 1280x720 dashboard position and was listed as a display that does not exist.
struct PosKey {
    int rtW = 0, rtH = 0, w = 0, h = 0;
    bool operator==(const PosKey& o) const { return rtW == o.rtW && rtH == o.rtH && w == o.w && h == o.h; }
};
PosKey g_posKey[kRing][kOrds];
PosKey g_ordKey[kOrds];
unsigned g_posSerial = 0;   // the vehicle (g_vehicleSerial) the positions in g_ordPos were read for
unsigned g_swapSerial = 0;  // ... and the vehicle when the screen texture last changed hands
int g_posMismatchLogged = 0;
ID3D11Buffer* g_quadIb = nullptr;  // the index buffer + start the quads come from, and the first corner's index there
UINT g_quadIbStart = ~0u;
uint32_t g_quadMinIndex = 0;
bool g_quadIbOk = false;
bool g_posResolved = false;     // the current draw's display is known by its position
bool g_isScreenDraw = false;    // the current draw shows the screen texture (set by ScreenDrawHidden)

// Overlays: the game draws its own UI on top of the display (Volvo: search and zoom buttons, Scania: speed limit sign).
// On the music and trip pages those draws are skipped: every quad batch drawn after the CarPlay display into the same
// render target has its corners read back like the displays (kRing frames late); one that lies inside the display is
// not drawn. The map page keeps them (they belong to the map).
constexpr int kOverlays = 24, kOverlayQuads = 64;
ID3D11Buffer* g_ovStage[kRing][kOverlays] = {};
bool g_ovPending[kRing][kOverlays] = {};
UINT g_ovVerts[kRing][kOverlays] = {};
OrdPos g_ovPos[kOverlays];
int g_overlayOrd = 0;
bool g_carplayRectOk = false;           // the CarPlay display was drawn in this frame, at g_carplayRect
OrdPos g_carplayRect;
void* g_curRt = nullptr;                // render target bound now (resource pointer, no reference)
void* g_carplayRt = nullptr;            // ... when the CarPlay display was drawn
int g_overlaysHidden = 0;               // for the log
bool g_carplayDrawn = false;            // a display showing CarPlay was drawn in this frame
bool g_displayDrawn = false;            // the only display (one-screen vehicle) was drawn in this frame, whatever it shows
std::atomic<int> g_vehicleDisplays{0};  // most displays seen at once since the vehicle changed
std::atomic<bool> g_phoneOnly{false};   // one display, drawn into a portrait target: a phone mount (Mustang, Charger)
ScreenDraw g_singleDraw{};              // that one display (kept when the game swaps its screen texture)
bool g_dashBound = false;               // the CarPlay display's render target was bound in this frame
std::unordered_map<UINT, uint32_t> g_minIndex;  // first vertex index of the quad batch at each start (g_quadIb)
ID3D11Buffer* g_minIndexIb = nullptr;
bool g_overlayWhyLogged = false;
bool g_fitResetDone = false;    // the fit was restarted once the displays could be told apart

void CopyQuadCorners(ID3D11DeviceContext* ctx, int ord, UINT start, INT base, const QuadLayout& ql, const PosKey& key) {
    if (ord >= kOrds) return;
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
    UINT ibOff = 0;
    ctx->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);
    if (ib && (ib != g_quadIb || start != g_quadIbStart)) {  // index buffer of the quads: read once (a static pattern)
        g_quadIb = ib;
        g_quadIbStart = start;
        g_quadIbOk = false;
        const UINT isz = ibFmt == DXGI_FORMAT_R16_UINT ? 2 : ibFmt == DXGI_FORMAT_R32_UINT ? 4 : 0;
        std::vector<uint8_t> bytes;
        if (isz && FitReadBuffer(ctx, ib, ibOff + start * isz, 6 * isz, bytes)) {
            uint32_t mn = ~0u;
            for (int i = 0; i < 6; ++i) {
                uint32_t v = 0;
                memcpy(&v, &bytes[static_cast<size_t>(i) * isz], isz);
                mn = std::min(mn, v);
            }
            g_quadMinIndex = mn;
            g_quadIbOk = true;
        }
    }
    if (ib) ib->Release();
    if (!g_quadIbOk) return;
    ID3D11Buffer* vb = nullptr;
    UINT stride = 0, offset = 0;
    ctx->IAGetVertexBuffers(0, 1, &vb, &stride, &offset);
    if (!vb) return;
    if (stride == ql.stride) {
        ID3D11Buffer*& stage = g_posStage[g_posFrame][ord];
        if (!stage) {
            ID3D11Device* dev = nullptr;
            ctx->GetDevice(&dev);
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = 4 * 64;
            bd.Usage = D3D11_USAGE_STAGING;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (dev) {
                dev->CreateBuffer(&bd, nullptr, &stage);
                dev->Release();
            }
        }
        D3D11_BUFFER_DESC vd{};
        vb->GetDesc(&vd);
        const int64_t first = static_cast<int64_t>(offset) + (static_cast<int64_t>(base) + g_quadMinIndex) * stride;
        if (stage && first >= 0 && first + 4 * stride <= vd.ByteWidth) {
            D3D11_BOX box{static_cast<UINT>(first), 0, 0, static_cast<UINT>(first) + 4 * stride, 1, 1};
            ctx->CopySubresourceRegion(stage, 0, 0, 0, 0, vb, 0, &box);
            g_posPending[g_posFrame][ord] = true;
            g_posKey[g_posFrame][ord] = key;
        }
    }
    vb->Release();
}

// Once per frame (Present): read the oldest copies, then move on to the next ring slot.
void ReadQuadCorners(ID3D11DeviceContext* ctx, const QuadLayout& ql) {
    const int slot = (g_posFrame + 1) % kRing;  // written kRing-1 frames ago
    for (int k = 0; k < kOrds; ++k) {
        if (!g_posPending[slot][k] || !g_posStage[slot][k]) continue;
        D3D11_MAPPED_SUBRESOURCE m{};
        HRESULT hr = ctx->Map(g_posStage[slot][k], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;  // try again next time round
        g_posPending[slot][k] = false;
        if (FAILED(hr)) continue;
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (int i = 0; i < 4; ++i) {
            float xy[2];
            memcpy(xy, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(i) * ql.stride + ql.posOffset, 8);
            x0 = std::min(x0, static_cast<double>(xy[0]));
            x1 = std::max(x1, static_cast<double>(xy[0]));
            y0 = std::min(y0, static_cast<double>(xy[1]));
            y1 = std::max(y1, static_cast<double>(xy[1]));
        }
        ctx->Unmap(g_posStage[slot][k], 0);
        const double sc = ql.ndc ? 1000.0 : 1.0;
        if (std::isfinite(x0 + x1 + y0 + y1) && std::fabs(x0) < 1e5 && std::fabs(y1) < 1e5) {
            g_ordPos[k] = OrdPos{true, static_cast<int>(std::lround(x0 * sc)), static_cast<int>(std::lround(y0 * sc)),
                                 static_cast<int>(std::lround(x1 * sc)), static_cast<int>(std::lround(y1 * sc))};
            g_ordKey[k] = g_posKey[slot][k];
        }
    }
    for (int k = 0; k < kOverlays; ++k) {
        if (!g_ovPending[slot][k] || !g_ovStage[slot][k]) continue;
        D3D11_MAPPED_SUBRESOURCE m{};
        HRESULT hr = ctx->Map(g_ovStage[slot][k], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
        g_ovPending[slot][k] = false;
        if (FAILED(hr)) continue;
        double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
        for (UINT i = 0; i < g_ovVerts[slot][k]; ++i) {
            float xy[2];
            memcpy(xy, static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(i) * ql.stride + ql.posOffset, 8);
            x0 = std::min(x0, static_cast<double>(xy[0]));
            x1 = std::max(x1, static_cast<double>(xy[0]));
            y0 = std::min(y0, static_cast<double>(xy[1]));
            y1 = std::max(y1, static_cast<double>(xy[1]));
        }
        ctx->Unmap(g_ovStage[slot][k], 0);
        const double sc = ql.ndc ? 1000.0 : 1.0;
        g_ovPos[k] = OrdPos{std::isfinite(x0 + x1 + y0 + y1) && std::fabs(x0) < 1e5 && std::fabs(y1) < 1e5,
                            static_cast<int>(std::lround(x0 * sc)), static_cast<int>(std::lround(y0 * sc)),
                            static_cast<int>(std::lround(x1 * sc)), static_cast<int>(std::lround(y1 * sc))};
    }
    g_posFrame = (g_posFrame + 1) % kRing;
}

// Another vehicle: every position read so far (and every copy still on its way back) belongs to the old one.
void ForgetQuadPositions() {
    for (int r = 0; r < kRing; ++r) {
        for (bool& p : g_posPending[r]) p = false;
        for (bool& p : g_ovPending[r]) p = false;
    }
    for (OrdPos& p : g_ordPos) p.ok = false;
    for (OrdPos& p : g_ovPos) p.ok = false;
    g_posMismatchLogged = 0;
}

// True if this draw is the game's own UI on top of the CarPlay display and should be skipped (music / trip page).
bool OverlayHidden(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base) {
    if (PassThroughForCamera()) return false;  // reversing: the game's screen and all its overlays (camera) show as is
    if (g_page.load(std::memory_order_relaxed) == kPageMap || !g_carplayRectOk || ctx != g_screenCtx) return false;
    if (g_curRt != g_carplayRt) return false;  // another render target: not on the display
    if (count == 0 || count % 6 != 0 || count > 6 * kOverlayQuads) return false;
    const QuadLayout ql = FitQuadLayout();
    if (!ql.ok) return false;
    ID3D11Buffer* ib = nullptr;
    DXGI_FORMAT ibFmt = DXGI_FORMAT_UNKNOWN;
    UINT ibOff = 0;
    ctx->IAGetIndexBuffer(&ib, &ibFmt, &ibOff);
    if (!ib) return false;
    // First vertex of this batch: read once per start index from the (static) quad index buffer, then cached.
    if (ib != g_minIndexIb) {
        g_minIndexIb = ib;
        g_minIndex.clear();
    }
    uint32_t minIdx = 0;
    auto mi = g_minIndex.find(start);
    if (mi != g_minIndex.end()) {
        minIdx = mi->second;
    } else if (g_minIndex.size() < 256) {
        const UINT isz = ibFmt == DXGI_FORMAT_R16_UINT ? 2 : ibFmt == DXGI_FORMAT_R32_UINT ? 4 : 0;
        std::vector<uint8_t> bytes;
        uint32_t mn = ~0u, mx = 0;
        if (isz && FitReadBuffer(ctx, ib, ibOff + start * isz, count * isz, bytes)) {
            for (UINT i = 0; i < count; ++i) {
                uint32_t v = 0;
                memcpy(&v, &bytes[static_cast<size_t>(i) * isz], isz);
                mn = std::min(mn, v);
                mx = std::max(mx, v);
            }
        }
        // Only plain quad batches: count/6 quads use exactly count/6*4 consecutive vertices.
        minIdx = (mn != ~0u && mx - mn + 1 == count / 6 * 4) ? mn : ~0u;
        g_minIndex[start] = minIdx;
    } else {
        minIdx = ~0u;
    }
    ib->Release();
    if (minIdx == ~0u) {
        if (!g_overlayWhyLogged) {
            g_overlayWhyLogged = true;
            Logf("TAKEOVER overlay check: a draw after the display is not a plain quad batch (start %u, %u indices)", start,
                 count);
        }
        return false;
    }
    const int k = g_overlayOrd++;
    if (k >= kOverlays) return false;
    ID3D11Buffer* vb = nullptr;
    UINT stride = 0, offset = 0;
    ctx->IAGetVertexBuffers(0, 1, &vb, &stride, &offset);
    if (!vb) return false;
    if (stride != ql.stride && !g_overlayWhyLogged) {
        g_overlayWhyLogged = true;
        Logf("TAKEOVER overlay check: a draw after the display has another vertex format (stride %u, display %u)", stride,
             ql.stride);
    }
    if (stride == ql.stride) {
        ID3D11Buffer*& stage = g_ovStage[g_posFrame][k];
        if (!stage) {
            ID3D11Device* dev = nullptr;
            ctx->GetDevice(&dev);
            D3D11_BUFFER_DESC bd{};
            bd.ByteWidth = kOverlayQuads * 4 * 64;
            bd.Usage = D3D11_USAGE_STAGING;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (dev) {
                dev->CreateBuffer(&bd, nullptr, &stage);
                dev->Release();
            }
        }
        const UINT verts = count / 6 * 4;
        D3D11_BUFFER_DESC vd{};
        vb->GetDesc(&vd);
        const int64_t first = static_cast<int64_t>(offset) + (static_cast<int64_t>(base) + minIdx) * stride;
        if (stage && first >= 0 && first + static_cast<int64_t>(verts) * stride <= vd.ByteWidth) {
            D3D11_BOX box{static_cast<UINT>(first), 0, 0, static_cast<UINT>(first) + verts * stride, 1, 1};
            ctx->CopySubresourceRegion(stage, 0, 0, 0, 0, vb, 0, &box);
            g_ovPending[g_posFrame][k] = true;
            g_ovVerts[g_posFrame][k] = verts;
        }
    }
    vb->Release();
    const OrdPos& o = g_ovPos[k];
    const int m = 2;
    const bool inside = o.ok && o.x0 >= g_carplayRect.x0 - m && o.y0 >= g_carplayRect.y0 - m && o.x1 <= g_carplayRect.x1 + m &&
                        o.y1 <= g_carplayRect.y1 + m && o.x1 > o.x0 && o.y1 > o.y0;
    if (inside && g_overlaysHidden < 12) {
        ++g_overlaysHidden;
        Logf("TAKEOVER hiding the game's own UI on the display: draw %d after it at %d,%d..%d,%d", k, o.x0, o.y0, o.x1, o.y1);
    }
    return inside;
}

// ---- full-screen takeover ([screen] takeover_fullscreen) ------------------------------------------------------------
// The Road Trip cars draw the cab screen texture through a quad into a small render texture of their own (F-150:
// 1024x512) and then draw their own interface on top (Ford SYNC: side menu, top bar, tabs). Skipping those draws one by
// one (OverlayHidden) does not work there: they are not plain quads inside the display. So on the music and trip pages
// the renderer draws the page at the screen's real shape into the top-left of our texture, the size of that render
// texture, and once the game has finished drawing there for the frame (it binds another target) that corner is copied
// over the whole of it. The map page is drawn there by a small shader pass instead (FullscreenMapPass): the game's map
// fills the target and our bar goes on top. Reverse keeps the game's interface (PassThroughForCamera).
std::atomic<float> g_fsAspect{0.0f};       // shape of the current vehicle's screen UI (width / height), 0 = not listed
std::atomic<uint64_t> g_fsBestArea{0};    // the largest CarPlay display target seen for this vehicle (pixels); smaller
                                           // ones (the RAM 1500's phone next to its centre screen) are not covered
std::atomic<uint32_t> g_fsTarget{0};       // size of its CarPlay display's render texture (w << 16 | h), 0 = not seen yet
std::atomic<bool> g_fsUnsupported{false};  // that texture cannot take a copy of ours (format): the normal pages
// Render thread only:
ID3D11Texture2D* g_fsDest = nullptr;  // the display's render texture this frame (one reference, released at Present)
const void* g_fsDestKey = nullptr;    // ... as its ID3D11Resource pointer (compared with g_curRt)
bool g_fsPending = false;             // the game may still draw into g_fsDest: copy when it binds another target
bool g_fsCopied = false;              // copied in this frame (so a later bind of g_fsDest asks for another copy)
const void* g_fsCheckedKey = nullptr; // the render texture whose format was checked last ...
bool g_fsCheckedOk = false;           // ... and whether ours can be copied into it
const void* g_fsUploadedTo = nullptr; // our texture as last uploaded, and the size of the full-screen page in it
int g_fsUploadedW = 0, g_fsUploadedH = 0;  // (0 = it holds a normal page or the map)
int g_fsUploadedPage = kPageMusic;          // ... and which page that was (the map page's frame is only the bar)

bool RgbaFamily(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_TYPELESS || f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
}

// ---- full-screen map page -------------------------------------------------------------------------------------------
// A copy cannot do the map: the map is in the game's cab screen texture (g_gpsShown), the display shows only a window of
// it (maybe turned or mirrored, see the fit), and it has to fill the display's render texture. So when the full-screen
// copy would happen, one triangle covering that texture is drawn instead: it samples the game's map over the window the
// display shows (cropped to the target's shape, not stretched) and puts the renderer's full-screen map frame on top of
// it (transparent but for the now-playing bar and clock, premultiplied alpha). Only mip 0 is written, like the copy.
// The shaders are compiled at run time (d3dcompiler_47.dll, Proton ships it); without them the map page keeps the
// vehicle's interface as before. Render thread only, except g_fsMapState (read by the renderer, TakeoverFullscreen).
std::atomic<int> g_fsMapState{0};  // 0 = not tried yet, 1 = ready, -1 = not available (the map page keeps the interface)
ID3D11VertexShader* g_fsMapVs = nullptr;
ID3D11PixelShader* g_fsMapPs = nullptr;
ID3D11SamplerState* g_fsMapSampler = nullptr;
ID3D11RasterizerState* g_fsMapRs = nullptr;
ID3D11DepthStencilState* g_fsMapDss = nullptr;
ID3D11Buffer* g_fsMapCb = nullptr;
ID3D11RenderTargetView* g_fsMapRtv = nullptr;   // mip 0 of the display's render texture (the view holds a reference)
const void* g_fsMapRtvTex = nullptr;            // ... that texture
bool g_fsMapRtvSrgb = false;                    // ... the view encodes to sRGB on write
ID3D11ShaderResourceView* g_fsMapOurSrv = nullptr;  // our texture, read as stored
const void* g_fsMapOurSrvTex = nullptr;
const void* g_fsMapLoggedKey = nullptr;  // the target the pass was last logged for
float g_fsQuadW = 0.0f, g_fsQuadH = 0.0f; // size of the map's quad in the display's target (pixels), 0 = not known

// Bytes in, bytes out: the full-screen copy moves the stored bytes, and so does this pass. A view of a texture typed
// sRGB has to be sRGB itself; the shader then undoes the conversion (flags in the constant buffer).
const char kFsMapShader[] = R"(
cbuffer P : register(b0) {
    float4 mapA;   // xy: map texture coordinate at the target's top-left corner, zw: change over the target's width
    float4 mapB;   // xy: change over its height, zw: size of the target in our texture (0..1)
    float4 flags;  // x: the map view decodes sRGB, y: the target view encodes sRGB
};
Texture2D mapTex : register(t0);
Texture2D ourTex : register(t1);
SamplerState smp : register(s0);
struct V { float4 pos : SV_Position; float2 st : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
    V o;
    o.st = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.st * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float3 ToSrgb(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }
float3 ToLinear(float3 c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
float4 ps(V i) : SV_Target {
    float3 m = mapTex.SampleLevel(smp, mapA.xy + i.st.x * mapA.zw + i.st.y * mapB.xy, 0).rgb;
    if (flags.x > 0.5) m = ToSrgb(saturate(m));
    float4 o = ourTex.SampleLevel(smp, i.st * mapB.zw, 0);
    float3 c = o.rgb + m * (1.0 - o.a);
    if (flags.y > 0.5) c = ToLinear(saturate(c));
    return float4(c, 1.0);
}
)";

// Once, at the first draw of a listed vehicle's display: compile the shaders and make the fixed states.
void FullscreenMapInit(ID3D11Device* dev) {
    if (g_fsMapState.load(std::memory_order_relaxed) != 0) return;
    g_fsMapState.store(-1, std::memory_order_relaxed);  // until everything below worked
    HMODULE lib = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = lib ? reinterpret_cast<pD3DCompile>(GetProcAddress(lib, "D3DCompile")) : nullptr;
    if (!compile) {
        Logf("TAKEOVER fullscreen map: D3DCompile not available (d3dcompiler_47.dll %s), the map page keeps the vehicle's "
             "interface", lib ? "has no D3DCompile" : "not found");
        return;
    }
    ID3DBlob *vsCode = nullptr, *psCode = nullptr, *err = nullptr;
    HRESULT hr = compile(kFsMapShader, sizeof kFsMapShader - 1, "fsmap", nullptr, nullptr, "vs", "vs_4_0", 0, 0, &vsCode, &err);
    if (SUCCEEDED(hr)) {
        if (err) err->Release();
        err = nullptr;
        hr = compile(kFsMapShader, sizeof kFsMapShader - 1, "fsmap", nullptr, nullptr, "ps", "ps_4_0", 0, 0, &psCode, &err);
    }
    if (FAILED(hr) || !vsCode || !psCode) {
        Logf("TAKEOVER fullscreen map: shader compile failed 0x%08lx: %s; the map page keeps the vehicle's interface",
             static_cast<unsigned long>(hr), err ? static_cast<const char*>(err->GetBufferPointer()) : "(no message)");
        if (err) err->Release();
        if (vsCode) vsCode->Release();
        if (psCode) psCode->Release();
        return;
    }
    if (err) err->Release();
    hr = dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &g_fsMapVs);
    if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &g_fsMapPs);
    vsCode->Release();
    psCode->Release();
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(hr)) hr = dev->CreateSamplerState(&sd, &g_fsMapSampler);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    if (SUCCEEDED(hr)) hr = dev->CreateRasterizerState(&rd, &g_fsMapRs);
    D3D11_DEPTH_STENCIL_DESC dd{};  // all off
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    if (SUCCEEDED(hr)) hr = dev->CreateDepthStencilState(&dd, &g_fsMapDss);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 3 * 16;
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (SUCCEEDED(hr)) hr = dev->CreateBuffer(&bd, nullptr, &g_fsMapCb);
    if (FAILED(hr)) {
        Logf("TAKEOVER fullscreen map: shaders compiled but the device refused them or a state (0x%08lx); the map page keeps "
             "the vehicle's interface", static_cast<unsigned long>(hr));
        return;
    }
    g_fsMapState.store(1, std::memory_order_relaxed);
    Logf("TAKEOVER fullscreen map: shaders compiled (d3dcompiler_47), the map page fills the screen once the fit is known");
}

// Everything the pass changes on the context, put back exactly as the game left it.
struct FsMapSavedState {
    static constexpr UINT kInst = 256;  // class instances: SCS does not use them, but they are kept like the rest
    ID3D11InputLayout* layout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11VertexShader* vs = nullptr;
    ID3D11ClassInstance* vsInst[kInst] = {};
    UINT vsN = kInst;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11ClassInstance* gsInst[kInst] = {};
    UINT gsN = kInst;
    ID3D11HullShader* hs = nullptr;
    ID3D11ClassInstance* hsInst[kInst] = {};
    UINT hsN = kInst;
    ID3D11DomainShader* ds = nullptr;
    ID3D11ClassInstance* dsInst[kInst] = {};
    UINT dsN = kInst;
    ID3D11PixelShader* ps = nullptr;
    ID3D11ClassInstance* psInst[kInst] = {};
    UINT psN = kInst;
    // All slots: binding the display's texture as a target unbinds its views from every slot it was read in.
    ID3D11ShaderResourceView* psSrv[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
    ID3D11SamplerState* psSampler = nullptr;
    ID3D11Buffer* psCb = nullptr;
    ID3D11RasterizerState* rs = nullptr;
    D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT vpN = 0;
    ID3D11BlendState* blend = nullptr;
    FLOAT blendFactor[4] = {};
    UINT sampleMask = 0xffffffff;
    ID3D11DepthStencilState* dss = nullptr;
    UINT stencilRef = 0;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;

    void Save(ID3D11DeviceContext* c) {
        vsN = gsN = hsN = dsN = psN = kInst;  // in: room in the arrays, out: how many are bound
        c->IAGetInputLayout(&layout);
        c->IAGetPrimitiveTopology(&topo);
        c->VSGetShader(&vs, vsInst, &vsN);
        c->GSGetShader(&gs, gsInst, &gsN);
        c->HSGetShader(&hs, hsInst, &hsN);
        c->DSGetShader(&ds, dsInst, &dsN);
        c->PSGetShader(&ps, psInst, &psN);
        c->PSGetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, psSrv);
        c->PSGetSamplers(0, 1, &psSampler);
        c->PSGetConstantBuffers(0, 1, &psCb);
        c->RSGetState(&rs);
        vpN = 0;
        c->RSGetViewports(&vpN, nullptr);  // how many are bound
        vpN = std::min<UINT>(vpN, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE);
        if (vpN) c->RSGetViewports(&vpN, vp);
        c->OMGetBlendState(&blend, blendFactor, &sampleMask);
        c->OMGetDepthStencilState(&dss, &stencilRef);
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
    }
    // Targets first: the game's own target may be a texture the pass read (its view is then unbound), and the views
    // restored next may read the display's texture, which is no longer bound as a target by then.
    void Restore(ID3D11DeviceContext* c) {
        if (g_omSetRt) g_omSetRt(c, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);  // the original: no hook bookkeeping
        else c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
        c->OMSetDepthStencilState(dss, stencilRef);
        c->OMSetBlendState(blend, blendFactor, sampleMask);
        c->RSSetViewports(vpN, vpN ? vp : nullptr);
        c->RSSetState(rs);
        g_psSetSrv(c, 0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, psSrv);
        c->PSSetConstantBuffers(0, 1, &psCb);
        c->PSSetSamplers(0, 1, &psSampler);
        c->PSSetShader(ps, psN ? psInst : nullptr, psN);
        c->DSSetShader(ds, dsN ? dsInst : nullptr, dsN);
        c->HSSetShader(hs, hsN ? hsInst : nullptr, hsN);
        c->GSSetShader(gs, gsN ? gsInst : nullptr, gsN);
        c->VSSetShader(vs, vsN ? vsInst : nullptr, vsN);
        c->IASetPrimitiveTopology(topo);
        c->IASetInputLayout(layout);
    }
    void Release() {
        auto rel = [](auto*& p) {
            if (p) p->Release();
            p = nullptr;
        };
        rel(layout);
        rel(vs);
        rel(gs);
        rel(hs);
        rel(ds);
        rel(ps);
        for (UINT i = 0; i < vsN && i < kInst; ++i) rel(vsInst[i]);
        for (UINT i = 0; i < gsN && i < kInst; ++i) rel(gsInst[i]);
        for (UINT i = 0; i < hsN && i < kInst; ++i) rel(hsInst[i]);
        for (UINT i = 0; i < dsN && i < kInst; ++i) rel(dsInst[i]);
        for (UINT i = 0; i < psN && i < kInst; ++i) rel(psInst[i]);
        for (auto*& s : psSrv) rel(s);
        rel(psSampler);
        rel(psCb);
        rel(rs);
        rel(blend);
        rel(dss);
        for (auto*& r : rtv) rel(r);
        rel(dsv);
    }
};
FsMapSavedState g_fsMapSaved;  // (large: kept out of the stack)

// Draws the map page over the display's render texture (g_fsDest, description td). False if it could not this time.
bool FullscreenMapPass(ID3D11DeviceContext* ctx, ID3D11Texture2D* ours, const D3D11_TEXTURE2D_DESC& td) {
    if (g_fsMapState.load(std::memory_order_relaxed) != 1 || !g_psSetSrv) return false;
    const ScreenFit fit = FitGet();
    if (!fit.valid) return false;  // (the renderer goes back to the normal map page meanwhile)
    ID3D11Texture2D* game = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        game = g_gpsShown;
        if (game) game->AddRef();
    }
    if (!game) return false;
    auto giveUp = [&](const char* why, HRESULT hr) {  // lasting: back to the map page with the vehicle's interface
        Logf("TAKEOVER fullscreen map: %s (0x%08lx), the map page keeps the vehicle's interface", why,
             static_cast<unsigned long>(hr));
        g_fsMapState.store(-1, std::memory_order_relaxed);
        game->Release();
        return false;
    };
    D3D11_TEXTURE2D_DESC gd{}, od{};
    game->GetDesc(&gd);
    ours->GetDesc(&od);
    if (!RgbaFamily(gd.Format) || gd.SampleDesc.Count != 1 || !(gd.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
        td.ArraySize != 1 || !(td.BindFlags & D3D11_BIND_RENDER_TARGET))
        return giveUp("the map texture or the display's target cannot be used", E_INVALIDARG);
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) {
        game->Release();
        return false;
    }
    HRESULT hr = S_OK;
    if (g_fsMapRtvTex != g_fsDestKey || !g_fsMapRtv) {  // a new target (another vehicle): a view of its mip 0
        if (g_fsMapRtv) g_fsMapRtv->Release();
        g_fsMapRtv = nullptr;
        g_fsMapRtvTex = nullptr;
        D3D11_RENDER_TARGET_VIEW_DESC rd{};
        g_fsMapRtvSrgb = td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        rd.Format = g_fsMapRtvSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rd.Texture2D.MipSlice = 0;
        hr = dev->CreateRenderTargetView(g_fsDest, &rd, &g_fsMapRtv);
        if (SUCCEEDED(hr)) g_fsMapRtvTex = g_fsDestKey;
    }
    if (SUCCEEDED(hr) && (g_fsMapOurSrvTex != ours || !g_fsMapOurSrv)) {
        if (g_fsMapOurSrv) g_fsMapOurSrv->Release();
        g_fsMapOurSrv = nullptr;
        g_fsMapOurSrvTex = nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;  // our texture is typeless
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        hr = g_createSrv(dev, ours, &vd, &g_fsMapOurSrv);  // the original: not taken for one of the game's views
        if (SUCCEEDED(hr)) g_fsMapOurSrvTex = ours;
    }
    // The map's view is made for this pass only: a view holds a reference, and a texture only we hold is how the
    // takeover sees that the game let go of its screen (OnlyWeHold).
    ID3D11ShaderResourceView* mapSrv = nullptr;
    const bool mapSrgb = gd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    if (SUCCEEDED(hr)) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
        vd.Format = mapSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        hr = g_createSrv(dev, game, &vd, &mapSrv);
    }
    dev->Release();
    if (FAILED(hr) || !g_fsMapRtv || !g_fsMapOurSrv || !mapSrv) {
        if (mapSrv) mapSrv->Release();
        return giveUp("could not make the views", hr);
    }

    // Which part of the game's texture goes where. The fit maps its layout canvas onto the window of the texture the
    // display shows, the right way round; the canvas has the window's shape. That window, drawn as large as the target
    // with its proportions kept, overfills the target in one direction: the middle part of the canvas is used.
    // The target's pixels are not square on the real screen, but the game's quad lives in the same pixels, so the
    // quad's size there gives the proportions without knowing the screen's real shape.
    const double cw = fit.canvasW, ch = fit.canvasH;
    const bool quadKnown = g_fsQuadW > 1.0f && g_fsQuadH > 1.0f;
    const double rw = quadKnown ? td.Width / static_cast<double>(g_fsQuadW) : td.Width / cw;  // (without the quad: the
    const double rh = quadKnown ? td.Height / static_cast<double>(g_fsQuadH) : td.Height / ch; //  canvas is in its pixels)
    const double k = std::max(rw, rh);
    const double visW = cw * rw / k, visH = ch * rh / k;
    const double cx0 = (cw - visW) / 2.0, cy0 = (ch - visH) / 2.0;
    auto uvAt = [&](double s, double t, float& u, float& v) {
        const double* m = fit.canvasToTexel;
        const double x = cx0 + s * visW, y = cy0 + t * visH;
        u = static_cast<float>((m[0] * x + m[2] * y + m[4]) / kScreenWidth);
        v = static_cast<float>((m[1] * x + m[3] * y + m[5]) / kScreenHeight);
    };
    float u0, v0, u1, v1, u2, v2;
    uvAt(0, 0, u0, v0);
    uvAt(1, 0, u1, v1);
    uvAt(0, 1, u2, v2);
    const float cb[12] = {u0, v0, u1 - u0, v1 - v0, u2 - u0, v2 - v0,
                          static_cast<float>(td.Width) / static_cast<float>(od.Width),
                          static_cast<float>(td.Height) / static_cast<float>(od.Height),
                          mapSrgb ? 1.0f : 0.0f, g_fsMapRtvSrgb ? 1.0f : 0.0f, 0.0f, 0.0f};
    ctx->UpdateSubresource(g_fsMapCb, 0, nullptr, cb, 0, 0);
    if (g_fsMapLoggedKey != g_fsDestKey) {
        g_fsMapLoggedKey = g_fsDestKey;
        Logf("TAKEOVER fullscreen map: target %ux%u fmt %u mips %u%s | map texture %ux%u fmt %u%s | quad in the target %s "
             "%.0fx%.0f | canvas %.0fx%.0f, used %.0fx%.0f at %.0f,%.0f | texture window: top-left %.3f,%.3f top-right "
             "%.3f,%.3f bottom-left %.3f,%.3f%s",
             td.Width, td.Height, static_cast<unsigned>(td.Format), td.MipLevels, g_fsMapRtvSrgb ? " (sRGB)" : "", gd.Width,
             gd.Height, static_cast<unsigned>(gd.Format), mapSrgb ? " (sRGB)" : "", quadKnown ? "" : "not known, assumed",
             quadKnown ? g_fsQuadW : cw, quadKnown ? g_fsQuadH : ch, cw, ch, visW, visH, cx0, cy0, u0, v0, u1, v1, u2, v2,
             TakeoverFlip() ? " | second texture of its pair" : "");
    }

    g_fsMapSaved.Save(ctx);
    ID3D11RenderTargetView* rtv = g_fsMapRtv;
    if (g_omSetRt) g_omSetRt(ctx, 1, &rtv, nullptr);  // first: the map texture may be the game's target right now
    else ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ctx->OMSetDepthStencilState(g_fsMapDss, 0);
    ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    const D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(td.Width), static_cast<float>(td.Height), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(g_fsMapRs);
    ID3D11ShaderResourceView* srvs[2] = {mapSrv, g_fsMapOurSrv};
    g_psSetSrv(ctx, 0, 2, srvs);  // the original: no swap of the game's views
    ctx->PSSetSamplers(0, 1, &g_fsMapSampler);
    ctx->PSSetConstantBuffers(0, 1, &g_fsMapCb);
    ctx->IASetInputLayout(nullptr);  // the vertices come from SV_VertexID
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_fsMapVs, nullptr, 0);
    ctx->GSSetShader(nullptr, nullptr, 0);
    ctx->HSSetShader(nullptr, nullptr, 0);
    ctx->DSSetShader(nullptr, nullptr, 0);
    ctx->PSSetShader(g_fsMapPs, nullptr, 0);
    ctx->Draw(3, 0);  // not hooked (only the indexed draws are)
    g_fsMapSaved.Restore(ctx);
    g_fsMapSaved.Release();
    mapSrv->Release();
    game->Release();
    return true;
}

// The game draws into the display's render texture now and then moves on: copy the full-screen page over it (the map
// page: draw it there, FullscreenMapPass).
void FullscreenCopy(ID3D11DeviceContext* ctx) {
    g_fsPending = false;
    if (!g_fsDest || PassThroughForCamera() || !g_takeover.load(std::memory_order_relaxed)) return;
    const bool map = g_page.load(std::memory_order_relaxed) == kPageMap;
    ID3D11Texture2D* ours = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        ours = g_ourTex;
        if (ours) ours->AddRef();
    }
    if (!ours) return;
    D3D11_TEXTURE2D_DESC td{};
    g_fsDest->GetDesc(&td);
    // Only what the renderer drew for exactly this target: a normal page or the map would come out as a cut-off corner.
    // The page must be the one shown, too: for a moment after a page change our texture still holds the previous one
    // (the map's frame copied as it is would be a black screen with the bar, a music page drawn as the map would hide it).
    if (ours == g_fsUploadedTo && g_fsUploadedW == static_cast<int>(td.Width) && g_fsUploadedH == static_cast<int>(td.Height) &&
        (g_fsUploadedPage == kPageMap) == map) {
        if (map) {
            if (FullscreenMapPass(ctx, ours, td)) {
                g_fsCopied = true;
                static bool logged = false;
                if (!logged) {
                    logged = true;
                    Logf("TAKEOVER fullscreen map: first map page drawn over the display's target (%ux%u)", td.Width, td.Height);
                }
            }
            ours->Release();
            return;
        }
        D3D11_BOX box{0, 0, 0, td.Width, td.Height, 1};
        ctx->CopySubresourceRegion(g_fsDest, 0, 0, 0, 0, ours, 0, &box);
        g_fsCopied = true;
        static bool logged = false;
        if (!logged) {
            logged = true;
            Logf("TAKEOVER fullscreen: first copy of the page over the display's target (%ux%u)", td.Width, td.Height);
        }
    }
    ours->Release();
}

// The CarPlay display was drawn (ScreenDrawHidden, not hidden): note its render texture and, if our texture holds the
// full-screen page for it, copy that over once the game is done there.
void FullscreenArm(ID3D11DeviceContext* ctx) {
    if (g_fsAspect.load(std::memory_order_relaxed) <= 0.0f) return;
    ID3D11RenderTargetView* rtv = nullptr;
    ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return;
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    if (r) r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t));
    const void* key = r;  // the same pointer g_curRt holds for this target
    if (r) r->Release();
    if (!t) return;
    D3D11_TEXTURE2D_DESC td{};
    t->GetDesc(&td);
    const uint32_t size = td.Width << 16 | (td.Height & 0xffff);
    const uint64_t area = static_cast<uint64_t>(td.Width) * td.Height;
    if (area < g_fsBestArea.load(std::memory_order_relaxed)) {  // a second, smaller display: only the main one is covered
        t->Release();
        return;
    }
    g_fsBestArea.store(area, std::memory_order_relaxed);
    if (g_fsTarget.exchange(size, std::memory_order_relaxed) != size || key != g_fsCheckedKey) {
        D3D11_TEXTURE2D_DESC od{};
        {
            std::lock_guard<std::mutex> lock(g_screenMx);
            if (g_ourTex) g_ourTex->GetDesc(&od);
        }
        if (od.Width == 0) {  // (our texture is being replaced: check on the next draw)
            g_fsTarget.store(0, std::memory_order_relaxed);
            t->Release();
            return;
        }
        g_fsCheckedKey = key;
        const bool fits = td.Width <= od.Width && td.Height <= od.Height;
        g_fsCheckedOk = RgbaFamily(td.Format) && RgbaFamily(od.Format) && td.SampleDesc.Count == 1 &&
                        od.SampleDesc.Count == 1 && td.Usage == D3D11_USAGE_DEFAULT && fits;
        Logf("TAKEOVER fullscreen: display target %ux%u fmt %u samples %u mips %u usage %u bind 0x%x, ours %ux%u fmt %u: %s",
             td.Width, td.Height, static_cast<unsigned>(td.Format), td.SampleDesc.Count, td.MipLevels,
             static_cast<unsigned>(td.Usage), td.BindFlags, od.Width, od.Height, static_cast<unsigned>(od.Format),
             g_fsCheckedOk ? "the pages cover it" : !fits ? "larger than ours, not covered" : "format not supported, not covered");
    }
    g_fsUnsupported.store(!g_fsCheckedOk, std::memory_order_relaxed);
    if (!g_fsCheckedOk) {
        t->Release();
        return;
    }
    if (g_fsMapState.load(std::memory_order_relaxed) == 0) {
        ID3D11Device* dev = nullptr;
        ctx->GetDevice(&dev);
        if (dev) {
            FullscreenMapInit(dev);
            dev->Release();
        }
    }
    // The map's quad in this target (ScreenDrawHidden has just read it for this draw): its proportions there.
    if (g_carplayRectOk && g_carplayRect.x1 > g_carplayRect.x0 && g_carplayRect.y1 > g_carplayRect.y0) {
        const QuadLayout ql = FitQuadLayout();
        float qw = static_cast<float>(g_carplayRect.x1 - g_carplayRect.x0), qh = static_cast<float>(g_carplayRect.y1 - g_carplayRect.y0);
        if (ql.ndc) {  // -1..1 x 1000 across the viewport
            D3D11_VIEWPORT vp{};
            UINT nvp = 1;
            ctx->RSGetViewports(&nvp, &vp);
            qw = nvp ? qw / 2000.0f * vp.Width : 0.0f;
            qh = nvp ? qh / 2000.0f * vp.Height : 0.0f;
        }
        g_fsQuadW = qw;
        g_fsQuadH = qh;
    } else if (key != g_fsDestKey) {
        g_fsQuadW = g_fsQuadH = 0.0f;  // another target, its quad not known yet
    }
    if (g_fsDest != t) {  // first draw of the frame (or a second display target): copy into the previous one first
        if (g_fsPending) FullscreenCopy(ctx);
        if (g_fsDest) g_fsDest->Release();
        g_fsDest = t;
        g_fsDestKey = key;
        g_fsCopied = false;
    } else {
        t->Release();
    }
    g_fsPending = true;
}

// After the game binds a new render target: it left the display's target (copy now), or came back to it after the copy
// (its interface may be drawn again: copy again when it leaves).
void FullscreenOnBind(ID3D11DeviceContext* ctx) {
    if (!g_fsDest) return;
    if (g_curRt != g_fsDestKey) {
        if (g_fsPending) FullscreenCopy(ctx);
    } else if (g_fsCopied) {
        g_fsPending = true;
    }
}

// Present: a copy still pending (the target stayed bound to the end of the frame) is made now; the frame is over.
void FullscreenEndFrame(ID3D11DeviceContext* ctx) {
    if (g_fsPending && ctx) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Logf("TAKEOVER fullscreen: the display's target was still bound at Present, copied there");
        }
        FullscreenCopy(ctx);
    }
    g_fsPending = false;
    g_fsCopied = false;
    if (g_fsDest) g_fsDest->Release();
    g_fsDest = nullptr;
    g_fsDestKey = nullptr;
}

// True if this draw shows the screen on a display that keeps the game's picture.
bool ScreenDrawHidden(ID3D11DeviceContext* ctx, UINT start, INT base) {
    if (PassThroughForCamera()) return false;  // reversing: nothing of ours is bound, so nothing to swap back
    g_isScreenDraw = false;
    if (!g_takeover.load(std::memory_order_relaxed)) return false;  // (auto mode after the mod loaded)
    if (ctx != g_screenCtx || g_screenSlots.none()) return false;
    g_isScreenDraw = true;
    {
        // Positions are kept while the vehicle stays (the game swaps the texture on Infotainment / power on some trucks,
        // and the displays stay where they are). After a vehicle change they are read again: once at its first screen
        // draw, and once more when the texture first changes hands after it (the old vehicle may still have been drawn
        // in between, e.g. Scania -> FH when the takeover resumed and read the Scania's last copy).
        const unsigned veh = g_vehicleSerial.load(std::memory_order_relaxed);
        bool forget = g_posSerial != veh;
        if (g_drawsReset.exchange(false)) {
            g_draws.clear();
            forget = forget || g_swapSerial != veh;
            g_swapSerial = veh;
        }
        if (forget) {
            g_posSerial = veh;
            g_draws.clear();
            ForgetQuadPositions();
            Logf("TAKEOVER vehicle change #%u: display positions forgotten, the displays are listed again once theirs are read",
                 veh);
        }
    }
    ScreenDraw d{};
    {
        ID3D11RenderTargetView* rtv = nullptr;
        ctx->OMGetRenderTargets(1, &rtv, nullptr);
        if (rtv) {
            ID3D11Resource* r = nullptr;
            rtv->GetResource(&r);
            ID3D11Texture2D* t = nullptr;
            if (r && SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t))) && t) {
                D3D11_TEXTURE2D_DESC td{};
                t->GetDesc(&td);
                d.rtW = static_cast<int>(td.Width);
                d.rtH = static_cast<int>(td.Height);
                t->Release();
            }
            if (r) r->Release();
            rtv->Release();
        }
        D3D11_VIEWPORT vp{};
        UINT nvp = 1;
        ctx->RSGetViewports(&nvp, &vp);
        if (nvp) {
            d.x = static_cast<int>(vp.TopLeftX + 0.5f);
            d.y = static_cast<int>(vp.TopLeftY + 0.5f);
            d.w = static_cast<int>(vp.Width + 0.5f);
            d.h = static_cast<int>(vp.Height + 0.5f);
        }
        D3D11_RECT sc{};
        UINT nsc = 1;
        ctx->RSGetScissorRects(&nsc, &sc);
        if (nsc) {
            d.sx = sc.left;
            d.sy = sc.top;
            d.sw = sc.right - sc.left;
            d.sh = sc.bottom - sc.top;
        }
    }
    const int ord = g_frameDraws++;
    const QuadLayout ql = FitQuadLayout();
    if (ql.ok) {  // known by position (see above); until its position is in, a draw is left alone and not listed
        const PosKey key{d.rtW, d.rtH, d.w, d.h};
        CopyQuadCorners(ctx, ord, start, base, ql, key);
        g_posResolved = ord < kOrds && g_ordPos[ord].ok && g_ordKey[ord] == key;
        if (!g_posResolved) {
            if (ord < kOrds && g_ordPos[ord].ok && g_posMismatchLogged < 8) {
                ++g_posMismatchLogged;
                Logf("TAKEOVER draw %d into %dx%d@%d,%d: the position read for it (%d,%d..%d,%d) was another display's "
                     "(%dx%d@%d,%d), waiting for its own",
                     ord, d.rtW, d.rtH, d.w, d.h, g_ordPos[ord].x0, g_ordPos[ord].y0, g_ordPos[ord].x1, g_ordPos[ord].y1,
                     g_ordKey[ord].rtW, g_ordKey[ord].rtH, g_ordKey[ord].w, g_ordKey[ord].h);
            }
            // Not hidden, so our picture is on it: page detection must not take these few frames for a blank page.
            if (ord < kOrds) {
                g_carplayDrawn = true;
                if (g_phoneOnly.load(std::memory_order_relaxed)) g_displayDrawn = true;
            }
            return false;
        }
        if (g_useOrder) {
            g_useOrder = false;
            g_draws.clear();
            Logf("TAKEOVER the displays are now told apart by their position on the dashboard");
        }
        d.ord = -1;
        d.px0 = g_ordPos[ord].x0;
        d.py0 = g_ordPos[ord].y0;
        d.px1 = g_ordPos[ord].x1;
        d.py1 = g_ordPos[ord].y1;
    } else {
        g_posResolved = true;
    }
    d.ord = ql.ok ? -1 : (g_useOrder ? ord : -1);
    if (!ql.ok && !g_useOrder && ord == 1 && g_draws.size() == 1 && ++g_framesWithMany >= 30) {
        g_useOrder = true;  // two draws per frame look the same: tell them apart by their order
        g_draws.clear();
        Logf("TAKEOVER the displays share target, viewport and clip rectangle: telling them apart by draw order");
        d.ord = ord;
    }
    if (ql.ok && d.px1 > d.px0 &&
        std::any_of(g_draws.begin(), g_draws.end(), [](const ScreenDraw& e) { return !(e.px1 > e.px0); })) {
        // Draws listed before the quad layout was known have no position: they are the same displays, listed again now
        // (the Mustang's one phone counted as two, so it was not seen as a one-screen car).
        g_draws.clear();
        Logf("TAKEOVER displays known by position now: the list starts again");
    }
    auto it = std::find(g_draws.begin(), g_draws.end(), d);
    if (it != g_draws.end()) g_drawTick[it - g_draws.begin()] = GetTickCount64();
    if (it == g_draws.end() && g_draws.size() < kMaxDraws) {
        g_drawTick[g_draws.size()] = GetTickCount64();
        g_draws.push_back(d);
        Logf("TAKEOVER display #%zu = %dx%d@%d,%d,%d,%d clip %d,%d,%d,%d order %d at %d,%d..%d,%d (%s)", g_draws.size() - 1,
             d.rtW, d.rtH, d.x, d.y, d.w, d.h, d.sx, d.sy, d.sw, d.sh, d.ord, d.px0, d.py0, d.px1, d.py1,
             IsHidden(d) ? "game picture, gps_takeover_hide" : "CarPlay");
    }
    // Hidden only once the display is known by its position (see LoadHidden).
    const bool hidden = ql.ok && d.px1 > d.px0 && !g_hidden.empty() && IsHidden(d);
    if (hidden) g_hiddenDraw = d;
    if (ql.ok && d.px1 > d.px0) {
        const int n = static_cast<int>(g_draws.size());
        if (n > g_vehicleDisplays.load(std::memory_order_relaxed)) g_vehicleDisplays.store(n, std::memory_order_relaxed);
        g_phoneOnly.store(g_vehicleDisplays.load(std::memory_order_relaxed) == 1 && d.rtH > d.rtW, std::memory_order_relaxed);
        if (g_phoneOnly.load(std::memory_order_relaxed)) {
            // Phone mount: the Infotainment button switches it between CarPlay and the game's picture (see
            // OnScreenCameBack), so the press is watched on this display whatever it shows. (One-screen trucks are
            // landscape and keep their pages: music, trip, map.)
            g_singleDraw = d;
            g_displayDrawn = true;
            g_carplayRt = g_curRt;
        }
    }
    if (!hidden) g_carplayDrawn = true;
    if (!hidden && ql.ok && d.px1 > d.px0) {  // the CarPlay display: overlays drawn after it inside this rectangle go
        g_carplayRectOk = true;
        g_carplayDrawn = true;
        g_carplayRect = OrdPos{true, d.px0, d.py0, d.px1, d.py1};
        g_carplayRt = g_curRt;
        g_overlayOrd = 0;
    }
    if (hidden && ql.ok && !g_fitResetDone) {  // the fit may have measured the other display before they were told apart
        g_fitResetDone = true;
        FitReset("the displays are told apart now: measure the one that shows CarPlay");
    }
    if (!hidden) FullscreenArm(ctx);
    return hidden;
}

// Bind the game's own views (restore = true) or ours again, only into the slots that still hold the other one.
void SwapScreenSlots(ID3D11DeviceContext* ctx, bool restore) {
    ID3D11ShaderResourceView* ours = g_ourSrvAtomic.load(std::memory_order_relaxed);
    if (!ours) return;
    for (UINT s = 0; s < 128; ++s) {
        if (!g_screenSlots.test(s)) continue;
        ID3D11ShaderResourceView* game = g_screenOrig[s];
        if (!IsSwapSrv(game)) continue;  // the game let go of that view meanwhile
        ID3D11ShaderResourceView* cur = nullptr;
        ctx->PSGetShaderResources(s, 1, &cur);
        const bool expected = cur == (restore ? ours : game);
        if (cur) cur->Release();
        if (expected) g_psSetSrv(ctx, s, 1, restore ? &game : &ours);
    }
}

// A display that shows the game's own picture (phone mounts, the second screen of two) gets the now-playing strip along
// the bottom of the area the game draws it into, pasted into that display's render texture right after the game drew its
// picture there. (Its own UI drawn afterwards, such as a status bar, stays on top.)
void ToRgba(const uint8_t* src, uint8_t* dst, size_t pixels);  // below

void PasteStrip(ID3D11DeviceContext* ctx) {
    const ScreenDraw& d = g_hiddenDraw;
    int x0 = d.x, y0 = d.y, x1 = d.x + d.w, y1 = d.y + d.h;
    if (d.sw > 0 && d.sh > 0) {  // clipped to the scissor rectangle
        x0 = std::max(x0, d.sx);
        y0 = std::max(y0, d.sy);
        x1 = std::min(x1, d.sx + d.sw);
        y1 = std::min(y1, d.sy + d.sh);
    }
    x0 = std::max(x0, 0);
    y0 = std::max(y0, 0);
    x1 = std::min(x1, d.rtW);
    y1 = std::min(y1, d.rtH);
    const int w = x1 - x0;
    if (w < 64 || y1 - y0 < 64) return;
    const int h = std::clamp(static_cast<int>(std::lround(std::min((y1 - y0) * 0.12, w * 0.22))), 20, 96);
    std::shared_ptr<const std::vector<uint8_t>> px;
    if (!EtaStripGet(w, h, px) || !px || px->size() != static_cast<size_t>(w) * h * 4) return;
    ID3D11RenderTargetView* rtv = nullptr;
    ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return;
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    rtv->Release();
    ID3D11Texture2D* t = nullptr;
    if (r) r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&t));
    if (r) r->Release();
    if (!t) return;
    D3D11_TEXTURE2D_DESC td{};
    t->GetDesc(&td);
    const bool bgra = td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                      td.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS;
    const bool rgba = td.Format == DXGI_FORMAT_R8G8B8A8_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                      td.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
    static int logged = 0;
    if (logged < 4) {
        ++logged;
        Logf("TAKEOVER strip on the game's picture: target %ux%u fmt %u samples %u, strip %dx%d at %d,%d%s", td.Width,
             td.Height, static_cast<unsigned>(td.Format), td.SampleDesc.Count, w, h, x0, y1 - h,
             (bgra || rgba) && td.SampleDesc.Count == 1 ? "" : " (format not supported: no strip)");
    }
    if ((bgra || rgba) && td.SampleDesc.Count == 1 && static_cast<UINT>(x1) <= td.Width && static_cast<UINT>(y1) <= td.Height) {
        const uint8_t* src = px->data();
        static std::vector<uint8_t> swz;
        static const void* swzOf = nullptr;
        if (rgba) {
            if (swzOf != px.get() || swz.size() != px->size()) {
                swz.resize(px->size());
                ToRgba(px->data(), swz.data(), px->size() / 4);
                swzOf = px.get();
            }
            src = swz.data();
        }
        D3D11_BOX box{static_cast<UINT>(x0), static_cast<UINT>(y1 - h), 0, static_cast<UINT>(x1), static_cast<UINT>(y1), 1};
        ctx->UpdateSubresource(t, 0, &box, src, static_cast<UINT>(w) * 4, 0);
    }
    t->Release();
}

// Page probe (for CarPlay pages without the mod): logs when the game renders its screen texture and when each display
// draws it, so a press of the Infotainment button can be told apart from looking away from the dashboard.
void STDMETHODCALLTYPE HookOMSetRT(ID3D11DeviceContext* ctx, UINT n, ID3D11RenderTargetView* const* rtvs,
                                   ID3D11DepthStencilView* dsv) {
    ID3D11Texture2D* shown = g_gpsShown;
    if (!g_off && ctx == g_screenCtx) {
        g_curRt = nullptr;
        if (n > 0 && rtvs && rtvs[0]) {
            ID3D11Resource* r = nullptr;
            rtvs[0]->GetResource(&r);
            g_curRt = r;
            if (r) r->Release();
        }
        if (g_curRt && g_curRt == g_carplayRt) g_dashBound = true;
    }
    if (!g_off && shown && rtvs) {
        for (UINT i = 0; i < n && i < 8; ++i) {
            if (!rtvs[i]) continue;
            ID3D11Resource* r = nullptr;
            rtvs[i]->GetResource(&r);
            const bool hit = r == shown;
            if (r) r->Release();
            if (hit) {
                g_rtTick.store(GetTickCount64(), std::memory_order_relaxed);
                break;
            }
        }
    }
    g_omSetRt(ctx, n, rtvs, dsv);
    if (!g_off && ctx == g_screenCtx) FullscreenOnBind(ctx);  // after the original: the copy goes to an unbound target
}

// Infotainment button without the texture changing hands (Scania): the dashboard's render target is still in use but the
// CarPlay display is not drawn (the game shows its blank page there). Looking away or opening the big map stops the
// dashboard target as well, so that is not mistaken for a press. Blank -> CarPlay again = next page.
// Ctrl+Shift+F11 blanks it too (CarPlay moved to a display that is not drawn now, or the only one shows the game's
// picture): pressed since (or just before) the blank began, the way back is not a page change. Without this every
// second F11 press stepped the page on the FH and the Actros.
ULONGLONG g_f11Tick = 0;  // last Ctrl+Shift+F11 press (Present thread)
void PageDetect() {
    static int state = 0;  // 0 shown, 1 maybe blank, 2 blank
    static ULONGLONG since = 0;
    const ULONGLONG now = GetTickCount64();
    if (PassThroughForCamera()) {
        // Reversing: we hand the screen to the game ourselves, so "CarPlay not drawn" is not the Infotainment button.
        // Without this the way back from reverse counted as a page change (music -> trip -> map).
        state = 0;
        return;
    }
    const bool shownNow = g_phoneOnly.load(std::memory_order_relaxed) ? g_displayDrawn : g_carplayDrawn;
    const bool blankNow = g_dashBound && !shownNow;
    if (shownNow) {
        if (state == 2 && g_f11Tick != 0 && g_f11Tick + 500 >= since) {
            Logf("TAKEOVER page detect: the display was blank after Ctrl+Shift+F11, not the Infotainment button: page stays %d",
                 g_page.load());
        } else if (state == 2) {
            OnScreenCameBack(since);  // not if the power went off while it was blank
        }
        if (state != 0) Logf("TAKEOVER page detect: CarPlay display back (was %s)", state == 2 ? "blank" : "briefly gone");
        state = 0;
    } else if (blankNow) {
        if (state == 0) {
            state = 1;
            since = now;
        } else if (state == 1 && now - since > 250) {
            state = 2;
            Logf("TAKEOVER page detect: dashboard drawn without the CarPlay display = the game's blank page");
        }
    } else if (state == 1) {
        state = 0;  // nothing drawn at all: looked away / big map
    }
}

void PageProbe() {
    static unsigned last = ~0u;
    static ULONGLONG since = 0;
    const ULONGLONG now = GetTickCount64();
    unsigned state = (now - g_rtTick.load(std::memory_order_relaxed) < 300) ? 1u : 0u;
    for (size_t i = 0; i < g_draws.size(); ++i) state |= (now - g_drawTick[i] < 300 ? 1u : 0u) << (i + 1);
    if (state == last) return;
    char shown[64] = "";
    for (size_t i = 0; i < g_draws.size(); ++i) {
        char one[16];
        snprintf(one, sizeof one, " d%zu=%u", i, (state >> (i + 1)) & 1u);
        strncat(shown, one, sizeof shown - strlen(shown) - 1);
    }
    Logf("TAKEOVER probe: game renders the screen=%u, drawn on:%s (previous state %.1f s)", state & 1u,
         shown[0] ? shown : " nothing", since ? (now - since) / 1000.0 : 0.0);
    last = state;
    since = now;
}

// Ctrl+Shift+F11: CarPlay on all displays -> only display #0 -> only #1 -> ... -> all.
void GpsCycleDisplays() {
    std::string vehicle;
    {
        std::lock_guard<std::mutex> lock(g_vehicleMx);
        vehicle = g_vehicleKey;
    }
    const size_t veh = std::hash<std::string>{}(vehicle);
    auto forget = [&](const ScreenDraw& d) {  // this vehicle's entries and the old ones without a vehicle
        g_hidden.erase(std::remove_if(g_hidden.begin(), g_hidden.end(),
                                      [&](const HiddenEntry& e) { return e.d == d && (e.vehicle.empty() || e.hash == veh); }),
                       g_hidden.end());
    };
    const bool single = g_draws.size() == 1 || (g_draws.empty() && g_vehicleDisplays.load() == 1);
    if (g_draws.empty() && !single) {
        Logf("TAKEOVER Ctrl+Shift+F11: no display uses this screen yet");
        return;
    }
    if (single) {
        // One screen (phone mounts): CarPlay <-> the game's own picture with the now-playing strip.
        const ScreenDraw d = g_draws.empty() ? g_singleDraw : g_draws[0];
        const bool wasHidden = IsHidden(d);
        forget(d);
        if (!wasHidden) g_hidden.push_back({d, vehicle, veh});
        SaveHidden();
        FitReset("Ctrl+Shift+F11: the only display changes");
        Logf("TAKEOVER Ctrl+Shift+F11: the only display shows %s ('%s')",
             wasHidden ? "CarPlay" : "the game's picture with the now-playing strip", vehicle.c_str());
        return;
    }
    // Which one is alone now? -1 = all of them show CarPlay.
    int alone = -1, shown = 0;
    for (size_t i = 0; i < g_draws.size(); ++i) {
        if (!IsHidden(g_draws[i])) {
            ++shown;
            alone = static_cast<int>(i);
        }
    }
    if (shown != 1) alone = -1;
    const int next = alone + 1 >= static_cast<int>(g_draws.size()) ? -1 : alone + 1;
    for (const ScreenDraw& d : g_draws) forget(d);
    for (int i = 0; next >= 0 && i < static_cast<int>(g_draws.size()); ++i) {
        if (i != next) g_hidden.push_back({g_draws[static_cast<size_t>(i)], vehicle, veh});
    }
    SaveHidden();
    FitReset("Ctrl+Shift+F11: another display shows CarPlay");
    if (next < 0) Logf("TAKEOVER Ctrl+Shift+F11: CarPlay on all %zu displays", g_draws.size());
    else Logf("TAKEOVER Ctrl+Shift+F11: CarPlay only on display #%d, the others show the game's picture", next);
}

HRESULT STDMETHODCALLTYPE HookCreateTexture2D(ID3D11Device* dev, const D3D11_TEXTURE2D_DESC* desc,
                                              const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out) {
    HRESULT hr = g_createTex2D(dev, desc, init, out);
    if (g_off || !desc || !out) return hr;
    if (FAILED(hr)) {
        static std::atomic<int> failures{0};
        if (failures.fetch_add(1) < 12) {
            LogDesc("CreateTexture2D FAILED", *desc, init != nullptr);
            Logf("SCREEN   hr=0x%08lx deviceRemovedReason=%s", static_cast<unsigned long>(hr),
                 RemovedReasonName(dev->GetDeviceRemovedReason()));
        }
        return hr;
    }
    if (g_replaceTexture && *out && IsPlaceholder(desc)) {
        ModPlaceholderAdd(*desc, *out);
        // No pause here: the game also loads a mod screen it does not show (Mustang 67: CarPlay went away until the next
        // vehicle change). The takeover pauses when the mod's screen is drawn (TakeoverAutoTick).
        if (!g_takeover) OnPlaceholderCreated(dev, *desc, *out, init != nullptr);
    }
    else if (g_replaceTexture && *out && EtaIsPlaceholder(desc)) EtaOnPlaceholderCreated(dev, *desc, *out, g_createTex2D);
    else if (g_replaceTexture && *out && (g_takeover || g_takeoverPaused) && IsGpsRenderTarget(desc)) OnGpsTargetCreated(*desc, *out);
    return hr;
}

// ---- GPS takeover pages ----------------------------------------------------------------------------------------------
std::vector<uint8_t> g_barPixels;  // map page: the now-playing bar, RGBA, rows of the bar rectangle (render thread)
std::vector<std::pair<int, int>> g_barSpans;  // per row of the bar rectangle: the painted columns [first, last) (pill)
int g_bar[4] = {0, 0, 0, 0};       // x0 y0 x1 y1 in texture pixels, empty = no bar
uint64_t g_frameNo = 0;            // counts Present calls
uint64_t g_compositeFrame = ~0ull; // frame in which the map page was last composed
std::vector<uint8_t> g_swizzle;    // BGRA -> RGBA conversion buffer

// The renderer draws BGRA; in takeover mode our texture is RGBA (the game's format family).
void ToRgba(const uint8_t* src, uint8_t* dst, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i) {
        dst[4 * i + 0] = src[4 * i + 2];
        dst[4 * i + 1] = src[4 * i + 1];
        dst[4 * i + 2] = src[4 * i + 0];
        dst[4 * i + 3] = src[4 * i + 3];
    }
}

void UploadTakeoverFrame(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const FrameView& frame) {
    // Only the bar; the map itself is copied from the game's texture at draw time. (A full-screen map page goes in whole,
    // like the other pages: FullscreenMapPass puts it over the map.)
    if (frame.page == kPageMap && frame.fsW == 0) {
        static int logged = 0;
        if (logged < 5) {
            ++logged;
            Logf("TAKEOVER map page frame: bar %d,%d..%d,%d", frame.barX0, frame.barY0, frame.barX1, frame.barY1);
        }
        g_bar[0] = frame.barX0;
        g_bar[1] = frame.barY0;
        g_bar[2] = frame.barX1;
        g_bar[3] = frame.barY1;
        g_fsUploadedW = g_fsUploadedH = 0;  // the map goes into our texture at draw time (ComposeMapPage)
        const int w = g_bar[2] - g_bar[0], h = g_bar[3] - g_bar[1];
        if (w <= 0 || h <= 0) {
            g_barPixels.clear();
            return;
        }
        g_barPixels.resize(static_cast<size_t>(w) * h * 4);
        g_barSpans.assign(static_cast<size_t>(h), {0, 0});
        for (int y = 0; y < h; ++y) {
            uint8_t* row = &g_barPixels[static_cast<size_t>(y) * w * 4];
            ToRgba(frame.data + static_cast<size_t>(g_bar[1] + y) * frame.pitch + static_cast<size_t>(g_bar[0]) * 4, row,
                   static_cast<size_t>(w));
            // The frame is transparent around the rounded bar: only its painted pixels go onto the map, as opaque ones.
            int first = -1, last = -1;
            for (int x = 0; x < w; ++x) {
                if (row[4 * x + 3] >= 128) {
                    if (first < 0) first = x;
                    last = x;
                }
                row[4 * x + 3] = 255;
            }
            if (first >= 0) g_barSpans[static_cast<size_t>(y)] = {first, last + 1};
        }
        return;
    }
    g_barPixels.clear();
    g_swizzle.resize(static_cast<size_t>(frame.width) * frame.height * 4);
    for (uint32_t y = 0; y < frame.height; ++y) {
        ToRgba(frame.data + static_cast<size_t>(y) * frame.pitch, &g_swizzle[static_cast<size_t>(y) * frame.width * 4],
               frame.width);
    }
    ctx->UpdateSubresource(tex, 0, nullptr, g_swizzle.data(), frame.width * 4, 0);
    g_fsUploadedTo = tex;  // what the full-screen copy may take from it (FullscreenCopy)
    g_fsUploadedW = frame.fsW;
    g_fsUploadedH = frame.fsH;
    g_fsUploadedPage = frame.page;
}

// Map page: right before the display draws, our texture becomes the game's map of this frame plus the bar.
void ComposeMapPage(ID3D11DeviceContext* ctx) {
    if (g_compositeFrame == g_frameNo) return;
    // Full-screen map page: our texture holds the bar for the display's target, which gets the map from the game's
    // texture itself (FullscreenMapPass).
    if (g_fsUploadedW > 0 && g_fsUploadedPage == kPageMap) return;
    g_compositeFrame = g_frameNo;
    ID3D11Texture2D *ours = nullptr, *game = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        ours = g_ourTex;
        game = g_gpsShown;
        if (ours) ours->AddRef();
        if (game) game->AddRef();
    }
    if (ours && game) {
        D3D11_TEXTURE2D_DESC a{}, b{};
        ours->GetDesc(&a);
        game->GetDesc(&b);
        if (a.Width == b.Width && a.Height == b.Height) {
            ctx->CopyResource(ours, game);
            g_fsUploadedW = g_fsUploadedH = 0;  // no full-screen page in it any more
            const int w = g_bar[2] - g_bar[0], h = g_bar[3] - g_bar[1];
            static int logged = 0;
            if (logged < 3 || (g_frameNo % 900) == 0) {  // a few times, then every ~15 s on the map page
                ++logged;
                Logf("TAKEOVER map page: game %ux%u fmt %u -> ours fmt %u, bar %d,%d..%d,%d (%zu bytes)", b.Width, b.Height,
                     static_cast<unsigned>(b.Format), static_cast<unsigned>(a.Format), g_bar[0], g_bar[1], g_bar[2], g_bar[3],
                     g_barPixels.size());
            }
            if (w > 0 && h > 0 && g_barPixels.size() == static_cast<size_t>(w) * h * 4 &&
                g_barSpans.size() == static_cast<size_t>(h)) {
                for (int y = 0; y < h; ++y) {  // row by row: the map stays visible around the rounded corners
                    const auto [first, last] = g_barSpans[static_cast<size_t>(y)];
                    if (last <= first) continue;
                    D3D11_BOX box{static_cast<UINT>(g_bar[0] + first), static_cast<UINT>(g_bar[1] + y), 0,
                                  static_cast<UINT>(g_bar[0] + last), static_cast<UINT>(g_bar[1] + y + 1), 1};
                    ctx->UpdateSubresource(ours, 0, &box, &g_barPixels[(static_cast<size_t>(y) * w + first) * 4],
                                           static_cast<UINT>(w) * 4, 0);
                }
            }
        } else {
            static bool logged = false;
            if (!logged) {
                logged = true;
                Logf("TAKEOVER map page: our texture %ux%u differs from the game's %ux%u, no map", a.Width, a.Height,
                     b.Width, b.Height);
            }
        }
    }
    if (ours) ours->Release();
    if (game) game->Release();
}

// The Infotainment button blanked the screen (the game let go of its texture) and brought it back: next page.
void OnScreenCameBack(ULONGLONG blankSince) {
    const ULONGLONG off = EtaElectricOffTick();
    if (off != 0 && off + 1000 >= blankSince) {  // switched off while (or just before) the screen was blank
        Logf("TAKEOVER the screen came back after the power was off: page stays %d", g_page.load());
        return;
    }
    if (g_phoneOnly.load()) {  // phone mount: CarPlay <-> the game's picture, as Ctrl+Shift+F11
        Logf("TAKEOVER Infotainment on a phone mount: as Ctrl+Shift+F11");
        GpsCycleDisplays();
        return;
    }
    const int next = (g_page.load() + 1) % kPageCount;
    g_page = next;
    static const char* names[kPageCount] = {"map", "music", "trip"};
    Logf("TAKEOVER Infotainment: page %s", names[next]);
}

void UploadScreenFrame() {
    ID3D11Texture2D* tex = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_screenMx);
        tex = g_ourTex;
        if (tex) tex->AddRef();
    }
    if (!tex) return;

    ID3D11Device* dev = nullptr;
    tex->GetDevice(&dev);
    if (dev) {
        if (!g_removedLogged) {
            HRESULT reason = dev->GetDeviceRemovedReason();
            if (reason != S_OK) {
                g_removedLogged = true;
                Logf("SCREEN !!! the graphics device was removed: %s (0x%08lx) after %llu uploads", RemovedReasonName(reason),
                     static_cast<unsigned long>(reason), static_cast<unsigned long long>(g_uploadCount));
            }
        }
        ULONGLONG now = GetTickCount64();
        if (now - g_lastHeartbeat > 60000) {
            g_lastHeartbeat = now;
            Logf("SCREEN alive: %llu frames uploaded so far", static_cast<unsigned long long>(g_uploadCount));
        }
    }

    // only while the music page is on screen (bound within the last second): no 2.6 MB uploads for a hidden page
    const bool pageVisible = GetTickCount64() - g_screenBoundTick.load(std::memory_order_relaxed) < 1000;
    if (g_uploadFrames && dev && !g_removedLogged && pageVisible) {
        if (tex != g_screenUploadedTo) {
            g_screenUploadedTo = tex;
            g_screenUploaded = 0;
        }
        FrameView frame;
        if (RendererLockFrame(g_screenUploaded, &frame)) {
            ID3D11DeviceContext* ctx = nullptr;
            dev->GetImmediateContext(&ctx);
            if (ctx && g_takeover) {
                UploadTakeoverFrame(ctx, tex, frame);
                ctx->Release();
                if (g_uploadCount == 0) Logf("SCREEN first frame uploaded (%ux%u)", frame.width, frame.height);
                ++g_uploadCount;
            } else if (ctx) {
                ctx->UpdateSubresource(tex, 0, nullptr, frame.data, frame.pitch, 0);
                ctx->Release();
                if (g_uploadCount == 0) Logf("SCREEN first frame uploaded (%ux%u)", frame.width, frame.height);
                ++g_uploadCount;
            }
            g_screenUploaded = frame.version;
            RendererUnlockFrame();
        }
    }
    if (dev) dev->Release();
    tex->Release();
}

// ---------------------------------------------------------------------------------------------
// Texture finder (diagnostic).
//
// Goal: find out which texture the cabin GPS screen samples, so later milestones can swap it.
// Method: record every 2D texture the game binds for ~2.5 s, then bisect: paint half of the
// candidates magenta, the user tells us whether the GPS turned magenta, repeat.
//   Ctrl+Shift+F6  start (GPS must be visible in the cabin)
//   Ctrl+Shift+F7  "the GPS screen is magenta"
//   Ctrl+Shift+F8  "the GPS screen is NOT magenta"
//   Ctrl+Shift+F9  stop
// ---------------------------------------------------------------------------------------------
struct Cand {
    ID3D11Texture2D* tex;
    D3D11_TEXTURE2D_DESC desc;
};

enum Mode { kIdle = 0, kRecording = 1, kTinting = 2 };

std::mutex g_mx;
std::unordered_map<ID3D11ShaderResourceView*, ID3D11Texture2D*> g_srvCache;
std::unordered_map<ID3D11Texture2D*, size_t> g_seen;
std::vector<Cand> g_cands;
std::unordered_set<ID3D11Texture2D*> g_tint;
size_t g_lo = 0, g_hi = 0, g_mid = 0;
ID3D11ShaderResourceView* g_tintSrv = nullptr;
std::atomic<int> g_mode{kIdle};
ULONGLONG g_recordUntil = 0;

const char* FormatName(DXGI_FORMAT f) {
    switch (f) {
        case DXGI_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "RGBA8_SRGB";
        case DXGI_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "BGRA8_SRGB";
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return "RGBA16F";
        case DXGI_FORMAT_R11G11B10_FLOAT: return "R11G11B10F";
        case DXGI_FORMAT_BC1_UNORM: return "BC1";
        case DXGI_FORMAT_BC1_UNORM_SRGB: return "BC1_SRGB";
        case DXGI_FORMAT_BC2_UNORM: return "BC2";
        case DXGI_FORMAT_BC3_UNORM: return "BC3";
        case DXGI_FORMAT_BC3_UNORM_SRGB: return "BC3_SRGB";
        case DXGI_FORMAT_BC4_UNORM: return "BC4";
        case DXGI_FORMAT_BC5_UNORM: return "BC5";
        case DXGI_FORMAT_BC7_UNORM: return "BC7";
        case DXGI_FORMAT_BC7_UNORM_SRGB: return "BC7_SRGB";
        case DXGI_FORMAT_R8_UNORM: return "R8";
        case DXGI_FORMAT_R8G8_UNORM: return "RG8";
        case DXGI_FORMAT_R16_TYPELESS: return "R16_TYPELESS";
        case DXGI_FORMAT_R32_TYPELESS: return "R32_TYPELESS";
        case DXGI_FORMAT_R24G8_TYPELESS: return "R24G8_TYPELESS";
        default: return "?";
    }
}

void LogCand(const char* prefix, size_t index, const Cand& c) {
    const D3D11_TEXTURE2D_DESC& d = c.desc;
    Logf("%s #%zu tex=%p %ux%u fmt=%u(%s) mips=%u usage=%u bind=0x%x cpu=0x%x misc=0x%x", prefix, index,
         static_cast<void*>(c.tex), d.Width, d.Height, static_cast<unsigned>(d.Format), FormatName(d.Format),
         d.MipLevels, static_cast<unsigned>(d.Usage), d.BindFlags, d.CPUAccessFlags, d.MiscFlags);
}

ID3D11Texture2D* ResolveTexLocked(ID3D11ShaderResourceView* srv) {
    auto it = g_srvCache.find(srv);
    if (it != g_srvCache.end()) return it->second;

    ID3D11Texture2D* tex = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    srv->GetDesc(&vd);
    if (vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
        ID3D11Resource* res = nullptr;
        srv->GetResource(&res);
        if (res) {
            res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
            res->Release();
            if (tex) tex->Release();  // the SRV keeps the texture alive; we only keep a key
        }
    }
    g_srvCache[srv] = tex;
    return tex;
}

void EnsureTintSrvLocked(ID3D11DeviceContext* ctx) {
    if (g_tintSrv) return;
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) return;
    uint32_t pixels[16];
    std::fill(std::begin(pixels), std::end(pixels), 0xFFFF00FFu);  // ABGR: opaque magenta
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 4;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{pixels, 16, 0};
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &tex))) {
        // Call the original: going through the vtable would enter HookCreateSRV and re-lock g_mx.
        g_createSrv(dev, tex, nullptr, &g_tintSrv);
        tex->Release();
    }
    dev->Release();
}

void STDMETHODCALLTYPE HookPSSetSRV(ID3D11DeviceContext* ctx, UINT start, UINT n, ID3D11ShaderResourceView* const* srvsIn) {
    if (g_off || !srvsIn || n == 0 || n > 128) return g_psSetSrv(ctx, start, n, srvsIn);

    // Cabin screen: the game binds its view of the placeholder, the shader gets ours.
    ID3D11ShaderResourceView* swapped[128];
    ID3D11ShaderResourceView* const* srvs = srvsIn;
    {
        // MUSIK picture (our main texture) and ANKUNFT time (eta_screen) are swapped independently.
        ID3D11ShaderResourceView* ours = g_ourSrvAtomic.load(std::memory_order_relaxed);
        if (ours && PassThroughForCamera()) ours = nullptr;  // reversing: the game's screen (backup camera) shows
        bool any = false;
        bool isScreen[128];
        for (UINT i = 0; i < n; ++i) {
            ID3D11ShaderResourceView* s = srvsIn[i];
            const bool takeoverNow = g_takeover.load(std::memory_order_relaxed);
            if (s && takeoverNow && IsModView(s))
                g_modBoundTick.store(GetTickCount64(), std::memory_order_relaxed);  // the mod's music page is drawn
            const int slot = ours && s ? SwapSlot(s) : -1;
            isScreen[i] = slot >= 0;
            if (isScreen[i]) {
                g_screenBoundTick.store(GetTickCount64(), std::memory_order_relaxed);
                g_screenAspect.store(g_swapAspect[slot].load(std::memory_order_relaxed), std::memory_order_relaxed);
            }
            ID3D11ShaderResourceView* rep = isScreen[i] ? ours : EtaSwapFor(s);
            if (rep && !isScreen[i] && takeoverNow)
                g_modBoundTick.store(GetTickCount64(), std::memory_order_relaxed);  // a field of the mod (dock, ...)
            if (rep) {
                if (!any) {
                    memcpy(swapped, srvsIn, n * sizeof(swapped[0]));
                    any = true;
                }
                swapped[i] = rep;
            }
        }
        if (any) srvs = swapped;
        if (ours && (any || TouchHasBindings())) TouchNoteBind(ctx, start, n, isScreen);  // beta: where is the screen bound?
        if (ours && g_gpsShown && (any || g_screenSlots.any())) NoteScreenSlots(ctx, start, n, srvsIn, isScreen);
    }

    int mode = g_mode.load(std::memory_order_relaxed);
    if (mode == kIdle) return g_psSetSrv(ctx, start, n, srvs);

    ID3D11ShaderResourceView* local[128];
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(g_mx);
        if (mode == kTinting) EnsureTintSrvLocked(ctx);
        for (UINT i = 0; i < n; ++i) {
            local[i] = srvs[i];
            if (!srvs[i]) continue;
            ID3D11Texture2D* tex = ResolveTexLocked(srvs[i]);
            if (!tex) continue;
            if (mode == kRecording) {
                if (g_seen.find(tex) == g_seen.end()) {
                    D3D11_TEXTURE2D_DESC d{};
                    tex->GetDesc(&d);
                    bool plain = d.ArraySize == 1 && !(d.MiscFlags & D3D11_RESOURCE_MISC_TEXTURECUBE) &&
                                 d.SampleDesc.Count == 1 && d.Width >= 32 && d.Height >= 32;
                    g_seen[tex] = plain ? g_cands.size() : SIZE_MAX;
                    if (plain) g_cands.push_back({tex, d});
                }
            } else if (g_tintSrv && g_tint.count(tex)) {
                local[i] = g_tintSrv;
                changed = true;
            }
        }
    }
    g_psSetSrv(ctx, start, n, changed ? local : srvs);
}

HRESULT STDMETHODCALLTYPE HookCreateSRV(ID3D11Device* dev, ID3D11Resource* res,
                                        const D3D11_SHADER_RESOURCE_VIEW_DESC* desc, ID3D11ShaderResourceView** out) {
    HRESULT hr = g_createSrv(dev, res, desc, out);
    if (g_off) return hr;
    static std::atomic<int> srvFailures{0};
    if (FAILED(hr) && srvFailures.fetch_add(1) < 12) {
        Logf("SCREEN CreateShaderResourceView FAILED hr=0x%08lx deviceRemovedReason=%s", static_cast<unsigned long>(hr),
             RemovedReasonName(dev->GetDeviceRemovedReason()));
    }
    if (SUCCEEDED(hr) && out && *out) {
        // A new view may reuse the address of a released one: forget what we knew about it.
        RemoveSwapSrv(*out);
        EtaForgetView(*out);
        if (g_takeover || g_takeoverPaused) GpsForgetView(*out);
        ModViewForget(*out);
        if (EtaIsPlaceholderResource(res)) EtaOnPlaceholderViewCreated(dev, res, *out, desc, g_createSrv);
        {
            std::lock_guard<std::mutex> lock(g_mx);
            g_srvCache.erase(*out);
        }
        const float mod = ModPlaceholderAspect(res);
        bool isPlaceholder = false;
        if (res && mod < 0.0f) {
            std::lock_guard<std::mutex> lock(g_screenMx);
            isPlaceholder = res == g_placeholder;
        }
        if (mod >= 0.0f) {  // a view of the mod's music page (np, np_a<k>, ...)
            ModViewAdd(*out, mod);
            if (!g_takeover) {
                {
                    std::lock_guard<std::mutex> lock(g_screenMx);
                    g_placeholderAspect = mod;
                }
                OnPlaceholderViewCreated(dev, *out, desc);
            }
        } else if (isPlaceholder) {
            OnPlaceholderViewCreated(dev, *out, desc);
        } else if (res && (g_takeover || g_takeoverPaused)) {
            OnGpsViewCreated(dev, res, *out, desc);
        }
    }
    return hr;
}

void SelectTintRangeLocked() {
    g_tint.clear();
    for (size_t i = g_lo; i < g_mid; ++i) g_tint.insert(g_cands[i].tex);
}

void ReportStepLocked() {
    if (g_hi - g_lo <= 1) {
        Logf("FINDER ====== RESULT: texture candidate #%zu ======", g_lo);
        LogCand("FINDER result", g_lo, g_cands[g_lo]);
        size_t same = 0;
        for (const Cand& c : g_cands) {
            if (c.desc.Width == g_cands[g_lo].desc.Width && c.desc.Height == g_cands[g_lo].desc.Height &&
                c.desc.Format == g_cands[g_lo].desc.Format)
                ++same;
        }
        Logf("FINDER %zu of %zu recorded textures share this width/height/format", same, g_cands.size());
        g_mid = g_hi;
        SelectTintRangeLocked();
        MessageBeep(MB_ICONASTERISK);
        return;
    }
    g_mid = g_lo + (g_hi - g_lo) / 2;
    SelectTintRangeLocked();
    Logf("FINDER range [%zu,%zu) -> painting [%zu,%zu) magenta. F7 = GPS is magenta, F8 = not magenta", g_lo, g_hi,
         g_lo, g_mid);
    MessageBeep(MB_OK);
}

void FinishRecording() {
    std::lock_guard<std::mutex> lock(g_mx);
    if (g_mode.load() != kRecording) return;
    if (g_cands.size() < 2) {
        Logf("FINDER recorded only %zu textures - is the game rendering? Stopping.", g_cands.size());
        g_mode = kIdle;
        return;
    }
    Logf("FINDER recorded %zu candidate textures", g_cands.size());
    g_lo = 0;
    g_hi = g_cands.size();
    g_mode = kTinting;
    ReportStepLocked();
}

void FinderKey(int vk) {
    switch (vk) {
        case VK_F6: {
            std::lock_guard<std::mutex> lock(g_mx);
            g_seen.clear();
            g_cands.clear();
            g_tint.clear();
            g_recordUntil = GetTickCount64() + 2500;
            g_mode = kRecording;
            Logf("FINDER recording textures for 2.5 s - keep the GPS screen in view");
            break;
        }
        case VK_F7:
        case VK_F8: {
            std::lock_guard<std::mutex> lock(g_mx);
            if (g_mode.load() != kTinting) break;
            if (g_hi - g_lo <= 1) {
                Logf("FINDER already at a single candidate; press Ctrl+Shift+F6 to restart");
                break;
            }
            if (vk == VK_F7) g_hi = g_mid;  // GPS was painted: it is in the painted half
            else g_lo = g_mid;              // not painted: it is in the other half
            ReportStepLocked();
            break;
        }
        case VK_F9: {
            std::lock_guard<std::mutex> lock(g_mx);
            g_mode = kIdle;
            g_tint.clear();
            Logf("FINDER stopped");
            break;
        }
    }
}

bool ForegroundIsUs() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

void OnFrame(IDXGISwapChain* sc) {
    static bool down[4] = {};
    static const int keys[4] = {VK_F6, VK_F7, VK_F8, VK_F9};

    if (g_mode.load() == kRecording && GetTickCount64() >= g_recordUntil) FinishRecording();
    TakeoverAutoTick();
    FullscreenEndFrame(g_screenCtx);  // before the upload: a pending copy is of the page the flags describe
    UploadScreenFrame();
    EtaUpload();
    TouchOnPresent(sc);

    if (g_takeover) {  // Ctrl+Shift+F10: CarPlay on the next candidate screen / back to the stock GPS
        static bool f10 = false;
        bool now = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
                   (GetAsyncKeyState(VK_F10) & 0x8000) && ForegroundIsUs();
        if (now && !f10) GpsCycle();
        f10 = now;
        static bool f11 = false;  // Ctrl+Shift+F11: which displays show CarPlay (vehicles with two on one texture)
        now = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) &&
              (GetAsyncKeyState(VK_F11) & 0x8000) && ForegroundIsUs();
        if (now && !f11) {
            g_f11Tick = GetTickCount64();
            GpsCycleDisplays();
        }
        f11 = now;
        if (InputInfotainmentPressed()) {  // the player's own Infotainment binding, read from the device (input_watch.cpp)
            if (g_phoneOnly.load(std::memory_order_relaxed)) {
                // The phone's screen does not react to the button, so PageDetect cannot see it: as Ctrl+Shift+F11.
                // g_f11Tick: should the game blank the screen for it after all, that is not a second press.
                Logf("TAKEOVER Infotainment button on a phone mount: as Ctrl+Shift+F11");
                g_f11Tick = GetTickCount64();
                GpsCycleDisplays();
            } else {
                Logf("TAKEOVER Infotainment button pressed (the page follows the screen: page detection)");
            }
        }
        PageProbe();
        PageDetect();
        g_carplayDrawn = false;
        g_displayDrawn = false;
        g_dashBound = false;
        ++g_frameNo;
        g_overlayOrd = 0;
        g_carplayRectOk = false;
        g_frameDraws = 0;
        g_posResolved = true;  // draws outside the screen pass are not affected
        if (g_screenCtx) {
            const QuadLayout ql = FitQuadLayout();
            if (ql.ok) ReadQuadCorners(g_screenCtx, ql);
        }
    }

    if (!GetSettings().textureFinder) return;  // developer tool, off unless [debug] texture_finder=1
    bool chord = (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(VK_SHIFT) & 0x8000) && ForegroundIsUs();
    for (int i = 0; i < 4; ++i) {
        bool now = chord && (GetAsyncKeyState(keys[i]) & 0x8000);
        if (now && !down[i]) FinderKey(keys[i]);
        down[i] = now;
    }
}

thread_local int t_presentDepth = 0;

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* sc, UINT sync, UINT flags) {
    if (!g_off && t_presentDepth == 0) OnFrame(sc);
    ++t_presentDepth;
    HRESULT hr = g_present(sc, sync, flags);
    --t_presentDepth;
    return hr;
}

// Beta touch: the draw calls that show the screen are repeated once into a 1x1 probe target.
using DrawIndexedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, INT);
using DrawIndexedInstancedFn = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT);
DrawIndexedFn g_drawIndexed;
DrawIndexedInstancedFn g_drawIndexedInstanced;

// The display mesh is read once per screen (shape for the fit), and replayed for the mouse / orientation scan.
void STDMETHODCALLTYPE HookDrawIndexed(ID3D11DeviceContext* ctx, UINT count, UINT start, INT base) {
    if (!g_off && ScreenDrawHidden(ctx, start, base)) {  // a display that keeps the game's picture
        SwapScreenSlots(ctx, true);
        g_drawIndexed(ctx, count, start, base);
        SwapScreenSlots(ctx, false);
        PasteStrip(ctx);
        return;
    }
    if (!g_off && g_takeover) {
        if (g_isScreenDraw) {
            if (g_page.load(std::memory_order_relaxed) == kPageMap) ComposeMapPage(ctx);
        } else if (OverlayHidden(ctx, count, start, base)) {
            return;  // the game's own UI on top of the music / trip page
        }
    }
    if (!g_off) {
        if (TouchHasBindings() && FitNeedsGeometry() && g_posResolved && TouchScreenBound(ctx)) {
            FitCaptureGeometry(ctx, count, start, base);
        }
        if (TouchNeedsReplay(ctx)) TouchReplay(ctx, [&] { g_drawIndexed(ctx, count, start, base); });
    }
    g_drawIndexed(ctx, count, start, base);
}

void STDMETHODCALLTYPE HookDrawIndexedInstanced(ID3D11DeviceContext* ctx, UINT count, UINT instances, UINT start, INT base,
                                                UINT startInstance) {
    if (!g_off && ScreenDrawHidden(ctx, start, base)) {
        SwapScreenSlots(ctx, true);
        g_drawIndexedInstanced(ctx, count, instances, start, base, startInstance);
        SwapScreenSlots(ctx, false);
        PasteStrip(ctx);
        return;
    }
    if (!g_off && g_takeover) {
        if (g_isScreenDraw) {
            if (g_page.load(std::memory_order_relaxed) == kPageMap) ComposeMapPage(ctx);
        } else if (OverlayHidden(ctx, count, start, base)) {
            return;
        }
    }
    if (!g_off) {
        if (TouchHasBindings() && FitNeedsGeometry() && g_posResolved && TouchScreenBound(ctx)) {
            FitCaptureGeometry(ctx, count, start, base);
        }
        if (TouchNeedsReplay(ctx)) {
            TouchReplay(ctx, [&] { g_drawIndexedInstanced(ctx, count, instances, start, base, startInstance); });
        }
    }
    g_drawIndexedInstanced(ctx, count, instances, start, base, startInstance);
}

using CreateInputLayoutFn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_INPUT_ELEMENT_DESC*, UINT, const void*,
                                                        SIZE_T, ID3D11InputLayout**);
CreateInputLayoutFn g_createInputLayout;

HRESULT STDMETHODCALLTYPE HookCreateInputLayout(ID3D11Device* dev, const D3D11_INPUT_ELEMENT_DESC* elements, UINT count,
                                                const void* code, SIZE_T codeLen, ID3D11InputLayout** out) {
    HRESULT hr = g_createInputLayout(dev, elements, count, code, codeLen, out);
    if (SUCCEEDED(hr) && out && *out && !g_off) FitOnCreateInputLayout(*out, elements, count);  // remembered for the screen fit
    return hr;
}

HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* sc, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS* pp) {
    if (!g_off && t_presentDepth == 0) OnFrame(sc);
    ++t_presentDepth;
    HRESULT hr = g_present1(sc, sync, flags, pp);
    --t_presentDepth;
    return hr;
}

LRESULT CALLBACK DummyWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

}  // namespace

bool D3D11HooksInstall(bool replaceTexture, bool uploadFrames, bool touch) {
    g_replaceTexture = replaceTexture;
    g_uploadFrames = uploadFrames;
    g_gpsSkip = std::max(0, GetSettings().gpsTakeoverPick);
    g_takeover = GetSettings().gpsTakeover;
    LoadHidden();
    g_gpsOff = GetSettings().gpsTakeoverPick < 0;
    if (GetSettings().gpsTakeover) Logf("TAKEOVER on: CarPlay replaces the game's cab screen (start with candidate %d)", GetSettings().gpsTakeoverPick);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DummyWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"EtsNowPlayingDummy";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 16, 16, nullptr, nullptr,
                                wc.hInstance, nullptr);

    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = sd.BufferDesc.Height = 16;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    // Only the objects' method tables are needed. Some setups refuse the old blit-model swap chain on a hidden window
    // (seen with a wrapped Proton: E_FAIL, no screen features for the session), so other ways are tried too.
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &sd, &sc, &dev, &fl, &ctx);
    if (FAILED(hr)) {
        Logf("D3D11 dummy device (blit model) failed: 0x%08lx, trying the flip model", static_cast<unsigned long>(hr));
        DXGI_SWAP_CHAIN_DESC fd = sd;
        fd.BufferCount = 2;
        fd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        fd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                           &fd, &sc, &dev, &fl, &ctx);
        if (FAILED(hr)) {
            Logf("D3D11 dummy device (flip model) failed: 0x%08lx, trying device and factory apart",
                 static_cast<unsigned long>(hr));
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl,
                                   &ctx);
            if (SUCCEEDED(hr)) {
                IDXGIFactory1* factory = nullptr;
                hr = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
                if (SUCCEEDED(hr)) {
                    hr = factory->CreateSwapChain(dev, &fd, &sc);
                    if (FAILED(hr)) hr = factory->CreateSwapChain(dev, &sd, &sc);
                    factory->Release();
                }
                if (FAILED(hr)) {
                    if (ctx) ctx->Release();
                    if (dev) dev->Release();
                    ctx = nullptr;
                    dev = nullptr;
                }
            }
        }
        if (FAILED(hr)) {
            // Last way: ask DXGI for its adapters (logged, to see what the process offers) and use the first one.
            IDXGIFactory1* factory = nullptr;
            HRESULT fh = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
            Logf("D3D11 dummy device: CreateDXGIFactory1 = 0x%08lx", static_cast<unsigned long>(fh));
            IDXGIAdapter1* first = nullptr;
            for (UINT i = 0; factory && i < 8; ++i) {
                IDXGIAdapter1* a = nullptr;
                HRESULT ah = factory->EnumAdapters1(i, &a);
                if (FAILED(ah)) {
                    if (i == 0) Logf("D3D11 dummy device: no adapter (0x%08lx)", static_cast<unsigned long>(ah));
                    break;
                }
                DXGI_ADAPTER_DESC1 ad{};
                a->GetDesc1(&ad);
                Logf("D3D11 dummy device: adapter %u '%ls' vendor %04x flags %u", i, ad.Description, ad.VendorId, ad.Flags);
                if (!first) first = a;
                else a->Release();
            }
            if (first) {
                hr = D3D11CreateDevice(first, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl,
                                       &ctx);
                Logf("D3D11 dummy device on adapter 0: 0x%08lx", static_cast<unsigned long>(hr));
                if (SUCCEEDED(hr)) {
                    DXGI_SWAP_CHAIN_DESC fd = sd;
                    fd.BufferCount = 2;
                    fd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    fd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                    hr = factory->CreateSwapChain(dev, &fd, &sc);
                    if (FAILED(hr)) hr = factory->CreateSwapChain(dev, &sd, &sc);
                    Logf("D3D11 dummy swap chain on adapter 0: 0x%08lx", static_cast<unsigned long>(hr));
                    if (FAILED(hr)) {
                        ctx->Release();
                        dev->Release();
                        ctx = nullptr;
                        dev = nullptr;
                    }
                }
                first->Release();
            }
            if (factory) factory->Release();
        }
        if (SUCCEEDED(hr)) Logf("D3D11 dummy device: created the second way");
    }
    if (FAILED(hr)) {
        Logf("D3D11 dummy device failed: 0x%08lx", static_cast<unsigned long>(hr));
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    auto vt = [](void* obj) { return *reinterpret_cast<void***>(obj); };
    void* present = vt(sc)[8];
    void* createTex2D = vt(dev)[5];
    void* createSrv = vt(dev)[7];
    void* psSetSrv = vt(ctx)[8];
    void* omSetRt = vt(ctx)[33];
    void* drawIndexed = vt(ctx)[12];
    void* drawIndexedInstanced = vt(ctx)[20];
    void* createInputLayout = vt(dev)[11];
    void* present1 = nullptr;
    IDXGISwapChain1* sc1 = nullptr;
    if (SUCCEEDED(sc->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&sc1)))) {
        present1 = vt(sc1)[22];
        sc1->Release();
    }

    ctx->Release();
    dev->Release();
    sc->Release();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    bool ok = true;
    auto hook = [&](const char* name, void* target, void* detour, void** orig) {
        if (!target) return;
        MH_STATUS st = MH_CreateHook(target, detour, orig);
        if (st != MH_OK) {
            Logf("D3D11 hook %s failed: %s", name, MH_StatusToString(st));
            ok = false;
        }
    };
    hook("Present", present, reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void**>(&g_present));
    hook("Present1", present1, reinterpret_cast<void*>(&HookPresent1), reinterpret_cast<void**>(&g_present1));
    hook("CreateTexture2D", createTex2D, reinterpret_cast<void*>(&HookCreateTexture2D),
         reinterpret_cast<void**>(&g_createTex2D));
    hook("CreateShaderResourceView", createSrv, reinterpret_cast<void*>(&HookCreateSRV),
         reinterpret_cast<void**>(&g_createSrv));
    hook("PSSetShaderResources", psSetSrv, reinterpret_cast<void*>(&HookPSSetSRV),
         reinterpret_cast<void**>(&g_psSetSrv));
    if (GetSettings().gpsTakeover) {
        hook("OMSetRenderTargets", omSetRt, reinterpret_cast<void*>(&HookOMSetRT), reinterpret_cast<void**>(&g_omSetRt));
    }
    if (touch || FitEnabled() || GetSettings().gpsTakeover) {  // draw hooks cost a little on every draw call, so only when they are needed
        hook("DrawIndexed", drawIndexed, reinterpret_cast<void*>(&HookDrawIndexed), reinterpret_cast<void**>(&g_drawIndexed));
        hook("DrawIndexedInstanced", drawIndexedInstanced, reinterpret_cast<void*>(&HookDrawIndexedInstanced),
             reinterpret_cast<void**>(&g_drawIndexedInstanced));
    }
    if (FitEnabled()) {
        hook("CreateInputLayout", createInputLayout, reinterpret_cast<void*>(&HookCreateInputLayout),
             reinterpret_cast<void**>(&g_createInputLayout));
    }
    if (!ok) return false;
    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        Logf("D3D11 MH_EnableHook failed");
        return false;
    }
    TouchInit(touch, g_psSetSrv);
    Logf("D3D11 hooks installed (Present=%p Present1=%p CreateTex2D=%p CreateSRV=%p PSSetSRV=%p)", present, present1,
         createTex2D, createSrv, psSetSrv);
    return true;
}

void D3D11HooksDisable() {
    g_off = true;
    g_mode = kIdle;
}

}  // namespace ep

namespace ep {
bool TakeoverFlip() { return g_takeoverFlip.load(std::memory_order_relaxed); }
}  // namespace ep

namespace ep {
int TakeoverPage() { return g_page.load(std::memory_order_relaxed); }
}  // namespace ep

namespace ep {
bool TakeoverActive() { return g_takeover.load(std::memory_order_relaxed); }

float ScreenAspect() {
    return g_takeover.load(std::memory_order_relaxed) ? 0.0f : g_screenAspect.load(std::memory_order_relaxed);
}

void TakeoverSetVehicle(const std::string& vehicleId, const std::string& unit) {
    // A vehicle change is another model or another vehicle of the same model (its plate): the second Scania S of a
    // fleet has no CarPlay mod screen just because the first one had. The game sends the configuration again for the
    // same vehicle too (a reload, the service shop): then only a new cab screen pair made soon after counts as one,
    // for a vehicle the plate cannot tell apart.
    static std::string last;
    const std::string key = vehicleId + "\n" + unit;
    if (key != last) {
        last = key;
        g_seqAtVehicle = g_gpsSeq;
        g_pairIsNewVehicleUntil = 0;
        ++g_vehicleSerial;  // a paused takeover (auto) resumes at the next Present
        Logf("TAKEOVER vehicle change #%u: '%s' plate '%s'%s", g_vehicleSerial.load(), vehicleId.c_str(), unit.c_str(),
             g_takeoverPaused.load() ? ", the paused takeover resumes" : "");
    } else {
        g_pairIsNewVehicleUntil = GetTickCount64() + 60000;
        Logf("TAKEOVER the same vehicle's configuration again ('%s' plate '%s')%s", vehicleId.c_str(), unit.c_str(),
             g_takeoverPaused.load() ? ": a new cab screen pair within a minute resumes the paused takeover" : "");
    }
    std::string id;
    for (char ch : vehicleId) id += static_cast<char>(tolower(static_cast<unsigned char>(ch)));
    {
        std::lock_guard<std::mutex> lock(g_vehicleMx);
        g_vehicleKey = id;
    }
    if (g_vehicleHash.exchange(std::hash<std::string>{}(id)) != std::hash<std::string>{}(id)) {
        g_vehicleDisplays = 0;
        g_phoneOnly = false;
    }
    bool camera = false;
    const std::string& list = GetSettings().reverseCameraVehicles;
    for (size_t a = 0; a <= list.size() && !camera;) {
        size_t b = list.find(',', a);
        if (b == std::string::npos) b = list.size();
        std::string tok = list.substr(a, b - a);
        while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
        while (!tok.empty() && tok.back() == ' ') tok.pop_back();
        camera = !tok.empty() && id.find(tok) != std::string::npos;
        a = b + 1;
    }
    if (g_cameraVehicle.exchange(camera) != camera || camera)
        Logf("TAKEOVER vehicle '%s': %s", vehicleId.c_str(),
             camera ? "backup camera, the game's screen shows in reverse" : "no backup camera, the picture stays in reverse");
    // [screen] takeover_fullscreen: "id:WxH" entries, the id matched as a part of the vehicle id like reverse_camera.
    float aspect = 0.0f;
    const std::string& full = GetSettings().takeoverFullscreen;
    for (size_t a = 0; a <= full.size() && aspect <= 0.0f;) {
        size_t b = full.find(',', a);
        if (b == std::string::npos) b = full.size();
        std::string tok = full.substr(a, b - a);
        a = b + 1;
        const size_t colon = tok.find(':');
        if (colon == std::string::npos) continue;
        int w = 0, h = 0;
        if (sscanf(tok.c_str() + colon + 1, " %dx%d", &w, &h) != 2 || w <= 0 || h <= 0) continue;
        tok.erase(colon);
        while (!tok.empty() && tok.front() == ' ') tok.erase(tok.begin());
        while (!tok.empty() && tok.back() == ' ') tok.pop_back();
        if (!tok.empty() && id.find(tok) != std::string::npos) aspect = static_cast<float>(w) / static_cast<float>(h);
    }
    g_fsBestArea = 0;  // every vehicle: its largest display is found again
    if (g_fsAspect.exchange(aspect) != aspect) {
        g_fsTarget = 0;  // learned again from this vehicle's display (FullscreenArm)
        g_fsUnsupported = false;
        if (aspect > 0.0f) Logf("TAKEOVER vehicle '%s': full-screen pages, screen shape %.3f", vehicleId.c_str(), aspect);
    }
}

bool TakeoverFullscreen(float& aspect, int& w, int& h) {
    const float a = g_fsAspect.load(std::memory_order_relaxed);
    if (a <= 0.0f || !g_takeover.load(std::memory_order_relaxed) || g_fsUnsupported.load(std::memory_order_relaxed)) return false;
    // The map page only with the shaders that draw it, and once the fit knows which part of the game's texture is the
    // map; until then it is the game's map page with the vehicle's interface.
    if (g_page.load(std::memory_order_relaxed) == kPageMap && (g_fsMapState.load(std::memory_order_relaxed) != 1 || !FitGet().valid))
        return false;
    const uint32_t t = g_fsTarget.load(std::memory_order_relaxed);
    const int tw = static_cast<int>(t >> 16), th = static_cast<int>(t & 0xffff);
    if (tw < 64 || th < 64 || tw > static_cast<int>(kScreenWidth) || th > static_cast<int>(kScreenHeight)) return false;
    aspect = a;
    w = tw;
    h = th;
    return true;
}

void TakeoverSetReverse(bool reversing) {
    if (reversing) {
        if (!g_reverse.exchange(true) && g_cameraVehicle.load())
            Logf("TAKEOVER reverse gear: the game's screen (park camera) shows");
        return;
    }
    g_reverse.store(false);
}
}  // namespace ep
