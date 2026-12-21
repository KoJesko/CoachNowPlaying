#pragma once
#include "common.h"

namespace ep {

// The player's Infotainment binding, read from the game itself: the active profile's controls.sii (`mix infotainment`
// and the mix lines, constants and `device` lines it refers to; every player binds it differently) is evaluated against
// the buttons, keys and axes the game reads through DirectInput (GetDeviceState / GetDeviceData of its own devices,
// hooked). The file is re-read when it changes and when the player picks another profile (game.log.txt names it).
// Phone mounts (Mustang, Charger) need it: their screen does not react to the button, so it cannot be seen in what the
// game draws. [screen] infotainment_button=0 in EtsNowPlaying.ini switches it off.
void InputWatchStart();
void InputWatchStop();

// Render thread, once a frame: true once per press of the Infotainment binding (rising edge, debounced).
bool InputInfotainmentPressed();

}  // namespace ep
