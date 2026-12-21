#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <string>

namespace ep {
// Running under Wine / Proton (ntdll exports wine_get_version there).
inline bool RunningUnderWine() {
    static const bool wine = [] {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        return ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
    }();
    return wine;
}
// The UI font: Segoe UI on Windows. Proton prefixes do not have it and map it to Times New Roman (Wine's font
// replacements), so the text came out serif there: Arial, which every prefix has, is used under Wine instead.
inline const wchar_t* UiFontFace() { return RunningUnderWine() ? L"Arial" : L"Segoe UI"; }
// CreateFontW for the GDI texts (defined in eta_screen.cpp): a Segoe UI face under Wine, or a face that is not installed, becomes
// Arial (logged once per face). Everything but the face is passed on unchanged.
HFONT UiCreateFont(int h, int w, int esc, int orient, int weight, DWORD italic, DWORD underline, DWORD strike, DWORD charset,
                   DWORD outPrec, DWORD clipPrec, DWORD quality, DWORD pitch, const wchar_t* face);
}  // namespace ep
