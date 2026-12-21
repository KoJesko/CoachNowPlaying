#pragma once
#include "common.h"

#include <string>

namespace ep {

// Hooks Present / PSSetShaderResources / CreateShaderResourceView of the game's D3D11 device.
// replaceTexture: swap the 64x2048 placeholder for our screen texture. uploadFrames: fill it every frame.
// touch (beta): hook the draw calls so the mouse position on the cabin screen can be found.
bool D3D11HooksInstall(bool replaceTexture, bool uploadFrames, bool touch);
void D3D11HooksDisable();

// GPS takeover: true while our picture is on the second texture of the game's screen pair, which the game fills
// upside down (it is a flipped copy of the first), so the picture has to be drawn flipped as well.
bool TakeoverFlip();

// GPS takeover pages, like the mod's: the Infotainment button blanks the cab screen and brings it back; every time it
// comes back (not after switching the power off) the next page shows. Map = the game's map with the now-playing bar.
constexpr int kPageMap = 0, kPageMusic = 1, kPageTrip = 2, kPageCount = 3;
int TakeoverPage();
// GPS takeover in use right now: [screen] gps_takeover=1, or auto until the mod's own CarPlay screen loads.
bool TakeoverActive();
// Telemetry vehicle id (the truck configuration's id attribute) and `unit`, which tells two vehicles of the same model
// apart (the licence plate): a change forgets the display positions read for the old vehicle. Ctrl+Shift+F11 choices
// ([screen] gps_takeover_hide) are saved for the vehicle id.
void TakeoverSetVehicle(const std::string& vehicleId, const std::string& unit);

}  // namespace ep
