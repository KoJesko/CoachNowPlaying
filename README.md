# CoachNowPlaying

> **🐧 Linux (Proton):** this fork's `linux` branch adds a Linux build. The music page shows whatever your system plays, including song + station on [ETS2/ATS Local Radio](https://github.com/Koenvh1/ets2-local-radio) ([Linux port](https://github.com/KoJesko/ets2-local-radio)), with songs identified by Shazam when the station doesn't send them. See **[linux/README.md](linux/README.md)**.

Optional ETS2 plugin for the Steam Workshop mod **"CarPlay-Style Infotainment for Coaches"** (Coaches DLC).
*English below · Deutsch weiter unten*

## Which plugin and mod

CoachNowPlaying is for coaches. For trucks, ATS and the ATS Road Trip cars use **[EtsNowPlaying 2](https://github.com/KoJesko/EtsNowPlaying)**,
which is built on this plugin (it is also kept here as the branch [`etsnowplaying`](../../tree/etsnowplaying), updated
from EtsNowPlaying every hour; commit to EtsNowPlaying, not to that branch).

```mermaid
flowchart TD
    start(["Which game?"]) --> ets2{"ETS2: what do you drive?"}
    start --> atsp["ATS<br/>Plugin: EtsNowPlaying"]

    ets2 -- "coach" --> extras{"Do you want the coach extras?<br/>(stop announcements, passenger TV)"}
    extras -- "yes" --> cnp["Plugin: CoachNowPlaying"]
    extras -- "no" --> etsnpc["Plugin: EtsNowPlaying"]
    cnp --> ctmp{"Coach on TruckersMP?"}
    etsnpc --> ctmp
    ctmp -- "yes (no Workshop mods)" --> cnomod["No mod: picture on the<br/>game's own cab screen"]
    ctmp -- "no" --> coaches["Mod: [Coaches] Car Play"]

    ets2 -- "truck" --> etsnpt["Plugin: EtsNowPlaying"]
    etsnpt --> ttmp{"Truck on TruckersMP?"}
    ttmp -- "yes (no Workshop mods)" --> tnomod["No mod: picture on the<br/>game's own cab screen"]
    ttmp -- "no" --> trucks["Mod: [Trucks] Car Play"]

    atsp --> atstmp{"ATS on TruckersMP?"}
    atstmp -- "yes (no mods)" --> atsnomod["No mod: picture on the<br/>game's own cab screen"]
    atstmp -- "no" --> ats{"What do you drive?"}
    ats -- "Road Trip car<br/>(F-150, Bronco, Challenger, RAM 1500)" --> rt["Mod: EtsNowPlaying Road Trip screens<br/>(tools/gen_roadtrip_mod.py)"]
    ats -- "truck or other car" --> atsnomod2["No mod: picture on the<br/>game's own cab screen"]
```

Only one of the two plugins can be in a game's `plugins` folder, so the plugin is chosen per game and the mod per
vehicle. If you drive both trucks and coaches in ETS2, either plugin works with both CarPlay mods; CoachNowPlaying
adds the coach extras. The Road Trip screens mod is made
by `tools/gen_roadtrip_mod.py` in EtsNowPlaying. Every way keeps the backup camera: the CarPlay mods leave the game's
park camera page alone, and without a mod the game's own screen shows while you reverse.

## What it adds
- **Music page** and **"now playing" bar** on the map page for the in-game radio (song, artist, cover, station logo).
  With the in-game radio off, both show what the system plays instead (Spotify, Music Assistant, ETS2/ATS Local
  Radio, ...), see [Music players and Local Radio](#music-players-and-local-radio).
- **Arrival time as a real clock time** – the game's own field shows the remaining travel time ("25:08");
  the plugin shows e.g. `22:52 +1` (tomorrow). On bus lines this is the arrival at the final stop.
- **Next stop** (bus lines, CarPlay mod 0.8.2+): a second chip under the arrival time with the name of the next stop and
  the arrival time there. The game's navigation leads to the final stop, so this time is estimated from the timetable.
- **Speed limit digits** on the sign, read from the telemetry.
- **Passenger TV** (MAN Lion's Coach): destination, arrival time, remaining distance, clock, progress bar and
  "Next stop" shortly before arrival, on the TV at the front ceiling - in the language of the game with English
  below (40 languages).
- **Announcements** in coaches: about 5 minutes before **every stop of a bus line** (and before the destination) a
  soft chime and a natural voice announce the stop by name in the **language of the game** ("… our next stop:
  Tekirdağ", "Ladies and gentlemen, we will arrive in Istanbul …"), sounding like
  the driver at the microphone. Uses [Piper](https://github.com/rhasspy/piper) (offline) with one voice per language:
  bg, ca, cs, da, de, el, en (UK/US), es (ES/Latin America), et, eu, fi, fr, hu, it, ka, ko, lv, nl (NL/BE), no, pl,
  pt (PT/BR), ro, ru, sk, sl, sr, sv, tr, uk, vi, zh. For Galician, Croatian, Japanese, Lithuanian and Macedonian the
  Windows voice of that language is used if installed, else English.
  Optionally in the **language of the country** the bus drives to, or **two languages** (local + yours, like real
  coaches: "Nächster Halt: München … Next stop: Munich"), each naming the city the way that language does.
- **Local city names** on the passenger TV and the CarPlay screen when the game's option to translate city names is
  off (the game's telemetry always sends translated names).
- **Start-up animation** on the CarPlay screen (mod 0.7.0 or newer): when the bus is switched on (not when the
  screen comes back from the black OFF page), four dots circle and merge into the ROADWORKS logo before the page shows.
- **Number plate on the rear luggage box** (mod "Rear Luggage Box for MAN Lion's Coach"): the game only shows the plate
  on the bus itself (hidden behind the box), so the plugin draws the bus's plate onto the box – text and country from
  the telemetry (EU band with stars and country code, yellow for UK).

The mods work without the plugin; these extras need it.

## Download & install
1. Download **`CoachNowPlaying_v*.zip`** from [Releases](../../releases).
2. Close the game.
3. Copy `CoachNowPlaying.dll` **and the folder `CoachNowPlaying_piper`** to
   `...\Steam\steamapps\common\Euro Truck Simulator 2\bin\win_x64\plugins\` (create the `plugins` folder if it does not
   exist). The folder is only needed for the voice announcements; it contains the German and British English voice.
4. Other languages: download **`CoachNowPlaying_voice_<language>.zip`** (e.g. `..._voice_fr_FR.zip`, about 56 MB each)
   for the language you play in and extract it into the same `plugins` folder (it adds a file to
   `CoachNowPlaying_piper\voice`). Without it the announcement uses the Windows voice of that language, else English.
5. Start the game and confirm the message about plugins / advanced SDK features.

Load only one of CoachNowPlaying and EtsNowPlaying per game, see [Which plugin and mod](#which-plugin-and-mod).

## Controls
- Pages: the **"Infotainment Display Mode"** key.
- Radio: the game's own radio keys.
- Cabin screens cannot be clicked.

## Settings & privacy
`Documents\Euro Truck Simulator 2\CoachNowPlaying\CoachNowPlaying.ini` is created on the first start; the log is
`diag.log` in the same folder. With `[radio] cover_lookup=1` (default) the current radio song title and station name are
sent to iTunes Search, Deezer and radio-browser.info to find covers / logos. Set `cover_lookup=0` to switch this off.
No accounts, no tracking.

Announcements: section `[announce]` – `enabled` (1/0), `minutes` (real minutes before arrival, default 5), `volume`
(0..200, default 100; above 100 louder with a soft limiter), `language` (`auto` = language of the game; or codes such as `fr`, `pt_br`; several with commas,
e.g. `auto,en` = first in the game's language, then in English; `local` = the language of the country of the next stop
or destination; `dual` = `local,auto`: in the local language, then in the game's, once where both are the same). Each
announcement names the city in its own language ("München" in German, "Munich" in English), from the game's own city
names. Countries whose language has no announcement text (Iceland, Albania, Kosovo) and cities of map mods are
announced in the game's language only. Only the voices in `CoachNowPlaying_piper\voice` are
needed for the languages you use - the others can be deleted (about 60 MB each). The sound plays through Windows, not
through the game's volume settings.

**Convoy:** if joining a Convoy session fails with "DLCs do not match", set `[radio] stream_titles=0` in the INI.
The radio info (music page, now playing bar) is then off; arrival time and speed limit keep working.

## Music players and Local Radio
With the in-game radio off, the music page and the map bar show what the system plays, with title, cover, progress
bar and buttons: on Windows from the Windows media controls (any player by default; `[media] app_filter` = part of a
player's name to show only that one), on Linux/Proton from `coach-mpris-bridge`.

[ETS2/ATS Local Radio](https://github.com/KoJesko/ets2-local-radio) in a browser is always shown, whatever
`app_filter` says. On Windows the plugin finds its tab by the page title "ETS2/ATS Local Radio", asks Local Radio's
server (`http://127.0.0.1:8330`, or `LOCAL_RADIO_URL`) for the station and its logo (`/nowplaying/`), and ⏮ ⏭ switch
the station (`/control/`). Servers without those show the tab as "ETS2/ATS Local Radio" and ⏮ ⏭ go to the browser.

The song on a Local Radio station (stream titles, or SongRec/Shazam when the station sends none) comes from
`coach-mpris-bridge` (in Local Radio's repository). When it runs on the Windows PC too (port 8332, or
`CNP_BRIDGE_PORT`) and names a player, the plugin shows that player like the Linux build; `diag.log` then says
`MEDIA showing coach-mpris-bridge's player`. Otherwise the Windows media controls. `[media] bridge=0` (not in the
INI by default) never asks the bridge. Only 127.0.0.1 is contacted for this.

## How it works
Unlike EtsNowPlaying it does **not patch game code**. The mod ships transparent placeholder textures with unusual sizes
(`/material/ui/cpc_np/*.dds`); a Direct3D 11 hook recognises them and shows the plugin's own textures in their place.
Telemetry comes from the official SCS SDK. A game update therefore rarely breaks it.

## Build
`build.bat` – needs Visual Studio or the Build Tools with the "Desktop development with C++" workload.

## Credits & license
Based on [EtsNowPlaying](https://github.com/jxhnch/EtsNowPlaying) by jxhnch, MIT License (see `LICENSE`).
Includes MinHook and the SCS SDK headers, see `THIRD_PARTY_NOTICES.md`. The release ZIP also contains Piper (MIT),
ONNX Runtime (MIT), eSpeak NG (GPL-3.0) and the Piper voices (licenses per voice), see `THIRD_PARTY_NOTICES.md`.
Not affiliated with SCS Software, Apple, Deezer or TruckersMP. Use at your own risk.

---

## Deutsch

Optionales Plugin für die Workshop-Mod **„CarPlay-Style Infotainment for Coaches“**.

**Welches Plugin, welche Mod:** siehe das Diagramm unter [Which plugin and mod](#which-plugin-and-mod). Für Lkw, ATS und
die Road-Trip-Autos gibt es [EtsNowPlaying 2](https://github.com/KoJesko/EtsNowPlaying), das auf diesem Plugin aufbaut.
Pro Spiel nur eines der beiden Plugins laden.

**Installation:** Spiel schließen → `CoachNowPlaying.dll` aus der ZIP unter [Releases](../../releases) nach
`...\Euro Truck Simulator 2\bin\win_x64\plugins\` kopieren, dazu den Ordner `CoachNowPlaying_piper` (Stimmen für die
Ansagen, Deutsch und Englisch). Für andere Sprachen zusätzlich `CoachNowPlaying_voice_<Sprache>.zip` in denselben
`plugins`-Ordner entpacken → beim nächsten Start die Plugin-Meldung bestätigen.

**Bringt:** Musik-Seite und „Läuft gerade“-Leiste fürs Ingame-Radio (nur sichtbar, wenn das Radio läuft), echte Ankunftsuhrzeit statt Restzeit,
Tempolimit-Zahl im Schild, Live-Fahrgastanzeige auf dem Fernseher im MAN Lion's Coach (Ziel, Ankunft, Fortschritt,
„Nächster Halt“) eine zweite Ankunftskarte „Nächster Halt“ bei Bus-Linien (ab Mod 0.8.2) und eine Ansage etwa 5 Minuten vor jeder
Haltestelle und dem Ziel mit Ortsnamen, Gong und natürlicher Stimme in der Sprache des Spiels
(Piper, offline, 34 Sprachen). Einstellungen unter `[announce]` in der INI (an/aus, Minuten, Lautstärke, `language` –
z. B. `auto,en` für erst Spielsprache, dann Englisch; `local` = Sprache des Landes der nächsten Haltestelle; `dual` =
`local,auto`, also wie in echten Reisebussen erst in der Landessprache, dann in der Spielsprache, jeweils mit dem Ortsnamen
dieser Sprache: „München“ / „Munich“). Ist im Spiel „Städtenamen übersetzen“ aus, zeigen Fernseher und CarPlay die
Ortsnamen in der Landessprache. Dazu eine Startanimation auf dem
CarPlay-Bildschirm (ab Mod 0.7.0), wenn der Bus eingeschaltet wird (nicht mehr, wenn das Display von der schwarzen Seite wieder
angeht). Mit der Mod „Rear Luggage Box for MAN Lion's Coach“ zeichnet das Plugin außerdem das Kennzeichen des Busses auf
die Heckbox (das Spiel zeigt es nur am Bus selbst).

**Steuerung:** Seiten mit „Infotainment Display Mode“, Radio mit den Radio-Tasten des Spiels.

**Convoy:** Kommt beim Beitreten „DLCs stimmen nicht überein“, in der INI `[radio] stream_titles=0` setzen. Dann fehlen
nur die Radio-Infos.

**Datenschutz:** Für Cover und Senderlogos werden Songtitel und Sendername an iTunes, Deezer und radio-browser.info
geschickt. Abschalten: `cover_lookup=0` in `Dokumente\Euro Truck Simulator 2\CoachNowPlaying\CoachNowPlaying.ini`.

# Think before you mod:
I can answer any question you may have about the workings of the code, why it was coded the way it was, and why it needs to run the way it does. This includes longevity concerns. You may ask in the issues section of GitHub. I am open to constructive criticism and forks (according to license). Bring it on!
