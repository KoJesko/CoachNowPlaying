#include "city_names.h"

#include "log.h"
#include "text_util.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#include <vector>

namespace ep {
namespace {

struct Row {
    const char* id;
    const char* country;
    const char* lang;    // announcement language of the city ("" = none)
    const char* local;   // local name (UTF-8)
    const char* names;   // "de_de=...|ja_jp=..." names in the game languages that differ from the local one
};
const Row kRows[] = {
#include "city_names_data.inc"
};

struct City {
    std::string id;
    AnnounceLang lang;
    std::wstring local;
    std::map<std::wstring, std::wstring> names;  // game locale code ("de_de") -> name
};

std::once_flag g_once;
std::vector<City> g_cities;
std::unordered_map<std::string, int> g_byId;
std::unordered_map<std::wstring, int> g_byName;  // folded name -> city (first one wins)
std::set<std::wstring> g_locales;                // game locale codes that occur in the table ("de_de", ...)

// Lower case without accents, for matching the names the game sends ("Tekirdag" = "Tekirdağ", "ISTANBUL" = "İstanbul").
std::wstring Fold(const std::wstring& s) {
    std::wstring d = s;
    const int n = FoldStringW(MAP_COMPOSITE, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n > 0) {
        d.assign(static_cast<size_t>(n), L'\0');
        FoldStringW(MAP_COMPOSITE, s.c_str(), static_cast<int>(s.size()), d.data(), n);
    }
    std::wstring out;
    out.reserve(d.size());
    for (wchar_t c : d) {
        if (c >= 0x0300 && c <= 0x036F) continue;  // combining accents
        switch (c) {  // letters that do not decompose
            case L'ł': case L'Ł': out += L'l'; continue;
            case L'ø': case L'Ø': out += L'o'; continue;
            case L'đ': case L'Đ': case L'ð': case L'Ð': out += L'd'; continue;
            case L'ı': out += L'i'; continue;
            case L'ß': out += L"ss"; continue;
            case L'æ': case L'Æ': out += L"ae"; continue;
            case L'œ': case L'Œ': out += L"oe"; continue;
            case L'þ': case L'Þ': out += L"th"; continue;
            default: break;
        }
        if (iswspace(c) || c == L'-' || c == L'\'' || c == L'.') { if (out.empty() || out.back() != L' ') out += L' '; continue; }
        out += static_cast<wchar_t>(towlower(c));
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    while (!out.empty() && out.front() == L' ') out.erase(out.begin());
    return out;
}

AnnounceLang ParseLang(const std::string& code) {
    AnnounceLang l;
    const size_t u = code.find('_');
    l.base = ToWide(code.substr(0, u));
    if (u != std::string::npos) l.region = ToWide(code.substr(u + 1));
    return l;
}

void Load() {
    g_cities.reserve(std::size(kRows));
    for (const Row& r : kRows) {
        City c;
        c.id = r.id;
        c.lang = ParseLang(r.lang);
        c.local = ToWide(r.local);
        const std::wstring names = ToWide(r.names);
        size_t s = 0;
        while (s < names.size()) {
            size_t e = names.find(L'|', s);
            if (e == std::wstring::npos) e = names.size();
            const size_t eq = names.find(L'=', s);
            if (eq != std::wstring::npos && eq < e) c.names[names.substr(s, eq - s)] = names.substr(eq + 1, e - eq - 1);
            s = e + 1;
        }
        const int idx = static_cast<int>(g_cities.size());
        g_byId.emplace(c.id, idx);
        g_byName.emplace(Fold(c.local), idx);
        for (const auto& n : c.names) {
            g_byName.emplace(Fold(n.second), idx);
            g_locales.insert(n.first);
        }
        g_cities.push_back(std::move(c));
    }
    Logf("CITY table: %zu cities, %zu names", g_cities.size(), g_byName.size());
}

const City* Get(int city) {
    std::call_once(g_once, Load);
    return city >= 0 && city < static_cast<int>(g_cities.size()) ? &g_cities[static_cast<size_t>(city)] : nullptr;
}

// The game's "translate city names" option of the profile in use (the profile config.cfg written last).
bool GameTranslatesNames() {
    static std::mutex mx;
    static unsigned long long checked = 0;
    static bool translate = true;
    std::lock_guard<std::mutex> lock(mx);
    const unsigned long long now = GetTickCount64();
    if (checked && now - checked < 20000) return translate;
    checked = now;
    std::wstring newest;
    FILETIME newestTime{};
    for (const wchar_t* sub : {L"\\profiles\\", L"\\steam_profiles\\"}) {
        const std::wstring dir = GameDocsDir() + sub;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
            const std::wstring cfg = dir + fd.cFileName + L"\\config.cfg";
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (!GetFileAttributesExW(cfg.c_str(), GetFileExInfoStandard, &a)) continue;
            if (newest.empty() || CompareFileTime(&a.ftLastWriteTime, &newestTime) > 0) {
                newest = cfg;
                newestTime = a.ftLastWriteTime;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    bool value = true;
    if (!newest.empty()) {
        if (FILE* f = _wfopen(newest.c_str(), L"rb")) {
            std::string cfg;
            char buf[65536];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) cfg.append(buf, n);
            fclose(f);
            const char* key = "uset g_name_localization \"";
            const size_t p = cfg.find(key);
            if (p != std::string::npos) value = cfg[p + strlen(key)] != '0';
        }
    }
    if (value != translate) Logf("CITY names: game option 'translate city names' %s", value ? "on" : "off (local names)");
    translate = value;
    return translate;
}

}  // namespace

int CityFind(const std::string& id, const std::wstring& name) {
    Get(-1);
    if (!id.empty()) {
        const auto it = g_byId.find(id);
        if (it != g_byId.end()) return it->second;
    }
    if (!name.empty()) {
        const auto it = g_byName.find(Fold(name));
        if (it != g_byName.end()) return it->second;
    }
    return -1;
}

AnnounceLang CityLanguage(int city) {
    const City* c = Get(city);
    return c ? c->lang : AnnounceLang{};
}

std::wstring CityNameIn(int city, const AnnounceLang& lang) {
    const City* c = Get(city);
    if (!c) return L"";
    // The game locale for this language: the same code ("pt_br", "en_us"), else <base>_<base> ("de_de"; "sr_sr" is the
    // Cyrillic one, like the Serbian texts), else the first of the language ("en_gb", "zh_cn", "ka_ge"). A locale
    // without an entry names the city like the locals do.
    std::wstring code = lang.Code();
    if (!g_locales.count(code)) {
        code = lang.base + L"_" + lang.base;
        if (!g_locales.count(code)) {
            code.clear();
            for (const auto& l : g_locales)
                if (l.rfind(lang.base + L"_", 0) == 0) { code = l; break; }
        }
    }
    const auto it = c->names.find(code);
    return it != c->names.end() ? it->second : c->local;
}

std::wstring CityDisplayName(const std::wstring& name, const std::string& id) {
    if (name.empty() || GameTranslatesNames()) return name;
    const City* c = Get(CityFind(id, name));
    return c ? c->local : name;
}

}  // namespace ep
