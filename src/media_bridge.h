#pragma once
#include "media.h"

#include <string>

namespace ep {

// Client of the native helper `coach-mpris-bridge` (KoJesko/ets2-local-radio, linux/bridge/; shared with
// EtsNowPlaying). The Linux/Proton build gets all of its media from it (media_mpris.cpp). The Windows build uses
// it too when one runs on this PC (media.cpp), because the bridge adds what the Windows media controls don't have:
// Local Radio's station, logo and SongRec (Shazam) song, and ⏮ ⏭ switching the station.
//
// Protocol (plain HTTP on 127.0.0.1, port from CNP_BRIDGE_PORT or 8332):
//   GET /nowplaying?filter=<app_filter>   -> "key=value" lines: has, app, title, artist, album, playing,
//                                            duration, position, cover (cover id, changes with the image)
//   GET /cover                            -> the current cover image bytes (PNG/JPEG), 404 if none
//   GET /cmd/previous | /cmd/playpause | /cmd/next
//   GET /seek?s=<seconds>
class MediaBridge {
public:
    MediaBridge();
    const std::wstring& Base() const { return base_; }
    int Port() const { return port_; }

    // Asks the bridge what plays and fills `next` (whose serials and cover are kept from the previous poll).
    // Returns false when the bridge does not answer like one; `next` is then left alone.
    bool Poll(MediaSnapshot& next, const std::string& filter, int timeoutMs = 1500);
    bool Command(MediaCommand command);
    bool Seek(double seconds);
    // Forget the last track and cover, so the next Poll announces both again and replaces the cover another source
    // left in the snapshot (even when the bridge has none).
    void Reset() {
        trackKey_.clear();
        coverId_ = kCoverUnknown;
        hadPlayer_ = false;
    }

private:
    static constexpr const char* kCoverUnknown = "\x01";  // never a cover id the bridge sends
    int port_;  // before base_, which is built from it
    std::wstring base_;
    std::string trackKey_;
    std::string coverId_ = kCoverUnknown;
    bool hadPlayer_ = false;  // the last answer named a player (for the "no active player" log line)
};

}  // namespace ep
