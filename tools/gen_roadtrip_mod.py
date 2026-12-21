#!/usr/bin/env python3
"""Builds EtsNowPlaying_RoadTrip.scs: the music page and the now-playing bar on the infotainment screens of the
American Truck Simulator Road Trip cars, for the EtsNowPlaying plugin.

ATS has no CarPlay mod like ETS2's "[Trucks] Car Play" / "[Coaches] Car Play", which carry the plugin's placeholder
textures (/material/ui/cpc_np/*.dds, recognised by their unusual sizes). This script makes the ATS counterpart from
the game's own files on this computer: it reads each Road Trip car's screen layout (ui/dashboard/*_gps*.sii) from
dlc_rt_ford.scs / dlc_rt_dodge.scs and only ADDS elements to it:

  * map page (UI group id 100): the now-playing dock on the screen's bottom bar, full width (transparent while nothing plays);
  * one page becomes the music page (group 300 where the car has four pages, else 200): the plugin's picture over the
    whole free area (np_a<k>.dds, its width tells the plugin the shape), transparent until the plugin draws on it. While reversing in one of these cars the
    plugin leaves it transparent, so the camera page shows.

The park/backup camera pages (groups 910 and 911, shown by the game in reverse) and everything else stay exactly as
the game has them, so the camera keeps working. Because the output is made from the installed game, nothing of the
game is stored in this repository, and re-running the script after a game update picks up SCS's changes.

Usage:
  python3 tools/gen_roadtrip_mod.py                      # find ATS and its Documents folder, write into its mod folder
  python3 tools/gen_roadtrip_mod.py --game-dir "<ATS>" --out "<file.scs>"
  python3 tools/gen_roadtrip_mod.py --check              # only build and validate, write nothing

Then enable "EtsNowPlaying Road Trip screens" in the game's Mod Manager. Standard library only.
"""
import argparse
import io
import os
import re
import struct
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from scs_hashfs import HashFs  # noqa: E402

MOD_VERSION = "1.3.2"
ATS_APPID = "270880"

# Vehicles with an infotainment screen, by DLC archive. Cars without one (Mustang 1967, Charger 1970, Viper GTS,
# Crown Victoria with the shared /ui/gps.sii) are left alone: changing /ui/gps.sii would change every truck too.
VEHICLES = {
    "dlc_rt_ford.scs": ["ford.f150_23", "ford.bronco_24"],
    "dlc_rt_dodge.scs": ["dodge.challengr_23", "ram.1500_25"],
}

# The plugin's placeholders: BC3, one mip, 1996 high, told apart by their width (see src/eta_screen.cpp and
# src/screen_assets.h). Same folder and names as the ETS2 CarPlay mods, so one plugin works with all of them.
PLACEHOLDERS = {"dock": 108, "docktall": 116, "dockseat": 124}  # the dock; docktall for a tall (portrait) screen
# The music page fills each car's free screen area; its placeholder np_a<k> is 400 + 4k wide, k = round(shape x 50),
# shape = width / height of the element. The plugin reads the shape from that width (src/screen_assets.h).
SHAPE_BASE = 400
PH_HEIGHT = 1996
PH_DIR = "/material/ui/cpc_np"

DOCK_ASPECT = 1344 / 96      # the now-playing dock: the plugin's texture is 1344 x 96 ...
DOCK_TALL_ASPECT = 768 / 108  # ... and 768 x 108 on a tall screen
DOCK_SEAT_ASPECT = 1344 / 136  # seated under a taller selected tab: text in the top 96 rows, the bottom plain



# ---- placeholder files -------------------------------------------------------------------------------------------
def dds_bc3_blank(width, height):
    """A fully transparent BC3 (DXT5) texture with one mip level, legacy DDS header."""
    blocks = ((width + 3) // 4) * ((height + 3) // 4)
    data_size = blocks * 16
    hdr = bytearray(128)
    hdr[0:4] = b"DDS "
    struct.pack_into("<I", hdr, 4, 124)                      # header size
    struct.pack_into("<I", hdr, 8, 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000)  # caps height width pixelformat mipcount linearsize
    struct.pack_into("<I", hdr, 12, height)
    struct.pack_into("<I", hdr, 16, width)
    struct.pack_into("<I", hdr, 20, data_size)               # linear size
    struct.pack_into("<I", hdr, 28, 1)                       # mip count
    struct.pack_into("<I", hdr, 76, 32)                      # pixel format size
    struct.pack_into("<I", hdr, 80, 0x4)                     # DDPF_FOURCC
    hdr[84:88] = b"DXT5"
    struct.pack_into("<I", hdr, 108, 0x1000)                 # DDSCAPS_TEXTURE
    return bytes(hdr) + bytes(data_size)                     # all-zero blocks: alpha 0 everywhere


def tobj(dds_path):
    """Texture object pointing at one .dds (2D, clamp), same layout as the CarPlay mods' placeholders."""
    p = dds_path.encode("ascii")
    head = bytearray(48)
    head[0:4] = bytes([0x01, 0x0A, 0xB1, 0x70])
    struct.pack_into("<I", head, 0x14, 1)
    head[0x18:0x20] = bytes([0x02, 0x00, 0x01, 0x01, 0x02, 0x00, 0x02, 0x02])
    head[0x20:0x28] = bytes([0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00])
    struct.pack_into("<I", head, 0x28, len(p))
    return bytes(head) + p


def mat(name):
    return (f'effect : "ui.rfx" {{\n\ttexture : "texture" {{\n\t\tsource : "{name}.tobj"\n\t\tu_address : clamp\n'
            f'\t\tv_address : clamp\n\t\tmip_filter : none\n\t}}\n}}\n').encode("ascii")


# ---- SII layout ----------------------------------------------------------------------------------------------------
UNIT_RE = re.compile(r"^(ui::\w+) : (\S+) \{(.*?)^\}", re.S | re.M)


def units(text):
    out = {}
    for m in UNIT_RE.finditer(text):
        body = m.group(3)

        def field(k, body=body):
            f = re.search(r"^\s*" + re.escape(k) + r":\s*(.*?)\s*$", body, re.M)
            return f.group(1) if f else None

        out[m.group(2)] = {
            "kind": m.group(1), "id": field("id"), "parent": field("my_parent"), "layer": field("layer"),
            "text": field("text") or "", "start": m.start(), "end": m.end(),
            "rect": tuple(float(field(k)) for k in ("coords_l", "coords_r", "coords_t", "coords_b"))
            if field("coords_l") is not None else None,
        }
    return out


def validate(text, path):
    """Balanced units, every parent exists, every group's child list matches its children."""
    if text.count("{") != text.count("}"):
        raise ValueError(f"{path}: unbalanced braces")
    u = units(text)
    for name, x in u.items():
        if x["parent"] not in (None, "null") and x["parent"] not in u:
            raise ValueError(f"{path}: {name} has unknown parent {x['parent']}")
    for name, x in u.items():
        body = text[x["start"]:x["end"]]
        listed = re.findall(r"^\s*my_children\[\d+\]:\s*(\S+)\s*$", body, re.M)
        count = re.search(r"^\s*my_children:\s*(\d+)\s*$", body, re.M)
        if count is None:
            continue
        if int(count.group(1)) != len(listed):
            raise ValueError(f"{path}: {name} says {count.group(1)} children but lists {len(listed)}")
        actual = sorted(n for n, y in u.items() if y["parent"] == name)
        if sorted(listed) != actual:
            raise ValueError(f"{path}: children of {name} do not match their my_parent ({set(listed) ^ set(actual)})")
    return u


def add_children(text, group, names):
    """Appends `names` to the child list of unit `group`."""
    m = re.search(r"^ui::\w+ : " + re.escape(group) + r" \{.*?^\}", text, re.S | re.M)
    block = m.group(0) if m else ""
    c = re.search(r"^(\s*)my_children:\s*(\d+)\s*$", block, re.M)
    if not c:
        raise ValueError(f"{group}: no child list to add to (layout changed?)")
    count = int(c.group(2))
    indent = re.search(r"^(\s*)my_children:", block, re.M).group(1)
    lines = [f"{indent}my_children[{count + i}]: {n}" for i, n in enumerate(names)]
    last = list(re.finditer(r"^\s*my_children(\[\d+\])?:.*$", block, re.M))[-1]
    new_block = block[:last.end()] + "\n" + "\n".join(lines) + block[last.end():]
    new_block = re.sub(r"^(\s*)my_children:\s*\d+\s*$", rf"\g<1>my_children: {count + len(names)}", new_block, count=1,
                       flags=re.M)
    return text[:m.start()] + new_block + text[m.end():]


def element(name, parent, layer, rect, text):
    l, r, t, b = (int(round(v)) for v in rect)
    return (f"ui::text : {name} {{\n text: \"{text}\"\n coords_l: {l}\n coords_r: {r}\n coords_t: {t}\n coords_b: {b}\n"
            f" area_l: 1\n area_r: 0\n area_t: 0\n area_b: 1\n id: 0\n layer: {layer}\n tab: -1\n pointer: -1\n"
            f" my_parent: {parent}\n}}\n")


def fit(rect, aspect, margin=0.04):
    """Largest rectangle of `aspect` (w/h) centred in `rect` (l, r, t, b; t > b), with a margin."""
    l, r, t, b = rect
    w, h = (r - l) * (1 - 2 * margin), (t - b) * (1 - 2 * margin)
    if w / h > aspect:
        w = h * aspect
    else:
        h = w / aspect
    cx, cy = (l + r) / 2, (t + b) / 2
    return (cx - w / 2, cx + w / 2, cy + h / 2, cy - h / 2)


def usable_area(u, pages, area, page="100"):
    """The map rectangle minus the screen's own bars that lie over its edges (a full-width bar along the top or the
    bottom, a tall bar down the left or the right), from the always-visible group (id 950) and the page itself (the
    map page's bars are not on the music page)."""
    l, r, t, b = area
    W, H = r - l, t - b
    owners = {n for n, x in u.items() if x["id"] == "950" and x["kind"] == "ui::group"} | {pages[page]}
    def holds_content(bar):
        """Something sits inside this bar (text, an icon, a widget): its centre lies in it."""
        bl, br, bt, bb = bar
        for y in u.values():
            if y["parent"] not in owners or not y["rect"] or y["rect"] == bar or y["kind"] == "ui::group":
                continue
            yl, yr, yt, yb = y["rect"]
            if (yr - yl) >= 0.9 * W and (yt - yb) >= 0.9 * H:
                continue
            if bl <= (yl + yr) / 2 <= br and bb <= (yt + yb) / 2 <= bt:
                return True
        return False

    for x in u.values():
        if x["parent"] not in owners or not x["rect"] or "bare_map.mat" in x["text"]:
            continue
        xl, xr, xt, xb = x["rect"]
        w, h = xr - xl, xt - xb
        if w >= 0.9 * W and h >= 0.9 * H:
            continue  # a background behind everything
        if page != "100" and min(w, h) < 0.1 * H and not holds_content(x["rect"]):
            continue  # a thin empty bar (F-150's SYNC sub-bar): the music picture may cover it
        if w >= 0.8 * W and xb <= b + 1 and xt < (b + t) / 2:
            b = max(b, xt)       # bar along the bottom
        elif w >= 0.8 * W and xt >= t - 1 and xb > (b + t) / 2:
            t = min(t, xb)       # bar along the top
        elif h >= 0.5 * H and xl <= l + 1 and xr < (l + r) / 2:
            l = max(l, xr)       # bar down the left
        elif h >= 0.5 * H and xr >= r - 1 and xl > (l + r) / 2:
            r = min(r, xl)       # bar down the right
    return (l, r, t, b)


def is_widget(rect, area):
    """A small element over the lower half of the map (speed limit, compass, ...): the bar must not cover it. Full-width
    bars are handled by usable_area(); backgrounds and overlays that span most of the screen are not widgets."""
    l, r, t, b = area
    xl, xr, xt, xb = rect
    w, h = xr - xl, xt - xb
    if w <= 0 or h <= 0 or w >= 0.5 * (r - l) or h >= 0.5 * (t - b):
        return False
    return xr > l and xl < r and xb < (t + b) / 2 and xt > b


def set_rect(text, name, rect):
    """`text` with the coords of unit `name` changed to `rect` (l, r, t, b)."""
    x = units(text)[name]
    body = text[x["start"]:x["end"]]
    for key, v in zip(("coords_l", "coords_r", "coords_t", "coords_b"), rect):
        body, n = re.subn(r"^(\s*" + key + r":\s*).*?(\s*)$", lambda m, v=v: f"{m.group(1)}{int(round(v))}{m.group(2)}",
                          body, count=1, flags=re.M)
        if n != 1:
            raise ValueError(f"{name}: no {key}")
    return text[:x["start"]] + body + text[x["end"]:]


def set_layer(text, name, layer):
    """`text` with the layer of unit `name` changed."""
    x = units(text)[name]
    body = text[x["start"]:x["end"]]
    body, n = re.subn(r"^(\s*layer:\s*).*?(\s*)$", lambda m: f"{m.group(1)}{layer}{m.group(2)}", body, count=1, flags=re.M)
    if n != 1:
        raise ValueError(f"{name}: no layer")
    return text[:x["start"]] + body + text[x["end"]:]


def shift_layers(text, start):
    """Every unit with a layer >= `start` moved up one: a free layer at `start`."""
    for n, x in units(text).items():
        if x["layer"] and x["layer"].lstrip("-").isdigit() and int(x["layer"]) >= start:
            text = set_layer(text, n, int(x["layer"]) + 1)
    return text


def lift_camera(text, above):
    """The park camera (groups 910/911 and everything in them) moved up so that its lowest layer is above `above`:
    the game shows its camera over our pictures for exactly as long as it wants (as with the CarPlay mods for coaches),
    the plugin does not have to know about reverse. Layers count across groups; a tie is drawn in no fixed order."""
    u = units(text)
    cams = {n for n, x in u.items() if x["kind"] == "ui::group" and x["id"] in ("910", "911")}
    inside = set(cams)
    grew = True
    while grew:
        more = {n for n, x in u.items() if x["parent"] in inside} - inside
        grew = bool(more)
        inside |= more
    num = {n: int(u[n]["layer"]) for n in inside if u[n]["layer"] and u[n]["layer"].lstrip("-").isdigit()}
    leaves = [v for n, v in num.items() if n not in cams] or list(num.values())
    if not leaves or min(leaves) > above:
        return text, 0
    delta = above + 1 - min(leaves)
    for n, v in num.items():
        text = set_layer(text, n, v + delta)
    return text, delta


def dock_rect(area, widgets, aspect, gap=6, touch=8):
    """The dock: flush on the bottom edge of `area`, as wide as it can be. A widget in the dock's band (more than
    `touch` units into it) ends the dock before it - from the right if it sits right of the middle, else from the
    left. The height follows the width (the texture's aspect), so this settles in a few rounds."""
    l, r, t, b = area
    for _ in range(4):
        h = (r - l) / aspect
        for wl, wr, wt, wb in widgets:
            if wr > l and wl < r and wb < b + h and wt > b + touch:
                if (wl + wr) / 2 > (l + r) / 2:
                    r = min(r, wl - gap)
                else:
                    l = max(l, wr + gap)
    h = (r - l) / aspect
    return (l, r, b + h, b)


def patch_screen(text, path):
    u = validate(text, path)
    pages = {x["id"]: n for n, x in u.items() if x["kind"] == "ui::group" and x["id"] in ("100", "200", "300", "400")}
    ids = {n: x["id"] for n, x in u.items() if x["kind"] == "ui::group"}
    if "100" not in pages:
        raise ValueError(f"{path}: no map page (group id 100)")
    if any(".etsnp." in n for n in u):
        raise ValueError(f"{path}: already patched")
    map_page = pages["100"]
    music_page = pages["300"] if "300" in pages else pages.get("200")
    if music_page is None:
        raise ValueError(f"{path}: no page to use as the music page")
    maps = [x for x in u.values() if x["parent"] == map_page and "bare_map.mat" in x["text"] and x["rect"]]
    if not maps:
        raise ValueError(f"{path}: the map page has no map element")
    area = max(maps, key=lambda x: (x["rect"][1] - x["rect"][0]) * (x["rect"][2] - x["rect"][3]))["rect"]
    map_rect = area
    area = usable_area(u, pages, map_rect)
    def top(page):
        layers = [x["layer"] for x in u.values() if x["parent"] == page]
        return max([int(v) for v in layers if v and v.lstrip("-").isdigit()] + [0])

    # now-playing dock: on the screen's own bottom bar, the full width of the map, ending before the small widgets
    # there (the RAM 1500's speed limit sits in the bottom right corner of its map); above everything on that page
    tall = (area[2] - area[3]) > (area[1] - area[0])
    widgets = [x["rect"] for x in u.values()
               if x["rect"] and (x["parent"] == map_page or ids.get(x["parent"]) == "950")
               and "bare_map.mat" not in x["text"] and is_widget(x["rect"], area)]
    # The bottom bar may be a see-through strip above its icon row (F-150, Bronco: the map shows through it): then the
    # dock sits right on the icons, the way it sits on the RAM's bar. The tabs' usual top is the most common one (the
    # selected tab may stand higher).
    dock_area = area
    seated = False
    W = area[1] - area[0]
    owners = {n for n, x in u.items() if x["id"] == "950" and x["kind"] == "ui::group"} | {map_page}
    tops = [round(x["rect"][2]) for x in u.values()
            if x["parent"] in owners and x["rect"] and x["kind"] != "ui::group" and "bare_map.mat" not in x["text"]
            and (x["rect"][1] - x["rect"][0]) < 0.5 * W and x["rect"][3] <= area[3] + 2 and area[3] - 60 <= x["rect"][2] <= area[3] + 2]
    if len(tops) >= 3:
        icons_top = max(set(tops), key=tops.count)
        if area[3] - icons_top > 15:
            dock_area = (area[0], area[1], area[2], icons_top)
            widgets = [w for w in widgets if w[3] > area[3] + 2]  # the bar's own tabs (selected Nav) do not stop the dock
            seated = True
    bar = dock_rect(dock_area, widgets, DOCK_TALL_ASPECT if tall else DOCK_ASPECT)
    layer_map = top(map_page) + 1
    dock_ph = "docktall" if tall else "dock"
    if seated:
        # The selected tab (Nav) stands higher than the others, into the dock: the dock goes in a layer of its own right
        # below the tabs that reach into it (everything from there up moves up one), so the tab is drawn over it.
        bl, br, bt, bb = bar
        reach = [int(x["layer"]) for n, x in u.items()
                 if x["parent"] in owners and x["rect"] and x["kind"] != "ui::group" and x["layer"]
                 and x["layer"].lstrip("-").isdigit() and x["rect"][0] < br and x["rect"][1] > bl
                 and x["rect"][2] > bb + 2 and x["rect"][3] <= bb + 2 and (x["rect"][1] - x["rect"][0]) < 0.5 * W]
        if reach and min(reach) < layer_map:
            layer_map = min(reach)
            text = shift_layers(text, layer_map)
            u = units(text)
            if not tall:  # the taller tab covers the dock's bottom: the variant with the text in its top part
                dock_ph = "dockseat"
                bar = dock_rect(dock_area, widgets, DOCK_SEAT_ASPECT)
    new = [element(".etsnp.dock", map_page, layer_map, bar,
                   f"<img src={PH_DIR}/{dock_ph}.mat xscale=stretch yscale=stretch>")]

    # music page: the plugin's picture over the whole free area, just above the page's own background; its placeholder
    # tells the plugin the shape (wide layout, or portrait when taller than wide). The park camera is lifted above it
    # (see lift_camera).
    music_id = "300" if "300" in pages else "200"
    area = usable_area(u, pages, map_rect, music_id)  # without the map page's own bars
    k = round((area[1] - area[0]) / (area[2] - area[3]) * 50)
    music_ph = (f"np_a{k}", SHAPE_BASE + 4 * k)
    pic = fit(area, k / 50, margin=0.0)
    cam = [int(x["layer"]) for x in u.values()
           if ids.get(x["parent"]) in ("910", "911") and x["layer"] and x["layer"].lstrip("-").isdigit()]
    lay = [top(music_page) + 1]
    # The page's own full-screen picture (Challenger: the "off display" page, Bronco: a logo page) also covers the
    # screen's own bars (Uconnect / SYNC top and bottom bars), which the other pages show. On the music page it is cut
    # down to the free area, under our picture, so those bars stay on screen.
    sl, sr, st, sb = u[music_page]["rect"] or area
    clipped = []
    for n, x in units(text).items():
        if x["parent"] != music_page or not x["rect"] or x["kind"] == "ui::group":
            continue
        xl, xr, xt, xb = x["rect"]
        if (xr - xl) >= 0.95 * (sr - sl) and (xt - xb) >= 0.85 * (st - sb):
            text = set_rect(text, n, area)
            clipped.append(n.split(".")[-1])
    new += [element(".etsnp.np", music_page, lay[0], pic,
                    f"<img src={PH_DIR}/{music_ph[0]}.mat xscale=stretch yscale=stretch>")]
    text, cam_lift = lift_camera(text, max(layer_map, lay[0]))
    text = add_children(text, map_page, [".etsnp.dock"])
    text = add_children(text, music_page, [".etsnp.np"])
    end = text.rstrip().rfind("}")  # the SiiNunit's own closing brace
    text = text[:end] + "".join(new) + text[end:]
    validate(text, path)
    kept = sorted(x["id"] for x in units(text).values() if x["id"] in ("910", "911"))
    return text, {"map_page": map_page, "music_page": music_page, "camera_groups_kept": kept, "bar": bar, "music": pic,
                  "tall": tall, "music_layers": lay, "camera_min_layer": min(cam) if cam else None,
                  "music_placeholder": music_ph, "clipped": clipped, "camera_lift": cam_lift}


def gps_path(fs, vehicle):
    sui = fs.read(f"/def/vehicle/car/{vehicle}/interior/computers.sui")
    if sui is None:
        return None
    m = re.search(rb'gps_path:\s*"([^"]+)"', sui)
    return m.group(1).decode("ascii") if m else None


def build(game_dir, log=print):
    files, done = {}, []
    placeholders = dict(PLACEHOLDERS)
    for archive, vehicles in VEHICLES.items():
        path = os.path.join(game_dir, archive)
        if not os.path.isfile(path):
            log(f"  {archive}: not installed, skipped")
            continue
        fs = HashFs(path)
        for v in vehicles:
            gp = gps_path(fs, v)
            if not gp or gp == "/ui/gps.sii":
                log(f"  {v}: no own infotainment screen, skipped")
                continue
            raw = fs.read(gp)
            if raw is None:
                log(f"  {v}: {gp} not in {archive}, skipped")
                continue
            text, info = patch_screen(raw.decode("utf-8"), gp)
            files[gp.lstrip("/")] = text.encode("utf-8")
            placeholders[info["music_placeholder"][0]] = info["music_placeholder"][1]
            cams = ", ".join(info["camera_groups_kept"]) or "none"
            log(f"  {v}: {gp} - bar on {info['map_page']} at {tuple(round(c) for c in info['bar'])}, "
                f"music on {info['music_page']} ({info['music_placeholder'][0]}, "
                f"{tuple(round(c) for c in info['music'])}) at layers {info['music_layers']}"
                f"{' (page picture ' + ', '.join(info['clipped']) + ' cut to it)' if info['clipped'] else ''} "
                f"(camera from layer {info['camera_min_layer']}, lifted by {info['camera_lift']}), camera groups kept: {cams}")
            done.append(v)
    if not done:
        raise SystemExit("No Road Trip car with an infotainment screen found (dlc_rt_ford / dlc_rt_dodge).")
    for name, width in placeholders.items():
        files[f"{PH_DIR.lstrip('/')}/{name}.dds"] = dds_bc3_blank(width, PH_HEIGHT)
        files[f"{PH_DIR.lstrip('/')}/{name}.tobj"] = tobj(f"{PH_DIR}/{name}.dds")
        files[f"{PH_DIR.lstrip('/')}/{name}.mat"] = mat(name)
    files["manifest.sii"] = (
        "SiiNunit\n{\nmod_package : .package_name\n{\n"
        f'\tpackage_version: "{MOD_VERSION}"\n'
        '\tdisplay_name: "EtsNowPlaying Road Trip screens"\n'
        '\tauthor: "EtsNowPlaying"\n'
        '\tcategory[]: "interior"\n'
        '\tdescription_file: "mod_description.txt"\n'
        "\tmp_mod_optional: true\n}\n}\n").encode("ascii")
    files["mod_description.txt"] = (
        "Music page and now-playing bar for the EtsNowPlaying plugin on the infotainment screens of the Road Trip cars "
        f"({', '.join(done)}).\n\nThe map page gets a now-playing bar, one page shows the music (song, cover, player buttons "
        "state). Switch pages with \"Infotainment Display Mode\". The park/backup camera works as without the mod.\n\n"
        "Made on this computer from the game's own files by EtsNowPlaying's tools/gen_roadtrip_mod.py. "
        "Run it again after a game update.\n").encode("utf-8")
    return files


def zip_entry(name, is_dir):
    """An entry like the ones Windows tools write and the game reads: MS-DOS origin and attributes, stored. The game's
    zip reader refused Python's default Unix-style entries at the archive root ("Failed to process incompatible zip
    entry: manifest.sii"), so every entry looks like those of working zip mods, folders included."""
    zi = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
    zi.create_system = 0                      # MS-DOS / Windows
    zi.external_attr = 0x10 if is_dir else 0x20  # FILE_ATTRIBUTE_DIRECTORY / FILE_ATTRIBUTE_ARCHIVE
    zi.compress_type = zipfile.ZIP_STORED
    return zi


def write_scs(files, out):
    buf = io.BytesIO()
    dirs = sorted({"/".join(n.split("/")[:i]) + "/" for n in files for i in range(1, n.count("/") + 1)})
    with zipfile.ZipFile(buf, "w") as z:
        for d in dirs:
            z.writestr(zip_entry(d, True), b"")
        for name in sorted(files):
            z.writestr(zip_entry(name, False), files[name])
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    tmp = out + ".tmp"
    with open(tmp, "wb") as f:
        f.write(buf.getvalue())
    os.replace(tmp, out)  # a running game keeps the old file open


def find_game():
    home = os.path.expanduser("~")
    libs = [os.path.join(home, p) for p in (".local/share/Steam", ".steam/steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam")]
    if os.name == "nt":
        libs = [r"C:\Program Files (x86)\Steam", r"C:\Program Files\Steam"]
    for lib in list(libs):
        vdf = os.path.join(lib, "steamapps", "libraryfolders.vdf")
        if os.path.isfile(vdf):
            libs += re.findall(r'"path"\s+"([^"]+)"', open(vdf, encoding="utf-8", errors="replace").read())
    for lib in libs:
        game = os.path.join(lib.replace("\\\\", "\\"), "steamapps", "common", "American Truck Simulator")
        if os.path.isfile(os.path.join(game, "base.scs")):
            return game
    return None


def find_mod_dir(game_dir):
    if os.name == "nt":
        return os.path.join(os.path.expanduser("~"), "Documents", "American Truck Simulator", "mod")
    # Proton: the Documents folder of the game's own prefix, in the Steam library the game is in
    steamapps = os.path.dirname(os.path.dirname(os.path.abspath(game_dir)))
    return os.path.join(steamapps, "compatdata", ATS_APPID, "pfx", "drive_c", "users", "steamuser", "Documents",
                        "American Truck Simulator", "mod")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--game-dir", help="American Truck Simulator folder (default: found in the Steam libraries)")
    ap.add_argument("--out", help="output .scs (default: the game's Documents mod folder)")
    ap.add_argument("--check", action="store_true", help="build and validate only, write nothing")
    a = ap.parse_args()
    game = a.game_dir or find_game()
    if not game or not os.path.isfile(os.path.join(game, "base.scs")):
        raise SystemExit("American Truck Simulator not found - pass --game-dir")
    print(f"ATS: {game}")
    files = build(game)
    if a.check:
        print(f"OK, {len(files)} files, nothing written (--check)")
        return
    out = a.out or os.path.join(find_mod_dir(game), "EtsNowPlaying_RoadTrip.scs")
    write_scs(files, out)
    print(f"Written: {out}\nEnable \"EtsNowPlaying Road Trip screens\" in the Mod Manager.")


if __name__ == "__main__":
    main()
