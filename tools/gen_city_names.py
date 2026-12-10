#!/usr/bin/env python3
"""Generates src/city_names_data.inc: every ETS2 city with its country's language, its local name and its name in each
game language. Used by the [announce] language "local" (announce in the language of the country the bus drives to) and
to show local city names when the game's "translate city names" option is off.

    python3 tools/gen_city_names.py "<.../Euro Truck Simulator 2>" [src/city_names_data.inc]

Reads def.scs and every dlc_*.scs (def/city/*.sui, def/country/*.sui) and locale.scs (locale/<lang>/localization.sui)
directly (scs_hashfs.py, standard library only). Cities of map DLCs that are not installed are not in the table; the
plugin then keeps the name the game sends. Re-run after a map DLC release.
"""
import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scs_hashfs  # noqa: E402

# Language of the announcements in a country ("" = no announcement text in the plugin for that language: "local"
# then falls back to the game's language).
COUNTRY_LANG = {
    'albania': '', 'austria': 'de', 'belgium': 'nl', 'bosnia': 'hr', 'bulgaria': 'bg', 'croatia': 'hr', 'czech': 'cs',
    'denmark': 'da', 'estonia': 'et', 'finland': 'fi', 'france': 'fr', 'germany': 'de', 'greece': 'el',
    'hungary': 'hu', 'iceland': '', 'italy': 'it', 'kosovo': '', 'latvia': 'lv', 'lithuania': 'lt',
    'luxembourg': 'fr', 'macedonia': 'mk', 'montenegro': 'sr', 'netherlands': 'nl', 'norway': 'no', 'poland': 'pl',
    'portugal': 'pt', 'romania': 'ro', 'russia': 'ru', 'serbia': 'sr', 'slovakia': 'sk', 'slovenia': 'sl',
    'spain': 'es', 'sweden': 'sv', 'switzerland': 'de', 'turkey': 'tr', 'uk': 'en',
}
# Cities whose language differs from their country's (Wallonia and Brussels, French-speaking Switzerland, Ticino).
CITY_LANG = {
    'brussel': 'fr', 'liege': 'fr', 'charleroi': 'fr', 'namur': 'fr', 'mons': 'fr',
    'geneve': 'fr', 'lausanne': 'fr', 'neuchatel': 'fr', 'lugano': 'it', 'bellinzona': 'it',
}


def sii_string(raw):
    """Value of a SII string literal (between the quotes)."""
    def esc(m):
        s = m.group(1)
        if s.startswith('x'):
            return chr(int(s[1:], 16))
        return s
    return re.sub(r'\\(x[0-9a-fA-F]{2}|.)', esc, raw)


def field(text, name):
    m = re.search(r'^\s*' + name + r'\s*:\s*"((?:[^"\\]|\\.)*)"', text, re.M)
    if m:
        return sii_string(m.group(1))
    m = re.search(r'^\s*' + name + r'\s*:\s*([^\s#]+)', text, re.M)
    return m.group(1) if m else None


def load_cities(game):
    archives = [os.path.join(game, 'def.scs')] + sorted(glob.glob(os.path.join(game, 'dlc_*.scs')))
    cities = {}
    for path in archives:
        try:
            a = scs_hashfs.HashFs(path)
        except (ValueError, OSError):
            continue
        names = a.listdir('def/city') if a.has('def/city') else None
        for n in names or []:
            if not n.endswith('.sui'):
                continue
            t = a.read('def/city/' + n).decode('utf-8-sig')
            m = re.search(r'city_data\s*:\s*city\.(\w+)', t)
            if not m:
                continue
            key = (field(t, 'city_name_localized') or '').strip('@')
            cities[m.group(1)] = {
                'local': field(t, 'city_name') or m.group(1),
                'key': key,
                'country': (field(t, 'country') or '').lower(),
                'archive': os.path.basename(path),
            }
    return cities


def load_locales(game):
    a = scs_hashfs.HashFs(os.path.join(game, 'locale.scs'))
    out = {}
    for d in a.listdir('locale') or []:
        if not d.startswith('/'):
            continue
        lang = d[1:]
        raw = a.read('locale/' + lang + '/localization.sui')
        if not raw:
            continue
        text = raw.decode('utf-8-sig', 'replace')
        out[lang] = {k: sii_string(v) for k, v in
                     re.findall(r'key\[\]:\s*"((?:[^"\\]|\\.)*)"\s*\n\s*val\[\]:\s*"((?:[^"\\]|\\.)*)"', text)}
    return out


def c_str(s):
    return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    game = sys.argv[1]
    out_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), '..', 'src', 'city_names_data.inc')
    cities = load_cities(game)
    locales = load_locales(game)
    unknown = sorted({c['country'] for c in cities.values()} - set(COUNTRY_LANG))
    if unknown:
        sys.exit('countries without a language in COUNTRY_LANG: ' + ', '.join(unknown))
    lines = []
    for cid in sorted(cities):
        c = cities[cid]
        lang = CITY_LANG.get(cid, COUNTRY_LANG[c['country']])
        names = []
        for code in sorted(locales):
            v = locales[code].get(c['key'])
            if v and v != c['local']:
                names.append(code + '=' + v)
        if any('|' in n or '\n' in n for n in names):
            sys.exit('separator in a city name: ' + cid)
        lines.append('    {%s, %s, %s, %s, %s},' % (c_str(cid), c_str(c['country']), c_str(lang), c_str(c['local']),
                                                     c_str('|'.join(names))))
    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('// Generated by tools/gen_city_names.py from the game files - do not edit by hand.\n')
        f.write('// %d cities, %d game languages. Columns: city id, country, announcement language ("" = none),\n'
                % (len(lines), len(locales)))
        f.write('// local name, names in the game languages that differ from the local one ("de_de=...|ja_jp=...").\n')
        f.write('\n'.join(lines) + '\n')
    print('%d cities, %d languages -> %s (%d bytes)' % (len(lines), len(locales), out_path, os.path.getsize(out_path)))


if __name__ == '__main__':
    main()
