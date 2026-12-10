#pragma once
#include "common.h"

#include "announce_text.h"

#include <string>

namespace ep {

// The cities of the map (city_names_data.inc, made by tools/gen_city_names.py from the game files): the language
// spoken there, the local name and the game's own translations of the name.
//
// A city is found by its telemetry id ("munchen") or by the name the game sends (any game language, upper/lower case
// and accents ignored: bus stops arrive as "Tekirdag" for Tekirdağ). -1 = not in the table (map DLC newer than the
// table, map mod, ...): then the name the game sent is used as it is.
int CityFind(const std::string& id, const std::wstring& name);

// Language spoken at the city; base empty = none the announcements have (Iceland, Albania, Kosovo).
AnnounceLang CityLanguage(int city);

// The city's name in an announcement language (the game's translation for that language, else the local name).
std::wstring CityNameIn(int city, const AnnounceLang& lang);

// Name for the displays (passenger TV, CarPlay screen): the local name while the game's option "translate city
// names" is off (profile config g_name_localization 0), else the name as the game sent it.
std::wstring CityDisplayName(const std::wstring& name, const std::string& id = {});

}  // namespace ep
