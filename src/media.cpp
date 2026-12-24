// Windows media backend: the Windows media controls (SMTC), e.g. Spotify.
//
// Two additions bring it level with the Linux build (media_mpris.cpp):
// - When `coach-mpris-bridge` runs on this PC (media_bridge.h) and names a player, that player is shown, like on
//   Linux: it adds Local Radio's station, logo and recognised songs. [media] bridge=0 switches that off. Without a
//   bridge, or while it has no player, SMTC.
// - ETS2/ATS Local Radio playing in a browser tab is recognised by the page title the browser hands to SMTC. It is
//   always shown (whatever app_filter says), named after the station Local Radio's server reports (/nowplaying/),
//   with the station logo as cover, and ⏮ ⏭ switch the station (/control/previous, /control/next).
#include "media.h"

#include "http.h"
#include "log.h"
#include "media_bridge.h"
#include "settings.h"
#include "text_util.h"
#include "untrusted.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <unknwn.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace ep {

double MediaSnapshot::PositionNow() const {
    double pos = position;
    if (playing) pos += std::chrono::duration<double>(std::chrono::steady_clock::now() - sampledAt).count();
    if (duration > 0) pos = std::min(pos, duration);
    return std::max(pos, 0.0);
}

namespace {

using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;
using Session = GlobalSystemMediaTransportControlsSession;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;

std::mutex g_mutex;
MediaSnapshot g_snap;
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::atomic<int> g_pendingCommand{static_cast<int>(MediaCommand::None)};
std::atomic<double> g_pendingSeek{-1.0};  // seconds, < 0 = none

std::string Utf8(winrt::hstring const& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// The player's name as the Start menu shows it ("Music Assistant" for io.music-assistant.companion, "Google Chrome"
// for Chrome), like the MPRIS identity the Linux build gets; the app id itself when the Start menu has no such app
// (Spotify reports "Spotify.exe", which the music page shows as SPOTIFY anyway).
std::string AppName(winrt::hstring const& aumid) {
    static std::map<std::wstring, std::string> cache;  // media thread only
    const std::wstring id(aumid.c_str(), aumid.size());
    auto it = cache.find(id);
    if (it != cache.end()) return it->second;
    std::string name;
    if (!id.empty() && id.find(L'\\') == std::wstring::npos) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, id.c_str(), IID_PPV_ARGS(&item))) && item) {
            PWSTR display = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display)) && display) {
                name = CleanDisplayText(ToUtf8(display));
                CoTaskMemFree(display);
            }
            item->Release();
        }
    }
    if (name.empty()) name = CleanDisplayText(Utf8(aumid));
    Logf("MEDIA app '%s' is called '%s'", Utf8(aumid).c_str(), name.c_str());
    cache.emplace(id, name);
    return name;
}

// Something listens on 127.0.0.1 (or any address) at this TCP port.
bool LoopbackListening(int port) {
    ULONG size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER)
        return false;
    std::vector<uint8_t> buf(size + 4096);
    size = static_cast<ULONG>(buf.size());
    if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) return false;
    const auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const MIB_TCPROW_OWNER_PID& row = table->table[i];
        const DWORD addr = row.dwLocalAddr;  // network byte order
        if (ntohs(static_cast<u_short>(row.dwLocalPort)) == port && (addr == htonl(INADDR_LOOPBACK) || addr == INADDR_ANY))
            return true;
    }
    return false;
}

bool AppMatches(std::string app, const std::string& filter) {
    if (filter.empty()) return true;
    std::transform(app.begin(), app.end(), app.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return app.find(filter) != std::string::npos;
}

// app_filter matches the app id or the name Windows shows, like the Linux bridge matches the player's name.
bool SessionMatches(GlobalSystemMediaTransportControlsSession const& s, const std::string& filter) {
    if (filter.empty()) return true;
    const winrt::hstring id = s.SourceAppUserModelId();
    return AppMatches(Utf8(id), filter) || AppMatches(AppName(id), filter);
}

// --- ETS2/ATS Local Radio in a browser tab ---------------------------------------------------------------------

// The browser reports the tab's title ("ETS2/ATS Local Radio", web/index.html) when the page sets no media metadata.
bool IsLocalRadioTitle(const std::string& title) {
    return title.rfind("ETS2/ATS Local Radio", 0) == 0 || title.rfind("ETS2 Local Radio", 0) == 0;
}

bool IsLocalRadio(Session const& s) {
    try {
        return IsLocalRadioTitle(Utf8(s.TryGetMediaPropertiesAsync().get().Title()));
    } catch (winrt::hresult_error const&) {
        return false;
    }
}

// Local Radio's server (LOCAL_RADIO_URL, default http://127.0.0.1:8330), the same one the Linux bridge asks.
std::wstring LocalRadioUrl() {
    wchar_t buf[256] = {};
    std::wstring url = L"http://127.0.0.1:8330";
    DWORD n = GetEnvironmentVariableW(L"LOCAL_RADIO_URL", buf, 256);
    if (n > 0 && n < 256 && (wcsncmp(buf, L"http://", 7) == 0 || wcsncmp(buf, L"https://", 8) == 0)) url = buf;
    while (!url.empty() && url.back() == L'/') url.pop_back();
    return url;
}

struct LocalRadioStation {
    std::string station;  // "" if the server does not say (older servers have no /nowplaying/)
    std::string logo;     // "stations/..." on the server, or a full URL
    std::string game;     // "ets2" / "ats"
};

// Where a station logo is on the local server: "/stations/..." with every byte but A-Z a-z 0-9 - . _ ~ / escaped
// (names have spaces, '&', '+', accents; the server URL-decodes the path, '+' included), or "" if it is not there.
// The hosted page (url-prefix https://localradio.koenvh.nl/) reports full URLs of its own copies; those are read from
// the same path on the local server (`hosted` = true). Relative logos ("stations/...") are used as they are. Any other
// host: "".
std::string LocalRadioLogoPath(const std::string& logo, bool& hosted) {
    hosted = false;
    std::string rel;
    auto startsWithNoCase = [&](const char* prefix) {
        const size_t n = strlen(prefix);
        return logo.size() >= n && _strnicmp(logo.c_str(), prefix, n) == 0;
    };
    const char* const kHosts[] = {"http://localradio.koenvh.nl/", "https://localradio.koenvh.nl/"};
    bool absolute = logo.find("://") != std::string::npos;
    for (const char* h : kHosts) {
        if (startsWithNoCase(h)) {
            rel = logo.substr(strlen(h) - 1);  // "/stations/..."
            if (rel.rfind("/stations/", 0) != 0) return {};
            hosted = true;
            break;
        }
    }
    if (absolute && !hosted) return {};
    if (!hosted) {
        const size_t i = logo.find("stations/");  // "stations/...", "/stations/...", "./stations/..."
        if (i == std::string::npos) return {};
        rel = "/" + logo.substr(i);
    }
    const size_t end = rel.find_first_of("?#");  // a query or fragment is not part of the file name
    if (end != std::string::npos) rel.resize(end);
    if (rel.find("..") != std::string::npos || rel.find('\\') != std::string::npos || rel.size() <= 10) {
        hosted = false;
        return {};
    }
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : rel) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '/') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

class LocalRadio {
public:
    // The station Local Radio plays; asked at most every two seconds.
    const LocalRadioStation& Station() {
        const auto now = std::chrono::steady_clock::now();
        if (now < nextAsk_) return station_;
        nextAsk_ = now + std::chrono::seconds(2);
        std::vector<uint8_t> body;
        LocalRadioStation st;
        if (HttpGet(base_ + L"/nowplaying/", body, 1000, 64 * 1024)) {
            const std::string json(body.begin(), body.end());
            JsonString(json, "station", st.station);
            JsonString(json, "logo", st.logo);
            JsonString(json, "game", st.game);
            st.station = CleanDisplayText(st.station);
        }
        if (st.station != station_.station || st.logo != station_.logo)
            Logf("MEDIA Local Radio station: '%s' (logo '%s', game '%s')", st.station.c_str(), st.logo.c_str(), st.game.c_str());
        station_ = st;
        return station_;
    }

    // The station logo as image bytes, or nullptr (no logo, not on the local server, an SVG, or not reachable).
    std::shared_ptr<const std::vector<uint8_t>> Logo(const std::string& logo) {
        if (logo.empty()) return nullptr;
        std::vector<uint8_t> img;
        bool ok = false;
        // Read from the local server only. Nothing leaves the PC.
        bool hosted = false;
        const std::string path = LocalRadioLogoPath(logo, hosted);
        if (!path.empty()) {
            if (hosted) Logf("MEDIA Local Radio logo '%s' read from the local server: '%s'", logo.c_str(), path.c_str());
            ok = HttpGet(base_ + ToWide(path), img, 3000, 4u * 1024 * 1024);
        }
        if (!ok || img.empty() || !ImageSizeAllowed(img)) {
            Logf("MEDIA Local Radio logo not usable: '%s'", logo.c_str());
            return nullptr;
        }
        return std::make_shared<const std::vector<uint8_t>>(std::move(img));
    }

    // Next/previous station. False when the server has no /control/ (then the browser gets the key instead).
    bool Switch(bool next) {
        std::vector<uint8_t> body;
        return HttpGet(base_ + (next ? L"/control/next" : L"/control/previous"), body, 2000, 4096);
    }

private:
    std::wstring base_ = LocalRadioUrl();
    LocalRadioStation station_;
    std::chrono::steady_clock::time_point nextAsk_{};
};

// Among the sessions of the wanted app (settings: app_filter, default: any) a playing one wins, then the
// first one even if paused. Without a filter any playing session wins, then the system's current one.
// Local Radio always counts as wanted, like in the Linux bridge.
Session PickSession(GlobalSystemMediaTransportControlsSessionManager const& manager) {
    const std::string& filter = GetSettings().appFilter;
    Session playing{nullptr};
    Session any{nullptr};
    for (auto const& s : manager.GetSessions()) {
        if (!SessionMatches(s, filter) && !IsLocalRadio(s)) continue;
        if (!any) any = s;
        if (!playing && s.GetPlaybackInfo().PlaybackStatus() == Status::Playing) playing = s;
    }
    if (playing) return playing;
    if (any) return any;
    if (filter.empty()) return manager.GetCurrentSession();
    return Session{nullptr};
}

std::shared_ptr<const std::vector<uint8_t>> ReadThumbnail(GlobalSystemMediaTransportControlsSessionMediaProperties const& props) {
    auto thumb = props.Thumbnail();
    if (!thumb) return nullptr;
    auto stream = thumb.OpenReadAsync().get();
    uint32_t size = static_cast<uint32_t>(stream.Size());
    if (size == 0 || size > 16u * 1024 * 1024) return nullptr;
    DataReader reader(stream);
    reader.LoadAsync(size).get();
    auto bytes = std::make_shared<std::vector<uint8_t>>(size);
    reader.ReadBytes(*bytes);
    return bytes;
}

void Run() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto manager = GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
        Logf("MEDIA SMTC manager ready");

        MediaBridge bridge;
        const bool bridgeAllowed = GetSettings().mediaBridge;
        bool bridgeUp = false;        // it answers
        bool lastFromBridge = false;  // its player was shown in the last poll
        auto nextProbe = std::chrono::steady_clock::now();
        if (bridgeAllowed) Logf("MEDIA coach-mpris-bridge is used when it runs at %ls ([media] bridge=0: never)", bridge.Base().c_str());
        LocalRadio localRadio;
        bool onLocalRadio = false;  // the current SMTC session is Local Radio

        std::string trackKey;
        double seekTarget = 0;  // after a seek the player takes a moment to report the new position: show ours meanwhile
        auto seekTime = std::chrono::steady_clock::now() - std::chrono::hours(1);
        // After a play/pause click the player can take a while to report the new state: show the expected one meanwhile.
        bool holdPlaying = false, heldValue = false;
        auto holdUntil = std::chrono::steady_clock::now();
        bool lastPlaying = false;
        auto fastPollUntil = std::chrono::steady_clock::now();
        int coverTries = 0;
        int tick = 0;
        while (!g_stop) {
            try {
                MediaSnapshot next;
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    next = g_snap;  // keeps serials and the cover between polls
                }
                // The bridge, while it answers; looked for every two seconds while it doesn't. It is used while it
                // names a player; when it has none, the Windows media controls (a player the bridge cannot see).
                // Looked for in the TCP table, not by connecting: Windows takes about two seconds to give up on a
                // refused connection to 127.0.0.1, which held up this thread (buttons, track changes) every probe.
                bool fromBridge = false;
                bool probe = false;
                if (bridgeAllowed && !bridgeUp && std::chrono::steady_clock::now() >= nextProbe) {
                    nextProbe = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                    probe = LoopbackListening(bridge.Port());
                }
                if (bridgeAllowed && (bridgeUp || probe)) {
                    MediaSnapshot polled = next;
                    const bool ok = bridge.Poll(polled, GetSettings().appFilter, bridgeUp ? 1500 : 500);
                    if (!ok) nextProbe = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    if (ok != bridgeUp) {
                        bridgeUp = ok;
                        Logf(ok ? "MEDIA coach-mpris-bridge found" : "MEDIA coach-mpris-bridge gone");
                    }
                    if (ok && polled.hasSession) {
                        fromBridge = true;
                        next = std::move(polled);
                    }
                }
                if (fromBridge != lastFromBridge) {
                    lastFromBridge = fromBridge;
                    Logf(fromBridge ? "MEDIA showing coach-mpris-bridge's player" : "MEDIA showing the Windows media controls");
                    // Whichever source takes over announces its track and cover again.
                    if (fromBridge) {
                        trackKey.clear();
                    } else {
                        bridge.Reset();
                        onLocalRadio = false;
                    }
                }
                auto command = static_cast<MediaCommand>(g_pendingCommand.exchange(static_cast<int>(MediaCommand::None)));
                const double seek = g_pendingSeek.exchange(-1.0);
                Session session{nullptr};
                if (fromBridge) {
                    if (command != MediaCommand::None) {
                        bool ok = bridge.Command(command);
                        Logf("MEDIA command %d -> %s (bridge)", static_cast<int>(command), ok ? "ok" : "refused");
                        fastPollUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        if (ok && command == MediaCommand::PlayPause) {
                            holdPlaying = true;
                            heldValue = !lastPlaying;
                            holdUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
                        }
                    }
                    if (seek >= 0) {
                        bool ok = bridge.Seek(seek);
                        seekTarget = seek;
                        seekTime = std::chrono::steady_clock::now();
                        Logf("MEDIA seek to %.1fs -> %s (bridge)", seek, ok ? "ok" : "refused");
                    }
                } else {
                    session = PickSession(manager);
                    if (session && command != MediaCommand::None) {
                        bool ok = false;
                        if (onLocalRadio && command != MediaCommand::PlayPause && localRadio.Switch(command == MediaCommand::Next)) ok = true;
                        else if (command == MediaCommand::PlayPause) ok = session.TryTogglePlayPauseAsync().get();
                        else if (command == MediaCommand::Next) ok = session.TrySkipNextAsync().get();
                        else if (command == MediaCommand::Previous) ok = session.TrySkipPreviousAsync().get();
                        Logf("MEDIA command %d -> %s", static_cast<int>(command), ok ? "ok" : "refused by the player");
                        fastPollUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                        if (ok && command == MediaCommand::PlayPause) {
                            holdPlaying = true;
                            heldValue = !lastPlaying;  // the state flips
                            holdUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
                        }
                    }
                    if (session && seek >= 0 && !onLocalRadio) {
                        auto tlNow = session.GetTimelineProperties();
                        auto ticks = tlNow.StartTime() + std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(
                                                             std::chrono::duration<double>(seek));
                        bool ok = session.TryChangePlaybackPositionAsync(ticks.count()).get();
                        seekTarget = seek;
                        seekTime = std::chrono::steady_clock::now();
                        Logf("MEDIA seek to %.1fs -> %s", seek, ok ? "ok" : "refused by the player");
                    }
                }
                double raw = 0, age = 0;
                if (fromBridge) {
                    // filled by bridge.Poll above
                } else if (!session) {
                    if (next.hasSession) Logf("MEDIA no active session");
                    next.hasSession = false;
                    next.playing = false;
                    onLocalRadio = false;
                } else {
                    auto props = session.TryGetMediaPropertiesAsync().get();
                    auto info = session.GetPlaybackInfo();
                    auto tl = session.GetTimelineProperties();

                    next.hasSession = true;
                    next.app = AppName(session.SourceAppUserModelId());
                    next.title = CleanDisplayText(Utf8(props.Title()));
                    next.artist = CleanDisplayText(Utf8(props.Artist()));
                    next.album = CleanDisplayText(Utf8(props.AlbumTitle()));
                    next.playing = info.PlaybackStatus() == Status::Playing;
                    next.duration = std::chrono::duration<double>(tl.EndTime() - tl.StartTime()).count();
                    raw = std::chrono::duration<double>(tl.Position()).count();
                    age = std::chrono::duration<double>(winrt::clock::now() - tl.LastUpdatedTime()).count();
                    next.position = raw + (next.playing ? std::max(age, 0.0) : 0.0);
                    next.sampledAt = std::chrono::steady_clock::now();

                    onLocalRadio = IsLocalRadioTitle(next.title);
                    std::string logo;
                    if (onLocalRadio) {
                        // A live stream: the station instead of the tab's title, no timeline.
                        const LocalRadioStation& st = localRadio.Station();
                        next.app = st.game == "ats" ? "ATS Local Radio" : "ETS2 Local Radio";
                        if (!st.station.empty()) next.title = st.station;
                        next.artist.clear();
                        next.album = st.station;
                        next.duration = next.position = 0;
                        logo = st.logo;
                    }

                    std::string key = next.app + "|" + next.title + "|" + next.artist + "|" + next.album;
                    if (key != trackKey) {
                        trackKey = key;
                        ++next.trackSerial;
                        next.cover.reset();
                        ++next.coverSerial;
                        coverTries = 0;
                        Logf("MEDIA [%s] %s: '%s' - '%s' (%s) %.0fs", next.app.c_str(), next.playing ? "playing" : "paused",
                             next.artist.c_str(), next.title.c_str(), next.album.c_str(), next.duration);
                    }
                    if (!next.cover && coverTries < 8) {
                        ++coverTries;
                        try {
                            auto cover = onLocalRadio ? localRadio.Logo(logo) : ReadThumbnail(props);
                            if (onLocalRadio) coverTries = 8;  // the logo is asked once per station
                            if (cover) {
                                next.cover = cover;
                                ++next.coverSerial;
                                Logf("MEDIA cover loaded: %zu bytes", cover->size());
                            }
                        } catch (winrt::hresult_error const& e) {
                            Logf("MEDIA cover failed: 0x%08x", static_cast<unsigned>(e.code().value));
                        }
                    }
                }
                if (next.hasSession) {
                    if (holdPlaying) {
                        if (next.playing == heldValue || std::chrono::steady_clock::now() > holdUntil) holdPlaying = false;
                        else next.playing = heldValue;
                    }
                    if (next.playing != lastPlaying) {
                        lastPlaying = next.playing;
                        Logf("MEDIA playback state: %s", next.playing ? "playing" : "paused");
                    }
                    {
                        // Within a second and a half of a seek, a position far from the target is the old one.
                        const double since = std::chrono::duration<double>(next.sampledAt - seekTime).count();
                        const double expected = seekTarget + (next.playing ? since : 0.0);
                        if (since < 1.5 && std::fabs(next.position - expected) > 2.5) next.position = expected;
                    }
                    if (tick % 60 == 0) {
                        Logf("MEDIA timeline raw=%.1fs age=%.1fs -> %.1fs of %.1fs%s", raw, age, next.position, next.duration,
                             fromBridge ? " (bridge)" : "");
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    g_snap = std::move(next);
                }
            } catch (winrt::hresult_error const& e) {
                Logf("MEDIA poll failed: 0x%08x", static_cast<unsigned>(e.code().value));
            }
            ++tick;
            // Poll twice a second (five times a second right after a click), but react to a button press within ~50 ms.
            const int steps = std::chrono::steady_clock::now() < fastPollUntil ? 3 : 10;
            for (int i = 0; i < steps && !g_stop && g_pendingCommand.load() == static_cast<int>(MediaCommand::None) && g_pendingSeek.load() < 0;
                 ++i) {
                Sleep(50);
            }
        }
    } catch (winrt::hresult_error const& e) {
        Logf("MEDIA failed to start: 0x%08x", static_cast<unsigned>(e.code().value));
    } catch (...) {
        Logf("MEDIA failed with an unknown exception");
    }
}

}  // namespace

void MediaStart() {
    g_stop = false;
    g_thread = std::thread(Run);
}

void MediaStop() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}

void MediaSendCommand(MediaCommand cmd) { g_pendingCommand = static_cast<int>(cmd); }

void MediaSeek(double seconds) {
    g_pendingSeek = std::max(0.0, seconds);
    std::lock_guard<std::mutex> lock(g_mutex);  // the display jumps right away
    g_snap.position = std::max(0.0, seconds);
    g_snap.sampledAt = std::chrono::steady_clock::now();
}

MediaSnapshot MediaGetSnapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_snap;
}

}  // namespace ep
