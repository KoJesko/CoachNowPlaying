#pragma once
#include "common.h"

namespace ep {

// Size of the music page placeholder shipped by the CarPlay mods ("[Trucks] Car Play" and "[Coaches] Car Play" for
// ETS2, EtsNowPlaying's Road Trip screens for ATS): /material/ui/cpc_np/np.dds. The D3D11 hook recognises the music
// page by this unusual size.
constexpr UINT kPlaceholderWidth = 60;
constexpr UINT kPlaceholderHeight = 1996;

}  // namespace ep
