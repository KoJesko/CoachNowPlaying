#pragma once
#include "common.h"

namespace ep {

// Size of the music page placeholder shipped by the CarPlay mods ("[Trucks] Car Play" and "[Coaches] Car Play" for
// ETS2, EtsNowPlaying's Road Trip screens for ATS): /material/ui/cpc_np/np.dds. The D3D11 hook recognises the music
// page by this unusual size.
constexpr UINT kPlaceholderWidth = 60;
// Road Trip screens mod: the music page fills each car's screen, so its placeholder carries the element's shape (width
// / height) in its width: np_a<k>.dds is 400 + 4k wide, k = shape x 50 (RAM 1500 0.78 -> 556, Bronco 1.94 -> 788).
// The plugin lays its picture out on a canvas of that shape. 100 wide = 0.75 (nptall, mod 1.1.0).
constexpr UINT kPlaceholderTallWidth = 100;
constexpr UINT kPlaceholderShapeBase = 400;
constexpr UINT kPlaceholderHeight = 1996;

inline bool IsMusicPlaceholderWidth(UINT w) {
    return w == kPlaceholderWidth || w == kPlaceholderTallWidth ||
           (w > kPlaceholderShapeBase && w < kPlaceholderHeight && w % 4 == 0);
}
// The music page's shape (width / height) for a placeholder width; 0 = the standard 800 x 480 page (ETS2 mods' np).
inline float PlaceholderAspect(UINT w) {
    if (w == kPlaceholderTallWidth) return 0.75f;
    if (w > kPlaceholderShapeBase && w % 4 == 0) return static_cast<float>(w - kPlaceholderShapeBase) / 200.0f;
    return 0.0f;
}

}  // namespace ep
