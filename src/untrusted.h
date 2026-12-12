#pragma once
// Checks for data that comes from outside the game: song titles from players and streams, cover pictures and station
// logos from the web. Plain C++ without Windows headers, so it can be tested on any machine.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ep {

// Song, artist and station text as a player, a stream or a web API sends it, made safe to draw and to log:
// control characters become a space, Unicode direction overrides (U+202A-202E, U+2066-2069, which can show text
// reversed) are dropped, and the result is cut to `maxBytes` without splitting a character. Works on UTF-8 and on
// the Latin-1/Windows-1252 some stations send.
std::string CleanDisplayText(const std::string& s, size_t maxBytes = 300);

// Largest width or height of a cover or logo that is decoded. A PNG of a few hundred KiB can declare 16000x16000,
// which becomes 1 GiB of pixels; Wine's WIC decodes the whole picture as soon as it is opened.
constexpr uint32_t kMaxImageSide = 4096;

// Width and height from the file header of a PNG, JPEG, GIF, BMP, WebP or ICO picture (for GIF and ICO the
// largest frame or icon). Returns false for other formats or a header it cannot read.
bool ImageDimensions(const std::vector<uint8_t>& b, uint32_t& w, uint32_t& h);

// Whether a picture may be handed to the decoder. A known format must declare a size within kMaxImageSide; a
// format this doesn't read (only native Windows media thumbnails could be one) is left to the decoder, and the
// caller checks the decoded frame's size before converting it.
bool ImageSizeAllowed(const std::vector<uint8_t>& b);

}  // namespace ep
