#pragma once
#include "common.h"

namespace ep {

// Size of the music page placeholder shipped by the CarPlay mods ("[Trucks] Car Play" and "[Coaches] Car Play" for
// ETS2, EtsNowPlaying's Road Trip screens for ATS): /material/ui/cpc_np/np.dds. The D3D11 hook recognises the music
// page by this unusual size.
constexpr UINT kPlaceholderWidth = 60;
// The same for a tall (portrait) music page: /material/ui/cpc_np/nptall.dds from the Road Trip screens mod (RAM 1500).
// The plugin draws a portrait layout (600 x 800 canvas) while the game shows this one.
constexpr UINT kPlaceholderTallWidth = 100;
constexpr UINT kPlaceholderHeight = 1996;

}  // namespace ep
