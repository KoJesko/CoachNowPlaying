// coach-mpris-bridge client, used by both builds (see media_bridge.h).
#include "media_bridge.h"

#include "http.h"
#include "log.h"
#include "untrusted.h"

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <vector>

namespace ep {
namespace {

int BridgePort() {
    int port = 8332;
    wchar_t buf[16] = {};
    if (GetEnvironmentVariableW(L"CNP_BRIDGE_PORT", buf, 16) > 0) {
        int p = _wtoi(buf);
        if (p > 0 && p < 65536) port = p;
    }
    return port;
}

std::wstring QueryEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::wstring out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<wchar_t>(c);
        } else {
            out += L'%';
            out += static_cast<wchar_t>(hex[c >> 4]);
            out += static_cast<wchar_t>(hex[c & 15]);
        }
    }
    return out;
}

std::map<std::string, std::string> ParseLines(const std::vector<uint8_t>& body) {
    std::map<std::string, std::string> out;
    std::string text(body.begin(), body.end());
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq != std::string::npos) out[line.substr(0, eq)] = line.substr(eq + 1);
        start = end + 1;
    }
    return out;
}

double ToDouble(const std::map<std::string, std::string>& m, const char* key) {
    auto it = m.find(key);
    if (it == m.end() || it->second.empty()) return 0.0;
    double v = std::atof(it->second.c_str());
    return std::isfinite(v) ? v : 0.0;
}

std::string Get(const std::map<std::string, std::string>& m, const char* key) {
    auto it = m.find(key);
    return it == m.end() ? std::string() : it->second;
}

}  // namespace

MediaBridge::MediaBridge() : port_(BridgePort()), base_(L"http://127.0.0.1:" + std::to_wstring(port_)) {}

bool MediaBridge::Poll(MediaSnapshot& next, const std::string& filter, int timeoutMs) {
    std::vector<uint8_t> body;
    if (!HttpGet(base_ + L"/nowplaying?filter=" + QueryEncode(filter), body, timeoutMs, 64 * 1024)) return false;
    auto m = ParseLines(body);
    if (m.find("has") == m.end()) return false;  // something else listens on the port

    if (Get(m, "has") != "1") {
        if (hadPlayer_) Logf("MEDIA no active player");
        hadPlayer_ = false;
        next.hasSession = false;
        next.playing = false;
        return true;
    }
    hadPlayer_ = true;
    next.hasSession = true;
    next.app = CleanDisplayText(Get(m, "app"));  // any program on the desktop sets these
    next.title = CleanDisplayText(Get(m, "title"));
    next.artist = CleanDisplayText(Get(m, "artist"));
    next.album = CleanDisplayText(Get(m, "album"));
    next.playing = Get(m, "playing") == "1";
    next.duration = ToDouble(m, "duration");
    next.position = ToDouble(m, "position");
    next.sampledAt = std::chrono::steady_clock::now();

    std::string key = next.app + "|" + next.title + "|" + next.artist + "|" + next.album;
    if (key != trackKey_) {
        trackKey_ = key;
        ++next.trackSerial;
        Logf("MEDIA [%s] %s: '%s' - '%s' (%s) %.0fs", next.app.c_str(), next.playing ? "playing" : "paused",
             next.artist.c_str(), next.title.c_str(), next.album.c_str(), next.duration);
    }
    const std::string cid = Get(m, "cover");
    if (cid != coverId_) {
        coverId_ = cid;
        next.cover.reset();
        if (!cid.empty()) {
            std::vector<uint8_t> img;
            if (HttpGet(base_ + L"/cover", img, 4000, 16u * 1024 * 1024) && !img.empty()) {
                next.cover = std::make_shared<const std::vector<uint8_t>>(std::move(img));
                Logf("MEDIA cover loaded: %zu bytes", next.cover->size());
            } else {
                Logf("MEDIA cover not available");
            }
        }
        ++next.coverSerial;
    }
    return true;
}

bool MediaBridge::Command(MediaCommand command) {
    if (command == MediaCommand::None) return false;
    const wchar_t* path = command == MediaCommand::PlayPause ? L"/cmd/playpause"
                          : command == MediaCommand::Next    ? L"/cmd/next"
                                                             : L"/cmd/previous";
    std::vector<uint8_t> body;
    return HttpGet(base_ + path, body, 2000, 4096);
}

bool MediaBridge::Seek(double seconds) {
    std::vector<uint8_t> body;
    return HttpGet(base_ + L"/seek?s=" + std::to_wstring(seconds), body, 2000, 4096);
}

}  // namespace ep
