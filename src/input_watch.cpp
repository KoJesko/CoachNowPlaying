#include "input_watch.h"

#include "log.h"

#ifndef DIRECTINPUT_VERSION
#define DIRECTINPUT_VERSION 0x0800
#endif
#include <dinput.h>

#include <MinHook.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

// How the game reads a binding (ATS / ETS2, controls.sii of the profile, SiiNunit text):
//   config_lines[2]: "device joy `di8.'{instance GUID}|{product GUID}'`"      joyN = one DirectInput device
//   config_lines[109]: "mix cstm_mod_1 `joy.b32?0`"                           b1 = DirectInput "Button 0"
//   config_lines[443]: "mix infotainment `modifier(cstm_mod_1?0 & cstm_mod_2?0 & ..., joy.b19?0) | semantical.infotainment?0`"
// game.log.txt shows the numbering: "[di8] Button input 'b1' with name 'Button 0'", so joy.bK is the device's button
// instance K-1. `?0` is the value while the input is not there. modifier(c, t) = t while c holds.
// The buttons are read where the game reads them: IDirectInputDevice8W::GetDeviceState / GetDeviceData. Under Wine every
// DirectInput device shares one vtable; on Windows keyboards and joysticks have their own, so both are hooked. The
// plugin is loaded after the game set up its devices (and their data formats), so the layout of what the game reads is
// asked from the device itself (GetObjectInfo by offset), and only falls back to DIJOYSTATE(2) / the keyboard array.

namespace ep {
namespace {

// ---------------------------------------------------------------------------------------------------------------
// The game's devices, as seen in the hooks (the game's input thread). The render thread only reads the atomics.

constexpr int kSlots = 32;
constexpr int kAxes = 8;  // x y z rx ry rz sl1 sl2
constexpr int kPovs = 4;
constexpr ULONGLONG kFreshMs = 1500;  // a device the game has not read for this long counts as not there
const char* const kAxisNames[kAxes] = {"x", "y", "z", "rx", "ry", "rz", "sl1", "sl2"};

enum : uint8_t { kObjButton = 1, kObjAxis = 2, kObjPov = 3 };
struct Obj {
    DWORD ofs;
    uint8_t kind;
    uint16_t index;  // button instance (keyboard: DIK code), axis 0..7, hat 0..3
    LONG lo, hi;     // axis range
};

struct Slot {
    std::atomic<void*> dev{nullptr};
    GUID inst{}, prod{};
    DWORD type = 0;  // DI8DEVTYPE_*
    char name[128] = "";
    // Hook side, under `lock`:
    SRWLOCK lock = SRWLOCK_INIT;
    std::vector<Obj> objs;
    bool probed = false;
    DWORD fallbackFor = 0;  // standard layout assumed for this size (nothing found by offset)
    std::atomic<bool> relayout{false};
    // Read by the render thread:
    std::atomic<uint32_t> bits[8] = {};  // 256 buttons / keys
    std::atomic<float> axes[kAxes] = {};
    std::atomic<uint32_t> pov[kPovs] = {};
    std::atomic<ULONGLONG> tick{0};
};

Slot g_slots[kSlots];
std::atomic<int> g_slotCount{0};
std::mutex g_slotMx;

std::string Narrow(const wchar_t* w) {
    char buf[512];
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr);
    return n > 0 ? std::string(buf) : std::string();
}

std::string GuidText(const GUID& g) {
    char s[64];
    snprintf(s, sizeof s, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", static_cast<unsigned long>(g.Data1),
             g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6],
             g.Data4[7]);
    return s;
}

const char* TypeName(DWORD type) {
    switch (type) {
        case DI8DEVTYPE_KEYBOARD: return "keyboard";
        case DI8DEVTYPE_MOUSE: return "mouse";
        case DI8DEVTYPE_JOYSTICK: return "joystick";
        case DI8DEVTYPE_GAMEPAD: return "gamepad";
        case DI8DEVTYPE_DRIVING: return "wheel";
        case DI8DEVTYPE_FLIGHT: return "flight";
        case DI8DEVTYPE_1STPERSON: return "1st-person";
        case DI8DEVTYPE_SUPPLEMENTAL: return "supplemental";
        default: return "device";
    }
}

void ReadInfo(Slot& s, IDirectInputDevice8W* dev) {
    DIDEVICEINSTANCEW di{};
    di.dwSize = sizeof di;
    if (SUCCEEDED(dev->GetDeviceInfo(&di))) {
        s.inst = di.guidInstance;
        s.prod = di.guidProduct;
        s.type = GET_DIDEVICE_TYPE(di.dwDevType);
        snprintf(s.name, sizeof s.name, "%s", Narrow(di.tszInstanceName).c_str());
    }
}

Slot* FindSlot(void* dev) {
    const int n = g_slotCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        if (g_slots[i].dev.load(std::memory_order_relaxed) == dev) return &g_slots[i];
    return nullptr;
}

Slot* SlotFor(IDirectInputDevice8W* dev) {
    if (Slot* s = FindSlot(dev)) return s;
    std::lock_guard<std::mutex> lock(g_slotMx);
    if (Slot* s = FindSlot(dev)) return s;
    const int n = g_slotCount.load(std::memory_order_relaxed);
    if (n >= kSlots) {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Logf("INPUT more than %d DirectInput devices: the others are not watched", kSlots);
        }
        return nullptr;
    }
    Slot& s = g_slots[n];
    ReadInfo(s, dev);
    s.dev.store(dev, std::memory_order_relaxed);
    g_slotCount.store(n + 1, std::memory_order_release);
    Logf("INPUT the game reads DirectInput %s '%s' %s|%s", TypeName(s.type), s.name, GuidText(s.inst).c_str(),
         GuidText(s.prod).c_str());
    return &s;
}

int AxisIndex(const GUID& g, int& sliders) {
    if (g == GUID_XAxis) return 0;
    if (g == GUID_YAxis) return 1;
    if (g == GUID_ZAxis) return 2;
    if (g == GUID_RxAxis) return 3;
    if (g == GUID_RyAxis) return 4;
    if (g == GUID_RzAxis) return 5;
    if (g == GUID_Slider) return sliders < 2 ? 6 + sliders++ : -1;
    return -1;
}

void AxisRange(IDirectInputDevice8W* dev, Obj& o) {
    DIPROPRANGE r{};
    r.diph.dwSize = sizeof r;
    r.diph.dwHeaderSize = sizeof r.diph;
    r.diph.dwObj = o.ofs;
    r.diph.dwHow = DIPH_BYOFFSET;
    if (SUCCEEDED(dev->GetProperty(DIPROP_RANGE, &r.diph)) && r.lMax > r.lMin) {
        o.lo = r.lMin;
        o.hi = r.lMax;
    }
}

// What the game's data format puts where: every offset is asked from the device (GetObjectInfo by offset). Once per
// device and data format; the game's own GetDeviceState call has already returned.
void Probe(Slot& s, IDirectInputDevice8W* dev) {
    s.objs.clear();
    s.probed = true;
    s.fallbackFor = 0;
    int sliders = 0, povs = 0, buttons = 0, axes = 0;
    for (DWORD ofs = 0; ofs < 1024; ++ofs) {
        DIDEVICEOBJECTINSTANCEW oi{};
        oi.dwSize = sizeof oi;
        if (FAILED(dev->GetObjectInfo(&oi, ofs, DIPH_BYOFFSET))) continue;
        Obj o{ofs, 0, 0, 0, 65535};
        if (oi.guidType == GUID_Button || oi.guidType == GUID_Key) {
            const DWORD inst = DIDFT_GETINSTANCE(oi.dwType);
            if (inst >= 256) continue;
            o.kind = kObjButton;
            o.index = static_cast<uint16_t>(inst);
            ++buttons;
        } else if (oi.guidType == GUID_POV) {
            if (povs >= kPovs) continue;
            o.kind = kObjPov;
            o.index = static_cast<uint16_t>(povs++);
        } else {
            const int a = AxisIndex(oi.guidType, sliders);
            if (a < 0) continue;
            o.kind = kObjAxis;
            o.index = static_cast<uint16_t>(a);
            AxisRange(dev, o);
            ++axes;
        }
        s.objs.push_back(o);
    }
    if (s.type != DI8DEVTYPE_KEYBOARD)
        Logf("INPUT '%s': the game's data format has %d buttons, %d axes, %d hats", s.name, buttons, axes, povs);
}

// Nothing found by offset: the standard formats (c_dfDIKeyboard, c_dfDIJoystick, c_dfDIJoystick2).
void Fallback(Slot& s, IDirectInputDevice8W* dev, DWORD cb) {
    s.objs.clear();
    s.fallbackFor = cb;
    if (s.type == DI8DEVTYPE_KEYBOARD && cb == 256) {
        for (DWORD i = 0; i < 256; ++i) s.objs.push_back({i, kObjButton, static_cast<uint16_t>(i), 0, 0});
        return;
    }
    if (cb != sizeof(DIJOYSTATE) && cb != sizeof(DIJOYSTATE2)) {
        Logf("INPUT '%s': unknown state layout (%lu bytes), not read", s.name, static_cast<unsigned long>(cb));
        return;
    }
    for (int a = 0; a < kAxes; ++a) {
        Obj o{static_cast<DWORD>(a * 4), kObjAxis, static_cast<uint16_t>(a), 0, 65535};
        AxisRange(dev, o);
        s.objs.push_back(o);
    }
    for (int p = 0; p < kPovs; ++p) s.objs.push_back({static_cast<DWORD>(32 + p * 4), kObjPov, static_cast<uint16_t>(p), 0, 0});
    const int n = cb == sizeof(DIJOYSTATE) ? 32 : 128;
    for (int b = 0; b < n; ++b) s.objs.push_back({static_cast<DWORD>(48 + b), kObjButton, static_cast<uint16_t>(b), 0, 0});
    Logf("INPUT '%s': layout not found by offset, standard %s assumed", s.name,
         cb == sizeof(DIJOYSTATE) ? "DIJOYSTATE" : "DIJOYSTATE2");
}

float AxisValue(const Obj& o, LONG v) {
    if (o.hi <= o.lo) return 0.0f;
    return 2.0f * static_cast<float>(v - o.lo) / static_cast<float>(o.hi - o.lo) - 1.0f;
}

void OnState(IDirectInputDevice8W* dev, DWORD cb, const BYTE* data) {
    Slot* s = SlotFor(dev);
    if (!s || s->type == DI8DEVTYPE_MOUSE) return;  // mouse buttons: GetAsyncKeyState (SCS's mouse is not this one)
    AcquireSRWLockExclusive(&s->lock);
    if (s->relayout.exchange(false) || !s->probed) Probe(*s, dev);
    if (s->objs.empty() && s->fallbackFor != cb) Fallback(*s, dev, cb);
    uint32_t bits[8] = {};
    for (const Obj& o : s->objs) {
        if (o.kind == kObjButton) {
            if (o.ofs < cb && (data[o.ofs] & 0x80)) bits[o.index >> 5] |= 1u << (o.index & 31);
        } else if (o.ofs + 4 <= cb) {
            DWORD v;
            memcpy(&v, data + o.ofs, 4);
            if (o.kind == kObjAxis) s->axes[o.index].store(AxisValue(o, static_cast<LONG>(v)), std::memory_order_relaxed);
            else s->pov[o.index].store(v, std::memory_order_relaxed);
        }
    }
    ReleaseSRWLockExclusive(&s->lock);
    for (int i = 0; i < 8; ++i) s->bits[i].store(bits[i], std::memory_order_relaxed);
    s->tick.store(GetTickCount64(), std::memory_order_release);
}

void OnData(IDirectInputDevice8W* dev, DWORD cbObj, const BYTE* rg, DWORD n) {
    Slot* s = SlotFor(dev);
    if (!s || s->type == DI8DEVTYPE_MOUSE || cbObj < 8) return;
    AcquireSRWLockExclusive(&s->lock);
    if (s->relayout.exchange(false) || !s->probed) Probe(*s, dev);
    for (DWORD i = 0; i < n; ++i) {
        DWORD ofs, value;
        memcpy(&ofs, rg + static_cast<size_t>(i) * cbObj, 4);
        memcpy(&value, rg + static_cast<size_t>(i) * cbObj + 4, 4);
        for (const Obj& o : s->objs) {
            if (o.ofs != ofs) continue;
            if (o.kind == kObjButton) {
                const uint32_t bit = 1u << (o.index & 31);
                if (value & 0x80) s->bits[o.index >> 5].fetch_or(bit, std::memory_order_relaxed);
                else s->bits[o.index >> 5].fetch_and(~bit, std::memory_order_relaxed);
            } else if (o.kind == kObjAxis) {
                s->axes[o.index].store(AxisValue(o, static_cast<LONG>(value)), std::memory_order_relaxed);
            } else {
                s->pov[o.index].store(value, std::memory_order_relaxed);
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&s->lock);
    s->tick.store(GetTickCount64(), std::memory_order_release);
}

void OnFormat(IDirectInputDevice8W* dev) {
    Slot* s = SlotFor(dev);
    if (!s) return;
    {
        std::lock_guard<std::mutex> lock(g_slotMx);
        const GUID was = s->inst;
        ReadInfo(*s, dev);  // a new device can come back at the address of a released one
        if (s->inst != was)
            Logf("INPUT the game reads DirectInput %s '%s' %s|%s (in place of a released device)", TypeName(s->type), s->name,
                 GuidText(s->inst).c_str(), GuidText(s->prod).c_str());
    }
    s->relayout = true;
}

using GetStateFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, DWORD, LPVOID);
using GetDataFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);
using SetFormatFn = HRESULT(STDMETHODCALLTYPE*)(IDirectInputDevice8W*, LPCDIDATAFORMAT);

// One set per DirectInput implementation (Wine: one; Windows: keyboard and joystick differ).
template <int N>
struct DevHooks {
    static inline GetStateFn origState = nullptr;
    static inline GetDataFn origData = nullptr;
    static inline SetFormatFn origFormat = nullptr;

    static HRESULT STDMETHODCALLTYPE State(IDirectInputDevice8W* self, DWORD cb, LPVOID data) {
        const HRESULT hr = origState(self, cb, data);
        if (SUCCEEDED(hr) && data && cb) {
            try {
                OnState(self, cb, static_cast<const BYTE*>(data));
            } catch (...) {
            }
        }
        return hr;
    }
    static HRESULT STDMETHODCALLTYPE Data(IDirectInputDevice8W* self, DWORD cbObj, LPDIDEVICEOBJECTDATA rg, LPDWORD inOut,
                                          DWORD flags) {
        const HRESULT hr = origData(self, cbObj, rg, inOut, flags);
        if (SUCCEEDED(hr) && rg && inOut && *inOut) {
            try {
                OnData(self, cbObj, reinterpret_cast<const BYTE*>(rg), *inOut);
            } catch (...) {
            }
        }
        return hr;
    }
    static HRESULT STDMETHODCALLTYPE Format(IDirectInputDevice8W* self, LPCDIDATAFORMAT df) {
        const HRESULT hr = origFormat(self, df);
        if (SUCCEEDED(hr)) {
            try {
                OnFormat(self);
            } catch (...) {
            }
        }
        return hr;
    }
};

std::vector<void*> g_hookedTargets;

bool HookOne(void* target, void* detour, void** orig, const char* what) {
    if (std::find(g_hookedTargets.begin(), g_hookedTargets.end(), target) != g_hookedTargets.end()) return true;
    MH_STATUS st = MH_CreateHook(target, detour, orig);
    if (st == MH_OK) st = MH_EnableHook(target);
    if (st != MH_OK) {
        Logf("INPUT hook %s failed: %s", what, MH_StatusToString(st));
        return false;
    }
    g_hookedTargets.push_back(target);
    return true;
}

template <int N>
bool HookVtable(void** vt) {
    // IDirectInputDevice8W: 9 GetDeviceState, 10 GetDeviceData, 11 SetDataFormat.
    bool ok = HookOne(vt[9], reinterpret_cast<void*>(&DevHooks<N>::State), reinterpret_cast<void**>(&DevHooks<N>::origState),
                      "GetDeviceState");
    HookOne(vt[10], reinterpret_cast<void*>(&DevHooks<N>::Data), reinterpret_cast<void**>(&DevHooks<N>::origData),
            "GetDeviceData");
    HookOne(vt[11], reinterpret_cast<void*>(&DevHooks<N>::Format), reinterpret_cast<void**>(&DevHooks<N>::origFormat),
            "SetDataFormat");
    return ok;
}

BOOL CALLBACK FirstController(LPCDIDEVICEINSTANCEW di, LPVOID ref) {
    *static_cast<DIDEVICEINSTANCEW*>(ref) = *di;
    return DIENUM_STOP;
}

bool InstallHooks() {
    HMODULE m = LoadLibraryW(L"dinput8.dll");
    using CreateFn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    auto create = m ? reinterpret_cast<CreateFn>(GetProcAddress(m, "DirectInput8Create")) : nullptr;
    if (!create) {
        Logf("INPUT dinput8.dll not available: the Infotainment button is not read");
        return false;
    }
    IDirectInput8W* di = nullptr;
    if (FAILED(create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(&di), nullptr)) ||
        !di) {
        Logf("INPUT DirectInput8Create failed: the Infotainment button is not read");
        return false;
    }
    IDirectInputDevice8W* kb = nullptr;
    IDirectInputDevice8W* joy = nullptr;
    di->CreateDevice(GUID_SysKeyboard, &kb, nullptr);
    DIDEVICEINSTANCEW first{};
    first.dwSize = sizeof first;
    if (SUCCEEDED(di->EnumDevices(DI8DEVCLASS_GAMECTRL, FirstController, &first, DIEDFL_ATTACHEDONLY)) &&
        first.guidInstance != GUID{})
        di->CreateDevice(first.guidInstance, &joy, nullptr);
    void** vtKb = kb ? *reinterpret_cast<void***>(kb) : nullptr;
    void** vtJoy = joy ? *reinterpret_cast<void***>(joy) : nullptr;
    bool ok = false;
    if (vtKb) ok = HookVtable<0>(vtKb) || ok;
    if (vtJoy && (!vtKb || vtJoy[9] != vtKb[9])) ok = HookVtable<1>(vtJoy) || ok;
    Logf("INPUT DirectInput hooks %s: keyboard GetDeviceState %p, controller %s%s%s GetDeviceState %p (%s)",
         ok ? "on" : "FAILED", vtKb ? vtKb[9] : nullptr, joy ? "'" : "", joy ? Narrow(first.tszInstanceName).c_str() : "none attached",
         joy ? "'" : "", vtJoy ? vtJoy[9] : nullptr,
         !vtJoy ? "the keyboard's is used for all" : vtKb && vtJoy[9] == vtKb[9] ? "shared" : "own hook");
    if (joy) joy->Release();
    if (kb) kb->Release();
    di->Release();
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// controls.sii: devices, mix lines, constants. Expressions are parsed once per file version.

struct Node {
    enum Kind { kNum, kRef, kUnary, kBinary, kCall } kind = kNum;
    float num = 0.0f;
    std::string name;  // ref: "joy.b19" / "cstm_mod_1"; call: function; unary/binary: operator
    bool hasDef = false;
    float def = 0.0f;
    std::vector<std::unique_ptr<Node>> args;
};

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}
    std::unique_ptr<Node> Parse() {
        auto n = Or();
        Skip();
        if (!n || p_ != s_.size()) return nullptr;
        return n;
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    int depth_ = 0;

    void Skip() {
        while (p_ < s_.size() && isspace(static_cast<unsigned char>(s_[p_]))) ++p_;
    }
    bool Eat(const char* op) {
        Skip();
        const size_t n = strlen(op);
        if (s_.compare(p_, n, op) != 0) return false;
        // "|" must not take the first half of "||" (and so on).
        if (n == 1 && p_ + 1 < s_.size() && s_[p_ + 1] == op[0] && (op[0] == '|' || op[0] == '&')) return false;
        if (n == 1 && (op[0] == '<' || op[0] == '>' || op[0] == '!') && p_ + 1 < s_.size() && s_[p_ + 1] == '=') return false;
        p_ += n;
        return true;
    }
    static std::unique_ptr<Node> Bin(const char* op, std::unique_ptr<Node> a, std::unique_ptr<Node> b) {
        if (!a || !b) return nullptr;
        auto n = std::make_unique<Node>();
        n->kind = Node::kBinary;
        n->name = op;
        n->args.push_back(std::move(a));
        n->args.push_back(std::move(b));
        return n;
    }
    std::unique_ptr<Node> Or() {
        if (++depth_ > 64) return nullptr;
        auto a = And();
        while (a) {
            if (Eat("||") || Eat("|")) a = Bin("|", std::move(a), And());
            else break;
        }
        --depth_;
        return a;
    }
    std::unique_ptr<Node> And() {
        auto a = Cmp();
        while (a) {
            if (Eat("&&") || Eat("&")) a = Bin("&", std::move(a), Cmp());
            else break;
        }
        return a;
    }
    std::unique_ptr<Node> Cmp() {
        auto a = Add();
        static const char* const ops[] = {"<=", ">=", "==", "!=", "<", ">"};
        for (const char* op : ops)
            if (a && Eat(op)) return Bin(op, std::move(a), Add());
        return a;
    }
    std::unique_ptr<Node> Add() {
        auto a = Mul();
        while (a) {
            if (Eat("+")) a = Bin("+", std::move(a), Mul());
            else if (Eat("-")) a = Bin("-", std::move(a), Mul());
            else break;
        }
        return a;
    }
    std::unique_ptr<Node> Mul() {
        auto a = Unary();
        while (a) {
            if (Eat("*")) a = Bin("*", std::move(a), Unary());
            else if (Eat("/")) a = Bin("/", std::move(a), Unary());
            else break;
        }
        return a;
    }
    std::unique_ptr<Node> Unary() {
        for (const char* op : {"!", "-", "+"}) {
            if (Eat(op)) {
                auto in = Unary();
                if (!in) return nullptr;
                auto n = std::make_unique<Node>();
                n->kind = Node::kUnary;
                n->name = op;
                n->args.push_back(std::move(in));
                return n;
            }
        }
        return Primary();
    }
    bool Number(float& out) {
        Skip();
        size_t q = p_;
        if (q < s_.size() && (s_[q] == '-' || s_[q] == '+')) ++q;
        const size_t digits = q;
        while (q < s_.size() && (isdigit(static_cast<unsigned char>(s_[q])) || s_[q] == '.')) ++q;
        if (q == digits) return false;
        out = static_cast<float>(atof(s_.substr(p_, q - p_).c_str()));
        p_ = q;
        return true;
    }
    std::unique_ptr<Node> Primary() {
        Skip();
        if (p_ >= s_.size()) return nullptr;
        if (Eat("(")) {
            auto n = Or();
            if (!n || !Eat(")")) return nullptr;
            return n;
        }
        auto n = std::make_unique<Node>();
        if (Number(n->num)) return n;
        const size_t start = p_;
        while (p_ < s_.size() && (isalnum(static_cast<unsigned char>(s_[p_])) || s_[p_] == '_' || s_[p_] == '.')) ++p_;
        if (p_ == start) return nullptr;
        n->name = s_.substr(start, p_ - start);
        if (Eat("(")) {
            n->kind = Node::kCall;
            if (!Eat(")")) {
                do {
                    auto a = Or();
                    if (!a) return nullptr;
                    n->args.push_back(std::move(a));
                } while (Eat(","));
                if (!Eat(")")) return nullptr;
            }
            return n;
        }
        n->kind = Node::kRef;
        if (Eat("?")) {
            if (!Number(n->def)) return nullptr;
            n->hasDef = true;
        }
        return n;
    }
};

struct Device {
    enum Kind { kNone, kKeyboard, kMouse, kJoy, kOther } kind = kNone;
    std::string spec;
    GUID inst{}, prod{};
};

struct Binding {
    std::wstring path;
    std::string profile;
    std::map<std::string, Device> devices;
    std::map<std::string, std::string> text;  // mix / input lines as written
    std::map<std::string, std::unique_ptr<Node>> exprs;
    std::map<std::string, float> constants;
    const Node* infotainment = nullptr;
};

bool ParseGuid(const std::string& s, GUID& g) {
    unsigned long d1;
    unsigned d2, d3, b[8];
    if (sscanf(s.c_str(), "{%8lx-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}", &d1, &d2, &d3, &b[0], &b[1], &b[2], &b[3], &b[4],
               &b[5], &b[6], &b[7]) != 11)
        return false;
    g.Data1 = d1;
    g.Data2 = static_cast<unsigned short>(d2);
    g.Data3 = static_cast<unsigned short>(d3);
    for (int i = 0; i < 8; ++i) g.Data4[i] = static_cast<unsigned char>(b[i]);
    return true;
}

Device ParseDevice(const std::string& name, const std::string& spec) {
    Device d;
    d.spec = spec;
    if (spec.empty()) return d;
    if (spec.compare(0, 4, "di8.") == 0) {
        // di8.'{instance}|{product}' (the keyboard and mouse may come this way as well).
        const size_t a = spec.find('{'), bar = spec.find('|'), b = bar == std::string::npos ? bar : spec.find('{', bar);
        if (a != std::string::npos && b != std::string::npos && ParseGuid(spec.substr(a, bar - a), d.inst) &&
            ParseGuid(spec.substr(b), d.prod)) {
            d.kind = Device::kJoy;
            return d;
        }
    }
    if (name == "keyboard" || spec.find("keyboard") != std::string::npos) d.kind = Device::kKeyboard;
    else if (name == "mouse" || spec.find("mouse") != std::string::npos) d.kind = Device::kMouse;
    else d.kind = Device::kOther;
    return d;
}

std::shared_ptr<Binding> LoadControls(const std::wstring& path, const std::string& profile) {
    auto b = std::make_shared<Binding>();
    b->path = path;
    b->profile = profile;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        Logf("INPUT cannot open %s", Narrow(path.c_str()).c_str());
        return b;
    }
    std::string data;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < 8 * 1024 * 1024) {
        data.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        if (!ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &got, nullptr)) got = 0;
        data.resize(got);
    }
    CloseHandle(h);
    if (data.find("SiiNunit") == std::string::npos) {
        Logf("INPUT %s is not plain text (encrypted / binary SII?): binding not read", Narrow(path.c_str()).c_str());
        return b;
    }
    size_t pos = 0;
    while (pos < data.size()) {
        size_t end = data.find('\n', pos);
        if (end == std::string::npos) end = data.size();
        const std::string line = data.substr(pos, end - pos);
        pos = end + 1;
        if (line.find("config_lines[") == std::string::npos) continue;
        const size_t q1 = line.find('"'), q2 = line.rfind('"');
        if (q1 == std::string::npos || q2 <= q1) continue;
        const std::string c = line.substr(q1 + 1, q2 - q1 - 1);  // e.g. mix infotainment `...`
        const size_t s1 = c.find(' ');
        if (s1 == std::string::npos) continue;
        const std::string kind = c.substr(0, s1);
        const size_t s2 = c.find(' ', s1 + 1);
        const std::string name = c.substr(s1 + 1, s2 == std::string::npos ? std::string::npos : s2 - s1 - 1);
        std::string rest = s2 == std::string::npos ? std::string() : c.substr(s2 + 1);
        if (kind == "constant") {
            b->constants[name] = static_cast<float>(atof(rest.c_str()));
            continue;
        }
        const size_t t1 = rest.find('`'), t2 = rest.rfind('`');
        rest = t1 != std::string::npos && t2 > t1 ? rest.substr(t1 + 1, t2 - t1 - 1) : std::string();
        if (kind == "device") {
            b->devices[name] = ParseDevice(name, rest);
        } else if (kind == "mix" || kind == "input") {
            b->text[name] = rest;
            if (rest.empty()) continue;
            auto n = Parser(rest).Parse();
            if (n) b->exprs[name] = std::move(n);
            else if (name == "infotainment") Logf("INPUT cannot parse the infotainment line: `%s`", rest.c_str());
        }
    }
    auto it = b->exprs.find("infotainment");
    if (it != b->exprs.end()) b->infotainment = it->second.get();
    return b;
}

// ---------------------------------------------------------------------------------------------------------------
// Keys and buttons by SCS's names.

struct Key {
    const char* name;
    int dik;
    int vk;
};
const Key kKeys[] = {
    {"a", DIK_A, 'A'}, {"b", DIK_B, 'B'}, {"c", DIK_C, 'C'}, {"d", DIK_D, 'D'}, {"e", DIK_E, 'E'}, {"f", DIK_F, 'F'},
    {"g", DIK_G, 'G'}, {"h", DIK_H, 'H'}, {"i", DIK_I, 'I'}, {"j", DIK_J, 'J'}, {"k", DIK_K, 'K'}, {"l", DIK_L, 'L'},
    {"m", DIK_M, 'M'}, {"n", DIK_N, 'N'}, {"o", DIK_O, 'O'}, {"p", DIK_P, 'P'}, {"q", DIK_Q, 'Q'}, {"r", DIK_R, 'R'},
    {"s", DIK_S, 'S'}, {"t", DIK_T, 'T'}, {"u", DIK_U, 'U'}, {"v", DIK_V, 'V'}, {"w", DIK_W, 'W'}, {"x", DIK_X, 'X'},
    {"y", DIK_Y, 'Y'}, {"z", DIK_Z, 'Z'},
    {"key0", DIK_0, '0'}, {"key1", DIK_1, '1'}, {"key2", DIK_2, '2'}, {"key3", DIK_3, '3'}, {"key4", DIK_4, '4'},
    {"key5", DIK_5, '5'}, {"key6", DIK_6, '6'}, {"key7", DIK_7, '7'}, {"key8", DIK_8, '8'}, {"key9", DIK_9, '9'},
    {"f1", DIK_F1, VK_F1}, {"f2", DIK_F2, VK_F2}, {"f3", DIK_F3, VK_F3}, {"f4", DIK_F4, VK_F4}, {"f5", DIK_F5, VK_F5},
    {"f6", DIK_F6, VK_F6}, {"f7", DIK_F7, VK_F7}, {"f8", DIK_F8, VK_F8}, {"f9", DIK_F9, VK_F9}, {"f10", DIK_F10, VK_F10},
    {"f11", DIK_F11, VK_F11}, {"f12", DIK_F12, VK_F12},
    {"num0", DIK_NUMPAD0, VK_NUMPAD0}, {"num1", DIK_NUMPAD1, VK_NUMPAD1}, {"num2", DIK_NUMPAD2, VK_NUMPAD2},
    {"num3", DIK_NUMPAD3, VK_NUMPAD3}, {"num4", DIK_NUMPAD4, VK_NUMPAD4}, {"num5", DIK_NUMPAD5, VK_NUMPAD5},
    {"num6", DIK_NUMPAD6, VK_NUMPAD6}, {"num7", DIK_NUMPAD7, VK_NUMPAD7}, {"num8", DIK_NUMPAD8, VK_NUMPAD8},
    {"num9", DIK_NUMPAD9, VK_NUMPAD9}, {"numenter", DIK_NUMPADENTER, VK_RETURN}, {"numplus", DIK_ADD, VK_ADD},
    {"numminus", DIK_SUBTRACT, VK_SUBTRACT}, {"nummultiply", DIK_MULTIPLY, VK_MULTIPLY}, {"numslash", DIK_DIVIDE, VK_DIVIDE},
    {"numperiod", DIK_DECIMAL, VK_DECIMAL}, {"numlock", DIK_NUMLOCK, VK_NUMLOCK},
    {"enter", DIK_RETURN, VK_RETURN}, {"esc", DIK_ESCAPE, VK_ESCAPE}, {"space", DIK_SPACE, VK_SPACE}, {"tab", DIK_TAB, VK_TAB},
    {"backspace", DIK_BACK, VK_BACK}, {"caps", DIK_CAPITAL, VK_CAPITAL}, {"del", DIK_DELETE, VK_DELETE},
    {"ins", DIK_INSERT, VK_INSERT}, {"home", DIK_HOME, VK_HOME}, {"end", DIK_END, VK_END}, {"pgup", DIK_PRIOR, VK_PRIOR},
    {"pgdn", DIK_NEXT, VK_NEXT}, {"uarrow", DIK_UP, VK_UP}, {"darrow", DIK_DOWN, VK_DOWN}, {"larrow", DIK_LEFT, VK_LEFT},
    {"rarrow", DIK_RIGHT, VK_RIGHT}, {"lshift", DIK_LSHIFT, VK_LSHIFT}, {"rshift", DIK_RSHIFT, VK_RSHIFT},
    {"lctrl", DIK_LCONTROL, VK_LCONTROL}, {"rctrl", DIK_RCONTROL, VK_RCONTROL}, {"lalt", DIK_LMENU, VK_LMENU},
    {"ralt", DIK_RMENU, VK_RMENU}, {"lcmd", DIK_LWIN, VK_LWIN}, {"rcmd", DIK_RWIN, VK_RWIN}, {"pause", DIK_PAUSE, VK_PAUSE},
    {"scrollock", DIK_SCROLL, VK_SCROLL}, {"grave", DIK_GRAVE, VK_OEM_3}, {"equal", DIK_EQUALS, VK_OEM_PLUS},
    {"minus", DIK_MINUS, VK_OEM_MINUS}, {"bslash", DIK_BACKSLASH, VK_OEM_5}, {"lbracket", DIK_LBRACKET, VK_OEM_4},
    {"rbracket", DIK_RBRACKET, VK_OEM_6}, {"semicolon", DIK_SEMICOLON, VK_OEM_1}, {"apostrophe", DIK_APOSTROPHE, VK_OEM_7},
    {"comma", DIK_COMMA, VK_OEM_COMMA}, {"period", DIK_PERIOD, VK_OEM_PERIOD}, {"slash", DIK_SLASH, VK_OEM_2},
};

const Key* KeyByName(const std::string& n) {
    for (const Key& k : kKeys)
        if (n == k.name) return &k;
    return nullptr;
}

int MouseVk(const std::string& n) {
    if (n == "button_left") return VK_LBUTTON;
    if (n == "button_right") return VK_RBUTTON;
    if (n == "button_middle") return VK_MBUTTON;
    return 0;
}

// joyN inputs: bK, x y z rx ry rz sl1 sl2, povN_up/_right/_down/_left, povN_x/_y.
struct JoyInput {
    enum Kind { kBad, kButton, kAxis, kPovDir, kPovAxis } kind = kBad;
    int index = 0, pov = 0, dir = 0;  // dir: 0 up 1 right 2 down 3 left; pov axis: 0 x 1 y
};
JoyInput ParseJoyInput(const std::string& in) {
    JoyInput j;
    if (in.size() > 1 && in[0] == 'b' && isdigit(static_cast<unsigned char>(in[1]))) {
        const int k = atoi(in.c_str() + 1);
        if (k >= 1 && k <= 256) {
            j.kind = JoyInput::kButton;
            j.index = k - 1;  // SCS b1 = DirectInput "Button 0" (game.log.txt)
        }
        return j;
    }
    for (int a = 0; a < kAxes; ++a)
        if (in == kAxisNames[a]) {
            j.kind = JoyInput::kAxis;
            j.index = a;
            return j;
        }
    int n = 0;
    char what[16] = "";
    if (sscanf(in.c_str(), "pov%d_%15s", &n, what) == 2 && n >= 1 && n <= kPovs) {
        j.pov = n - 1;
        static const char* const dirs[] = {"up", "right", "down", "left"};
        for (int d = 0; d < 4; ++d)
            if (strcmp(what, dirs[d]) == 0) {
                j.kind = JoyInput::kPovDir;
                j.dir = d;
            }
        if (strcmp(what, "x") == 0 || strcmp(what, "y") == 0) {
            j.kind = JoyInput::kPovAxis;
            j.dir = what[0] == 'x' ? 0 : 1;
        }
    }
    return j;
}

bool ForegroundIsGame() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

const Slot* FreshSlot(const GUID* inst, const GUID* prod, DWORD type, ULONGLONG now) {
    const Slot* best = nullptr;
    ULONGLONG bestTick = 0;
    const int n = g_slotCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        const Slot& s = g_slots[i];
        const ULONGLONG t = s.tick.load(std::memory_order_acquire);
        if (t == 0 || now - t > kFreshMs || t < bestTick) continue;
        if (inst && s.inst != *inst) continue;
        if (prod && s.prod != *prod) continue;
        if (type && s.type != type) continue;
        best = &s;
        bestTick = t;
    }
    return best;
}

bool Bit(const Slot& s, int i) { return (s.bits[i >> 5].load(std::memory_order_relaxed) >> (i & 31)) & 1u; }

// ---------------------------------------------------------------------------------------------------------------
// Evaluation (render thread).

struct Eval {
    const Binding& b;
    ULONGLONG now;
    std::string* trace = nullptr;
    int depth = 0;

    void Note(const std::string& n, float v) {
        if (!trace || trace->size() > 600) return;
        char s[32];
        snprintf(s, sizeof s, "=%g ", v);
        *trace += n + s;
    }

    // A device term (joy.b19, keyboard.i, mouse.button_left); `known` false = not supported, the default applies.
    float Term(const std::string& devName, const std::string& in, bool& known) {
        known = false;
        auto it = b.devices.find(devName);
        if (it == b.devices.end()) return 0.0f;  // semantical, ui_joy, ...: the game's own layers
        const Device& d = it->second;
        if (d.kind == Device::kKeyboard) {
            const Key* k = KeyByName(in);
            if (!k) return 0.0f;
            known = true;
            if (const Slot* s = FreshSlot(nullptr, nullptr, DI8DEVTYPE_KEYBOARD, now)) return Bit(*s, k->dik) ? 1.0f : 0.0f;
            return ForegroundIsGame() && (GetAsyncKeyState(k->vk) & 0x8000) ? 1.0f : 0.0f;
        }
        if (d.kind == Device::kMouse) {
            const int vk = MouseVk(in);
            if (!vk) return 0.0f;
            known = true;
            return ForegroundIsGame() && (GetAsyncKeyState(vk) & 0x8000) ? 1.0f : 0.0f;
        }
        if (d.kind != Device::kJoy) return 0.0f;
        const JoyInput j = ParseJoyInput(in);
        if (j.kind == JoyInput::kBad) return 0.0f;
        const Slot* s = FreshSlot(&d.inst, nullptr, 0, now);
        if (!s) s = FreshSlot(nullptr, &d.prod, 0, now);  // same model, other instance GUID
        if (!s) return 0.0f;
        known = true;
        switch (j.kind) {
            case JoyInput::kButton: return Bit(*s, j.index) ? 1.0f : 0.0f;
            case JoyInput::kAxis: return s->axes[j.index].load(std::memory_order_relaxed);
            default: break;
        }
        const DWORD pov = s->pov[j.pov].load(std::memory_order_relaxed);
        if (LOWORD(pov) == 0xFFFF) return 0.0f;  // centred
        const float deg = static_cast<float>(pov % 36000) / 100.0f;
        if (j.kind == JoyInput::kPovAxis) {
            const float rad = deg * 3.14159265f / 180.0f;
            return j.dir == 0 ? std::sin(rad) : std::cos(rad);
        }
        const float centre = j.dir * 90.0f;
        float diff = std::fabs(deg - centre);
        if (diff > 180.0f) diff = 360.0f - diff;
        return diff <= 45.0f ? 1.0f : 0.0f;  // diagonals count for both directions
    }

    float Value(const Node& n) {
        switch (n.kind) {
            case Node::kNum: return n.num;
            case Node::kRef: return Ref(n);
            case Node::kUnary: {
                const float a = Value(*n.args[0]);
                return n.name == "!" ? (a == 0.0f ? 1.0f : 0.0f) : n.name == "-" ? -a : a;
            }
            case Node::kBinary: {
                const float a = Value(*n.args[0]), c = Value(*n.args[1]);
                const std::string& op = n.name;
                if (op == "|") return a != 0.0f || c != 0.0f ? 1.0f : 0.0f;
                if (op == "&") return a != 0.0f && c != 0.0f ? 1.0f : 0.0f;
                if (op == "+") return a + c;
                if (op == "-") return a - c;
                if (op == "*") return a * c;
                if (op == "/") return c != 0.0f ? a / c : 0.0f;
                if (op == "<") return a < c ? 1.0f : 0.0f;
                if (op == ">") return a > c ? 1.0f : 0.0f;
                if (op == "<=") return a <= c ? 1.0f : 0.0f;
                if (op == ">=") return a >= c ? 1.0f : 0.0f;
                if (op == "==") return a == c ? 1.0f : 0.0f;
                if (op == "!=") return a != c ? 1.0f : 0.0f;
                return 0.0f;
            }
            case Node::kCall: return Call(n);
        }
        return 0.0f;
    }

    float Ref(const Node& n) {
        const size_t dot = n.name.find('.');
        if (dot != std::string::npos) {
            bool known = false;
            float v = Term(n.name.substr(0, dot), n.name.substr(dot + 1), known);
            if (!known) v = n.def;
            Note(n.name, v);
            return v;
        }
        auto c = b.constants.find(n.name);
        if (c != b.constants.end()) return c->second;
        auto e = b.exprs.find(n.name);
        if (e == b.exprs.end() || depth > 16) return n.def;
        ++depth;
        const float v = Value(*e->second);
        --depth;
        Note(n.name, v);
        return v;
    }

    float Call(const Node& n) {
        const std::string& f = n.name;
        const size_t argc = n.args.size();
        auto arg = [&](size_t i) { return i < argc ? Value(*n.args[i]) : 0.0f; };
        if (f == "modifier" && argc == 2) {
            const float c = arg(0);
            return c != 0.0f ? arg(1) : 0.0f;
        }
        // The press length is not modelled: a long press counts as well.
        if ((f == "long_press" || f == "short_press" || f == "bool") && argc >= 1) return arg(0) != 0.0f ? 1.0f : 0.0f;
        if (f == "abs" && argc == 1) return std::fabs(arg(0));
        if (f == "sign" && argc == 1) {
            const float a = arg(0);
            return a > 0.0f ? 1.0f : a < 0.0f ? -1.0f : 0.0f;
        }
        if (f == "abs_max" && argc == 2) {
            const float a = arg(0), c = arg(1);
            return std::fabs(a) >= std::fabs(c) ? a : c;
        }
        if (f == "max" && argc == 2) return std::max(arg(0), arg(1));
        if (f == "min" && argc == 2) return std::min(arg(0), arg(1));
        if (f == "gte" && argc == 2) return arg(0) >= arg(1) ? 1.0f : 0.0f;
        if (f == "lte" && argc == 2) return arg(0) <= arg(1) ? 1.0f : 0.0f;
        if (f == "gt" && argc == 2) return arg(0) > arg(1) ? 1.0f : 0.0f;
        if (f == "lt" && argc == 2) return arg(0) < arg(1) ? 1.0f : 0.0f;
        if (f == "sel" && argc == 3) return arg(0) != 0.0f ? arg(1) : arg(2);
        if (f == "clamp" && argc == 3) return std::min(std::max(arg(0), arg(1)), arg(2));
        if (f == "deadzone" && argc == 2) {
            const float a = arg(0), dz = arg(1);
            return std::fabs(a) < dz ? 0.0f : a;
        }
        if (f == "pow" && argc == 2) return std::pow(arg(0), arg(1));
        return 0.0f;  // unknown: logged when the file is read
    }
};

bool KnownCall(const std::string& f, size_t argc) {
    static const struct {
        const char* name;
        size_t argc;
    } known[] = {{"modifier", 2}, {"long_press", 1}, {"short_press", 1}, {"bool", 1},  {"abs", 1},     {"sign", 1},
                 {"abs_max", 2},  {"max", 2},        {"min", 2},         {"gte", 2},   {"lte", 2},     {"gt", 2},
                 {"lt", 2},       {"sel", 3},        {"clamp", 3},       {"deadzone", 2}, {"pow", 2}};
    for (const auto& k : known)
        if (f == k.name && argc >= k.argc) return true;
    return false;
}

// Logs what the binding is made of: every mix line it uses and what every term of it is read from.
void Describe(const Binding& b, const Node& n, std::set<std::string>& seen, int depth) {
    if (depth > 16) return;
    if (n.kind == Node::kCall) {
        if (!KnownCall(n.name, n.args.size()))
            Logf("INPUT   %s(...) with %zu arguments: not supported, counts as 0", n.name.c_str(), n.args.size());
        else if (n.name == "long_press" || n.name == "short_press")
            Logf("INPUT   %s(...): the press length is not checked, any press counts", n.name.c_str());
    }
    for (const auto& a : n.args) Describe(b, *a, seen, depth + 1);
    if (n.kind != Node::kRef || !seen.insert(n.name).second) return;
    const size_t dot = n.name.find('.');
    if (dot == std::string::npos) {
        if (b.constants.count(n.name)) return;
        auto t = b.text.find(n.name);
        auto e = b.exprs.find(n.name);
        if (e == b.exprs.end()) {
            Logf("INPUT   %s = `%s`%s", n.name.c_str(), t != b.text.end() ? t->second.c_str() : "",
                 t == b.text.end() ? " (no such line: the default applies)" : " (empty or unreadable: the default applies)");
            return;
        }
        Logf("INPUT   %s = `%s`", n.name.c_str(), t != b.text.end() ? t->second.c_str() : "");
        Describe(b, *e->second, seen, depth + 1);
        return;
    }
    const std::string dev = n.name.substr(0, dot), in = n.name.substr(dot + 1);
    auto d = b.devices.find(dev);
    std::string what;
    if (d == b.devices.end()) {
        what = "the game's own layer (" + dev + "), not readable here: counts as " + std::to_string(static_cast<int>(n.def));
    } else if (d->second.kind == Device::kNone) {
        what = "device '" + dev + "' is not set: counts as its default";
    } else if (d->second.kind == Device::kKeyboard) {
        what = KeyByName(in) ? "key '" + in + "' (DirectInput keyboard, else GetAsyncKeyState)" : "key '" + in + "': unknown name, not read";
    } else if (d->second.kind == Device::kMouse) {
        what = MouseVk(in) ? "mouse button '" + in + "'" : "mouse '" + in + "': not readable (wheel / movement), not read";
    } else if (d->second.kind == Device::kJoy) {
        const JoyInput j = ParseJoyInput(in);
        char s[160];
        switch (j.kind) {
            case JoyInput::kButton:
                snprintf(s, sizeof s, "DirectInput button %d ('Button %d') of %s", j.index, j.index, GuidText(d->second.inst).c_str());
                break;
            case JoyInput::kAxis: snprintf(s, sizeof s, "axis %s of %s (-1..1)", in.c_str(), GuidText(d->second.inst).c_str()); break;
            case JoyInput::kPovDir:
            case JoyInput::kPovAxis: snprintf(s, sizeof s, "hat %d of %s", j.pov + 1, GuidText(d->second.inst).c_str()); break;
            default: snprintf(s, sizeof s, "input '%s': not supported, counts as its default", in.c_str()); break;
        }
        what = s;
    } else {
        what = "device '" + dev + "' (" + d->second.spec + "): not supported, counts as its default";
    }
    Logf("INPUT   %s -> %s", n.name.c_str(), what.c_str());
}

void LogBinding(const Binding& b) {
    Logf("INPUT controls of profile '%s': %s", b.profile.c_str(), Narrow(b.path.c_str()).c_str());
    for (const auto& [name, d] : b.devices)
        if (d.kind != Device::kNone) Logf("INPUT   device %s = `%s`", name.c_str(), d.spec.c_str());
    auto t = b.text.find("infotainment");
    if (!b.infotainment) {
        Logf("INPUT infotainment = `%s`: %s (Ctrl+Shift+F11 still works)", t != b.text.end() ? t->second.c_str() : "",
             t == b.text.end() ? "no such line" : t->second.empty() ? "not bound" : "not readable");
        return;
    }
    Logf("INPUT infotainment = `%s`", t->second.c_str());
    std::set<std::string> seen;
    Describe(b, *b.infotainment, seen, 0);
}

// ---------------------------------------------------------------------------------------------------------------
// The active profile: game.log.txt says "New profile selected: '<name>'"; the profile's folder is the name in hex.

std::mutex g_bindMx;
std::shared_ptr<const Binding> g_binding;
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_started{false};

std::string g_profile;  // watcher thread only
ULONGLONG g_logOffset = 0;

void ScanGameLog() {
    const std::wstring path = GameDocsDir() + L"\\game.log.txt";
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    const ULONGLONG total = static_cast<ULONGLONG>(size.QuadPart);
    if (total < g_logOffset) g_logOffset = 0;  // a new log
    while (g_logOffset < total && !g_stop) {
        const ULONGLONG want = std::min<ULONGLONG>(total - g_logOffset, 1 << 20);
        std::string buf(static_cast<size_t>(want), '\0');
        LARGE_INTEGER at{};
        at.QuadPart = static_cast<LONGLONG>(g_logOffset);
        DWORD got = 0;
        if (!SetFilePointerEx(h, at, nullptr, FILE_BEGIN) || !ReadFile(h, buf.data(), static_cast<DWORD>(want), &got, nullptr) ||
            got == 0)
            break;
        buf.resize(got);
        size_t lastNl = buf.rfind('\n');
        if (lastNl == std::string::npos) {
            if (got < (1u << 20)) break;  // a line still being written
            lastNl = buf.size() - 1;
        }
        buf.resize(lastNl + 1);
        g_logOffset += buf.size();
        for (const char* key : {"New profile selected: '", "Set profile finished: '"}) {
            const size_t k = buf.rfind(key);
            if (k == std::string::npos) continue;
            const size_t s = k + strlen(key), e = buf.find('\n', s);
            std::string name = buf.substr(s, e - s);
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) name.pop_back();
            if (!name.empty() && name.back() == '\'') name.pop_back();
            if (!name.empty()) g_profile = name;
            break;
        }
    }
    CloseHandle(h);
}

std::vector<std::wstring> ProfileRoots() {
    std::vector<std::wstring> roots{GameDocsDir() + L"\\profiles"};
    const bool ats = GameDocsDir().find(L"American Truck Simulator") != std::wstring::npos;
    const wchar_t* app = ats ? L"270880" : L"227300";
    std::vector<std::wstring> steams;
    wchar_t buf[MAX_PATH];
    DWORD cb = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, buf, &cb) == ERROR_SUCCESS)
        steams.push_back(buf);
    // Proton: Steam cloud profiles live in the Linux Steam folder, which Wine shows as drive Z:.
    const DWORD n = GetEnvironmentVariableW(L"STEAM_COMPAT_CLIENT_INSTALL_PATH", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH && buf[0] == L'/') steams.push_back(std::wstring(L"Z:") + buf);
    for (std::wstring s : steams) {
        std::replace(s.begin(), s.end(), L'/', L'\\');
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((s + L"\\userdata\\*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            roots.push_back(s + L"\\userdata\\" + fd.cFileName + L"\\" + app + L"\\remote\\profiles");
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return roots;
}

bool WriteTime(const std::wstring& path, ULONGLONG& t) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return false;
    t = (static_cast<ULONGLONG>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
    return true;
}

// controls.sii of the profile named in game.log.txt; without one (yet), the most recently changed one.
std::wstring FindControls(const std::vector<std::wstring>& roots, const std::string& profile) {
    std::wstring hex;
    for (unsigned char c : profile) {
        wchar_t h[4];
        swprintf(h, 4, L"%02X", c);
        hex += h;
    }
    std::wstring best;
    ULONGLONG bestTime = 0, t = 0;
    for (const std::wstring& r : roots) {
        if (!hex.empty()) {
            const std::wstring p = r + L"\\" + hex + L"\\controls.sii";
            if (WriteTime(p, t) && t >= bestTime) {
                best = p;
                bestTime = t;
            }
            continue;
        }
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW((r + L"\\*").c_str(), &fd);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            const std::wstring p = r + L"\\" + fd.cFileName + L"\\controls.sii";
            if (WriteTime(p, t) && t >= bestTime) {
                best = p;
                bestTime = t;
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    return best;
}

void Watch() {
    const std::vector<std::wstring> roots = ProfileRoots();
    for (const std::wstring& r : roots) Logf("INPUT profiles folder: %s", Narrow(r.c_str()).c_str());
    std::wstring curPath;
    ULONGLONG curTime = 0;
    std::string curProfile;
    bool missingLogged = false;
    while (!g_stop) {
        try {
            ScanGameLog();
            std::wstring path = FindControls(roots, g_profile);
            if (path.empty() && !g_profile.empty()) path = FindControls(roots, std::string());
            ULONGLONG t = 0;
            if (path.empty() || !WriteTime(path, t)) {
                if (!missingLogged) Logf("INPUT no controls.sii found (profile '%s'): only Ctrl+Shift+F11", g_profile.c_str());
                missingLogged = true;
            } else if (path != curPath || t != curTime || g_profile != curProfile) {
                missingLogged = false;
                if (path != curPath && !curPath.empty()) Logf("INPUT the profile changed");
                else if (!curPath.empty()) Logf("INPUT controls.sii changed: read again");
                curPath = path;
                curTime = t;
                curProfile = g_profile;
                std::shared_ptr<Binding> b = LoadControls(path, g_profile.empty() ? "(newest)" : g_profile);
                LogBinding(*b);
                std::lock_guard<std::mutex> lock(g_bindMx);
                g_binding = std::move(b);
            }
        } catch (...) {
            Logf("INPUT exception while reading the controls");
        }
        for (int i = 0; i < 20 && !g_stop; ++i) Sleep(100);
    }
}

// Every button change of the game's controllers, so a log shows SCS's numbering next to DirectInput's (rate-limited).
void LogButtonChanges(const Binding* b, ULONGLONG now) {
    static uint32_t prev[kSlots][8] = {};
    static bool seen[kSlots] = {};
    static int budget = 400, windowLines = 0;
    static ULONGLONG window = 0;
    if (budget <= 0) return;
    const int n = g_slotCount.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i) {
        const Slot& s = g_slots[i];
        if (s.type == DI8DEVTYPE_KEYBOARD || s.type == DI8DEVTYPE_MOUSE) continue;  // never log typing
        const ULONGLONG t = s.tick.load(std::memory_order_acquire);
        if (t == 0 || now - t > kFreshMs) continue;
        uint32_t cur[8];
        for (int w = 0; w < 8; ++w) cur[w] = s.bits[w].load(std::memory_order_relaxed);
        if (!seen[i]) {
            seen[i] = true;
            memcpy(prev[i], cur, sizeof cur);
            continue;
        }
        for (int w = 0; w < 8; ++w) {
            const uint32_t diff = cur[w] ^ prev[i][w];
            for (int bit = 0; diff && bit < 32; ++bit) {
                if (!((diff >> bit) & 1u)) continue;
                if (now - window > 1000) {
                    window = now;
                    windowLines = 0;
                }
                if (windowLines >= 12) continue;
                ++windowLines;
                const int idx = w * 32 + bit;
                std::string as;
                if (b)
                    for (const auto& [name, d] : b->devices)
                        if (d.kind == Device::kJoy && d.inst == s.inst) as += (as.empty() ? "" : "/") + name;
                Logf("INPUT '%s' DirectInput button %d %s = SCS %s.b%d", s.name, idx, (cur[w] >> bit) & 1u ? "down" : "up",
                     as.empty() ? "(unbound device)" : as.c_str(), idx + 1);
                if (--budget <= 0) {
                    Logf("INPUT button log limit reached, further changes are not logged");
                    return;
                }
            }
            prev[i][w] = cur[w];
        }
    }
}

// Which game device every joyN of the binding is read from (logged when it changes).
void LogDeviceMatches(const Binding& b, ULONGLONG now) {
    static const Binding* last = nullptr;
    static std::map<std::string, const Slot*> matched;
    if (last != &b) {
        last = &b;
        matched.clear();
    }
    for (const auto& [name, d] : b.devices) {
        if (d.kind != Device::kJoy) continue;
        const Slot* s = FreshSlot(&d.inst, nullptr, 0, now);
        const char* how = "instance GUID";
        if (!s && (s = FreshSlot(nullptr, &d.prod, 0, now))) how = "product GUID only (other instance)";
        if (!s || matched[name] == s) continue;
        matched[name] = s;
        Logf("INPUT %s = '%s' (%s)", name.c_str(), s->name, how);
    }
}

}  // namespace

void InputWatchStart() {
    if (g_started.exchange(true)) return;  // the game can load the plugin again (profile change)
    const std::wstring ini = PluginDir() + L"\\EtsNowPlaying.ini";
    if (GetPrivateProfileIntW(L"screen", L"infotainment_button", 1, ini.c_str()) == 0) {
        Logf("INPUT the Infotainment button is not read ([screen] infotainment_button=0)");
        return;
    }
    try {
        InstallHooks();
        g_stop = false;
        g_thread = std::thread(Watch);
    } catch (...) {
        Logf("INPUT exception during start");
    }
}

void InputWatchStop() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_started = false;
}

bool InputInfotainmentPressed() {
    std::shared_ptr<const Binding> b;
    {
        std::lock_guard<std::mutex> lock(g_bindMx);
        b = g_binding;
    }
    const ULONGLONG now = GetTickCount64();
    LogButtonChanges(b.get(), now);
    static bool was = false;
    static ULONGLONG lastPress = 0;
    if (!b || !b->infotainment) {
        was = false;
        return false;
    }
    LogDeviceMatches(*b, now);
    Eval e{*b, now};
    const bool down = e.Value(*b->infotainment) != 0.0f;
    const bool press = down && !was;
    was = down;
    if (!press) return false;
    std::string trace;
    Eval t{*b, now, &trace};
    t.Value(*b->infotainment);
    if (now - lastPress < 300) {
        Logf("INPUT Infotainment again after %llu ms: ignored (%s)", now - lastPress, trace.c_str());
        return false;
    }
    lastPress = now;
    Logf("INPUT Infotainment pressed: %s", trace.c_str());
    return true;
}

}  // namespace ep
