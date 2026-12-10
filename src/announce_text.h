#pragma once
#include "common.h"

#include <string>
#include <vector>

namespace ep {

// Language of an arrival announcement: base = "de", region = "de" / "gb" / "br" ... (lower case, may be empty).
struct AnnounceLang {
    std::wstring base, region;
    std::wstring Code() const { return region.empty() ? base : base + L"_" + region; }
};

// [announce] language: comma separated list, "auto" = the game's language (config.cfg g_lang), e.g. "auto", "fr",
// "auto,en". "local" = the language spoken where the bus is going (local: that stop's language, nullptr or empty
// base = unknown or one the announcements don't have: the entry is left out). "dual" = "local,auto". The same
// language twice is announced once. Unknown languages fall back to English. Never empty (game's language).
std::vector<AnnounceLang> AnnounceLanguages(const std::wstring& setting, const AnnounceLang* local = nullptr);

// The announcement in that language ("Ladies and gentlemen, we will arrive in <dest> ...", wish by the hour).
// intermediate = before a stop that is not the end of a bus line ("our next stop: <dest>"; no thanks / wish).
std::wstring AnnounceText(const AnnounceLang& lang, const std::wstring& dest, int hour, bool intermediate = false);
bool HaveAnnounceText(const std::wstring& base);

// The language set in the game (config.cfg g_lang, else g_lang_init, else Windows).
AnnounceLang CurrentGameLanguage();

// Piper voice file for the language in <dir>\voice (best region match), "" = none.
std::wstring PiperVoiceFile(const std::wstring& dir, const AnnounceLang& lang);

}  // namespace ep
