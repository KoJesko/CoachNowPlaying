#pragma once
#include "common.h"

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
// Shape (width / height) of the music page the game draws right now, from its placeholder (screen_assets.h); 0 = the
// standard page or the cab screen takeover.
float ScreenAspect();
// Full-screen takeover (see [screen] takeover_fullscreen): true on the music and trip pages of such a vehicle once its
// screen's render texture is known, and on the map page once the map can be drawn there too (shaders and fit ready);
// the page is then drawn into the top-left w x h pixels of the texture, for a screen of the given shape (width /
// height). The map page's frame is transparent but for the now-playing bar and clock.
bool TakeoverFullscreen(float& aspect, int& w, int& h);
// Telemetry gear: true while the vehicle is in reverse. The takeover then shows the game's own cab screen (with its
// park/backup camera) and comes back a moment after reverse is left.
void TakeoverSetReverse(bool reversing);
// Telemetry vehicle id (e.g. "vehicle.ford.f150_23"): the reverse handover above only happens for vehicles listed in
// [screen] reverse_camera, whose own screen shows a backup camera. Others keep the picture while reversing.
// `unit` tells two vehicles of the same model apart (the licence plate): a new one counts as a vehicle change.
void TakeoverSetVehicle(const std::string& vehicleId, const std::string& unit);

}  // namespace ep
