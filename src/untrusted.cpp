#include "untrusted.h"

#include <algorithm>
#include <cstring>

namespace ep {

std::string CleanDisplayText(const std::string& s, size_t maxBytes) {
    std::string out;
    out.reserve(std::min(s.size(), maxBytes));
    const size_t n = s.size();
    auto at = [&](size_t i) { return static_cast<unsigned char>(s[i]); };
    for (size_t i = 0; i < n;) {
        const unsigned char c = at(i);
        if (c < 0x20 || c == 0x7F) {  // C0 controls (NUL, newline, tab, escape...) and DEL
            if (!out.empty() && out.back() != ' ') out += ' ';
            ++i;
            continue;
        }
        if (c == 0xC2 && i + 1 < n && at(i + 1) >= 0x80 && at(i + 1) <= 0x9F) {  // C1 controls U+0080-009F
            i += 2;
            continue;
        }
        if (c == 0xE2 && i + 2 < n) {
            const unsigned char b1 = at(i + 1), b2 = at(i + 2);
            if ((b1 == 0x80 && b2 >= 0xAA && b2 <= 0xAE) || (b1 == 0x81 && b2 >= 0xA6 && b2 <= 0xA9)) {
                i += 3;  // U+202A-202E embeddings/overrides, U+2066-2069 isolates
                continue;
            }
        }
        // One character: a UTF-8 lead byte with its continuation bytes, or a single byte (ASCII, Latin-1).
        size_t len = 1;
        if (c >= 0xC0) {
            while (len < 4 && i + len < n && (at(i + len) & 0xC0) == 0x80) ++len;
        }
        if (out.size() + len > maxBytes) break;
        out.append(s, i, len);
        i += len;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
    return out;
}

namespace {

uint32_t Be16(const uint8_t* p) { return (uint32_t(p[0]) << 8) | p[1]; }
uint32_t Be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
uint32_t Le16(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8); }
uint32_t Le24(const uint8_t* p) { return Le16(p) | (uint32_t(p[2]) << 16); }
uint32_t Le32(const uint8_t* p) { return Le24(p) | (uint32_t(p[3]) << 24); }

const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

bool Png(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h) {
    if (n < 24 || memcmp(p, kPng, 8) != 0 || memcmp(p + 12, "IHDR", 4) != 0) return false;
    w = Be32(p + 16);
    h = Be32(p + 20);
    return true;
}

bool Jpeg(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h) {
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return false;
    size_t i = 2;
    while (i + 4 <= n) {
        if (p[i] != 0xFF) return false;
        const uint8_t m = p[i + 1];
        if (m == 0xFF) {  // fill byte
            ++i;
            continue;
        }
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) {  // markers without a length
            i += 2;
            continue;
        }
        if (m == 0xD9 || m == 0xDA) return false;  // end of image / start of scan before any frame header
        const size_t len = Be16(p + i + 2);
        if (len < 2) return false;
        const bool sof = m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC;
        if (sof) {
            if (i + 9 > n) return false;
            h = Be16(p + i + 5);
            w = Be16(p + i + 7);
            return true;
        }
        i += 2 + len;
    }
    return false;
}

bool Gif(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h) {
    if (n < 13 || memcmp(p, "GIF8", 4) != 0) return false;
    w = Le16(p + 6);
    h = Le16(p + 8);
    size_t i = 13;
    if (p[10] & 0x80) i += 3u * (2u << (p[10] & 7));  // global colour table
    // A frame may be larger than the logical screen: take the biggest of the frames.
    while (i < n) {
        if (p[i] == 0x3B) break;  // trailer
        if (p[i] == 0x21) {       // extension: label, then sub-blocks
            i += 2;
            while (i < n && p[i] != 0) i += 1 + size_t(p[i]);
            ++i;
            continue;
        }
        if (p[i] != 0x2C || i + 10 > n) break;  // anything else: stop looking (the screen size stays)
        w = std::max(w, Le16(p + i + 1) + Le16(p + i + 5));
        h = std::max(h, Le16(p + i + 3) + Le16(p + i + 7));
        const uint8_t flags = p[i + 9];
        i += 10;
        if (flags & 0x80) i += 3u * (2u << (flags & 7));  // local colour table
        ++i;                                               // LZW minimum code size
        while (i < n && p[i] != 0) i += 1 + size_t(p[i]);  // image data sub-blocks
        ++i;
    }
    return true;
}

// The DIB header of a BMP file (at `p`, after the 14-byte file header) or of an icon image.
bool Dib(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h, bool icon) {
    if (n < 12) return false;
    const uint32_t size = Le32(p);
    if (size == 12) {  // BITMAPCOREHEADER
        w = Le16(p + 4);
        h = Le16(p + 6);
    } else {
        if (size < 16 || n < 12) return false;
        const int32_t sw = static_cast<int32_t>(Le32(p + 4)), sh = static_cast<int32_t>(Le32(p + 8));
        if (sw == INT32_MIN || sh == INT32_MIN) return false;
        w = static_cast<uint32_t>(sw < 0 ? -sw : sw);
        h = static_cast<uint32_t>(sh < 0 ? -sh : sh);
    }
    if (icon) h /= 2;  // an icon's DIB counts the colour and the mask rows
    return true;
}

bool WebP(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h) {
    if (n < 30 || memcmp(p, "RIFF", 4) != 0 || memcmp(p + 8, "WEBP", 4) != 0) return false;
    if (memcmp(p + 12, "VP8X", 4) == 0) {
        w = Le24(p + 24) + 1;
        h = Le24(p + 27) + 1;
        return true;
    }
    if (memcmp(p + 12, "VP8L", 4) == 0) {
        if (p[20] != 0x2F) return false;
        const uint32_t bits = Le32(p + 21);
        w = (bits & 0x3FFF) + 1;
        h = ((bits >> 14) & 0x3FFF) + 1;
        return true;
    }
    if (memcmp(p + 12, "VP8 ", 4) == 0) {
        if (p[23] != 0x9D || p[24] != 0x01 || p[25] != 0x2A) return false;
        w = Le16(p + 26) & 0x3FFF;
        h = Le16(p + 28) & 0x3FFF;
        return true;
    }
    return false;
}

bool Ico(const uint8_t* p, size_t n, uint32_t& w, uint32_t& h) {
    if (n < 6 || Le16(p) != 0 || Le16(p + 2) != 1) return false;
    const uint32_t count = Le16(p + 4);
    if (count == 0 || 6 + size_t(count) * 16 > n) return false;
    w = h = 0;
    for (uint32_t k = 0; k < count; ++k) {
        const uint8_t* e = p + 6 + size_t(k) * 16;
        const uint32_t off = Le32(e + 12);
        if (off >= n) return false;
        // The directory's own size bytes can disagree with the image: the image's header is what gets decoded.
        uint32_t iw = 0, ih = 0;
        if (!Png(p + off, n - off, iw, ih) && !Dib(p + off, n - off, iw, ih, true)) return false;
        w = std::max(w, iw);
        h = std::max(h, ih);
    }
    return true;
}

}  // namespace

bool ImageDimensions(const std::vector<uint8_t>& b, uint32_t& w, uint32_t& h) {
    const uint8_t* p = b.data();
    const size_t n = b.size();
    w = h = 0;
    if (n >= 8 && memcmp(p, kPng, 8) == 0) return Png(p, n, w, h);
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xD8) return Jpeg(p, n, w, h);
    if (n >= 4 && memcmp(p, "GIF8", 4) == 0) return Gif(p, n, w, h);
    if (n >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WEBP", 4) == 0) return WebP(p, n, w, h);
    if (n >= 14 && p[0] == 'B' && p[1] == 'M') return Dib(p + 14, n - 14, w, h, false);
    if (n >= 4 && p[0] == 0 && p[1] == 0 && p[2] == 1 && p[3] == 0) return Ico(p, n, w, h);
    return false;
}

bool ImageSizeAllowed(const std::vector<uint8_t>& b) {
    uint32_t w = 0, h = 0;
    if (ImageDimensions(b, w, h)) return w > 0 && h > 0 && w <= kMaxImageSide && h <= kMaxImageSide;
    // A known format whose header could not be read is refused; anything else is left to the decoder.
    const uint8_t* p = b.data();
    const size_t n = b.size();
    const bool known = (n >= 4 && (memcmp(p, kPng, 4) == 0 || memcmp(p, "GIF8", 4) == 0 || memcmp(p, "RIFF", 4) == 0 ||
                                   (p[0] == 0 && p[1] == 0 && p[2] == 1 && p[3] == 0))) ||
                       (n >= 2 && ((p[0] == 0xFF && p[1] == 0xD8) || (p[0] == 'B' && p[1] == 'M')));
    return !known;
}

}  // namespace ep
