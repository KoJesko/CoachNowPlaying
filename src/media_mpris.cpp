// Linux (Wine/Proton) media backend for CoachNowPlaying (shared with the Linux build of EtsNowPlaying).
//
// The Windows build reads the Windows media controls (SMTC, see media.cpp). Wine does not implement SMTC, so under
// Proton the music page never had anything to show. This backend asks the small native helper
// `coach-mpris-bridge` (in the Linux port of Local Radio: KoJesko/ets2-local-radio, linux/bridge/) instead. The helper reads MPRIS, the standard "now playing"
// interface of Linux desktops, so whatever plays on the system shows up: Spotify, a browser tab (e.g. ETS2 Local
// Radio), a video player... The protocol is in media_bridge.h.
#include "media.h"

#include "log.h"
#include "media_bridge.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <cmath>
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

std::mutex g_mutex;
MediaSnapshot g_snap;
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::atomic<int> g_pendingCommand{static_cast<int>(MediaCommand::None)};
std::atomic<double> g_pendingSeek{-1.0};  // seconds, < 0 = none

void Run() {
    MediaBridge bridge;
    Logf("MEDIA Linux/MPRIS backend: asking coach-mpris-bridge at %ls", bridge.Base().c_str());

    double seekTarget = 0;
    auto seekTime = std::chrono::steady_clock::now() - std::chrono::hours(1);
    bool holdPlaying = false, heldValue = false;
    auto holdUntil = std::chrono::steady_clock::now();
    bool lastPlaying = false;
    bool bridgeOk = true;
    auto fastPollUntil = std::chrono::steady_clock::now();
    int tick = 0;

    while (!g_stop) {
        auto command = static_cast<MediaCommand>(g_pendingCommand.exchange(static_cast<int>(MediaCommand::None)));
        if (command != MediaCommand::None) {
            bool ok = bridge.Command(command);
            Logf("MEDIA command %d -> %s", static_cast<int>(command), ok ? "ok" : "refused or bridge not running");
            fastPollUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            if (ok && command == MediaCommand::PlayPause) {
                holdPlaying = true;
                heldValue = !lastPlaying;
                holdUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
            }
        }
        const double seek = g_pendingSeek.exchange(-1.0);
        if (seek >= 0) {
            bool ok = bridge.Seek(seek);
            seekTarget = seek;
            seekTime = std::chrono::steady_clock::now();
            Logf("MEDIA seek to %.1fs -> %s", seek, ok ? "ok" : "refused or bridge not running");
        }

        MediaSnapshot next;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            next = g_snap;  // keeps serials and the cover between polls
        }

        const bool ok = bridge.Poll(next, GetSettings().appFilter);
        if (ok != bridgeOk) {
            bridgeOk = ok;
            Logf(ok ? "MEDIA bridge reachable" : "MEDIA bridge not reachable (is coach-mpris-bridge running?)");
        }
        if (!ok) {
            if (next.hasSession) Logf("MEDIA no active player");
            next.hasSession = false;
            next.playing = false;
        } else if (next.hasSession) {
            if (holdPlaying) {
                if (next.playing == heldValue || std::chrono::steady_clock::now() > holdUntil) holdPlaying = false;
                else next.playing = heldValue;
            }
            if (next.playing != lastPlaying) {
                lastPlaying = next.playing;
                Logf("MEDIA playback state: %s", next.playing ? "playing" : "paused");
            }
            {
                const double since = std::chrono::duration<double>(next.sampledAt - seekTime).count();
                const double expected = seekTarget + (next.playing ? since : 0.0);
                if (since < 1.5 && std::fabs(next.position - expected) > 2.5) next.position = expected;
            }
            if (tick % 60 == 0) Logf("MEDIA position %.1fs of %.1fs", next.position, next.duration);
        }
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            g_snap = std::move(next);
        }
        ++tick;
        // Twice a second (five times right after a click), but react to a button press within ~50 ms.
        // When the bridge is down, only check every few seconds.
        const int steps = !bridgeOk ? 100 : std::chrono::steady_clock::now() < fastPollUntil ? 3 : 10;
        for (int i = 0; i < steps && !g_stop && g_pendingCommand.load() == static_cast<int>(MediaCommand::None) &&
                        g_pendingSeek.load() < 0;
             ++i) {
            Sleep(50);
        }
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
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snap.position = std::max(0.0, seconds);
    g_snap.sampledAt = std::chrono::steady_clock::now();
}

MediaSnapshot MediaGetSnapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_snap;
}

}  // namespace ep
