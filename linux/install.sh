#!/usr/bin/env bash
# EtsNowPlaying for Linux (ETS2 / ATS under Proton) - installer, per user, no root needed.
#   ./linux/install.sh                      build (if possible), install the DLL into ETS2 and ATS, the Road Trip
#                                           screens mod into ATS, and the bridge service
#   ./linux/install.sh --game-dir "<game>"  a game folder that isn't in a standard Steam library (repeatable)
#   ./linux/install.sh --with-coach         also install into a game that has CoachNowPlaying.dll (normally skipped)
#   ./linux/install.sh --no-bridge          leave the bridge service as it is
#   ./linux/install.sh --uninstall          stop/remove the bridge service (the DLL stays; delete it by hand)
# BRIDGE_DIR=<dir> uses that copy of the bridge (a folder with coach-mpris-bridge.py and install.sh).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname "$HERE")"
GAME_DIRS=()
uninstall=0
with_coach=0
bridge=1
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir) [[ $# -ge 2 ]] || { echo "--game-dir needs a folder" >&2; exit 2; }; GAME_DIRS+=("$2"); shift 2 ;;
    --uninstall) uninstall=1; shift ;;
    --with-coach) with_coach=1; shift ;;
    --no-bridge) bridge=0; shift ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
have() { command -v "$1" >/dev/null 2>&1; }

# The now-playing bridge (coach-mpris-bridge) lives in the Linux port of Local Radio, linux/bridge/, and is shared with
# CoachNowPlaying. Use a clone of that repo if there is one, otherwise that release's copy, checked against this hash.
BRIDGE_TAG=linux-v1.1.0
BRIDGE_SHA256=d9853f47a67dcd298ed3ef2d76415ec26716407c4c8397f2a63b4c1e82739309
BRIDGE_URL="https://github.com/KoJesko/ets2-local-radio/releases/download/$BRIDGE_TAG/coach-mpris-bridge.tar.gz"
BRIDGE_CACHE="${XDG_DATA_HOME:-$HOME/.local/share}/coach-mpris-bridge/release-$BRIDGE_TAG"

find_bridge() {
  local lr="" c
  if have ets2-local-radio; then  # Local Radio's launcher links to <clone>/linux/server/ets2_local_radio.py
    lr="$(dirname "$(dirname "$(realpath "$(command -v ets2-local-radio)")")")/bridge"
  fi
  for c in "${BRIDGE_DIR:-}" "$lr" "$HOME/ets2-local-radio/linux/bridge" "$HOME/GitHub/ets2-local-radio/linux/bridge" \
           "$BRIDGE_CACHE/coach-mpris-bridge"; do
    [[ -n "$c" && -f "$c/coach-mpris-bridge.py" && -f "$c/install.sh" ]] && { echo "$c"; return 0; }
  done
  return 1
}

fetch_bridge() {
  local tmp
  tmp="$(mktemp -d)"
  echo "==> downloading the bridge from Local Radio's $BRIDGE_TAG release" >&2
  if curl -fsSL -o "$tmp/b.tar.gz" "$BRIDGE_URL" && echo "$BRIDGE_SHA256  $tmp/b.tar.gz" | sha256sum -c --status; then
    mkdir -p "$BRIDGE_CACHE" && tar -xzf "$tmp/b.tar.gz" -C "$BRIDGE_CACHE" --no-same-owner
    rm -rf "$tmp"; echo "$BRIDGE_CACHE/coach-mpris-bridge"
  else
    rm -rf "$tmp"; echo "    bridge download failed or checksum mismatch" >&2; return 1
  fi
}

if [[ $uninstall == 1 ]]; then
  if B="$(find_bridge)"; then bash "$B/install.sh" --uninstall
  else systemctl --user disable --now coach-mpris-bridge.service 2>/dev/null || true; fi
  echo "Delete EtsNowPlaying.dll from <game>/bin/win_x64/plugins to remove the plugin."
  echo "(If CoachNowPlaying is installed too, it used the same bridge: re-run its installer.)"
  exit 0
fi

# 1. The DLL: build with llvm-mingw if it's there, otherwise use a downloaded release DLL next to this script.
DLL=""
if have cmake && compgen -G "$HOME/.local/opt/llvm-mingw-*" >/dev/null; then
  echo "==> building EtsNowPlaying.dll (llvm-mingw)"
  cmake -S "$REPO" -B "$REPO/build-linux" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$HERE/toolchain-llvm-mingw.cmake" >/dev/null
  cmake --build "$REPO/build-linux" -j >/dev/null
  DLL="$REPO/build-linux/EtsNowPlaying.dll"
elif [[ -f "$HERE/EtsNowPlaying.dll" ]]; then
  DLL="$HERE/EtsNowPlaying.dll"
else
  echo "No build toolchain and no prebuilt DLL: download EtsNowPlaying.dll from the Linux release and put it in $HERE/" >&2
  exit 1
fi

# CoachNowPlaying (the coach plugin, same code base) draws onto the same screens; the two must not be loaded together.
# A game that has it is skipped unless --with-coach; the installer never moves or deletes another plugin.
# $1 = the game's plugins folder. Returns 1 = skip this game.
handle_coach_conflict() {
  local p="$1"
  [[ -f "$p/CoachNowPlaying.dll" ]] || return 0
  if [[ $with_coach == 1 ]]; then
    echo "    warning: $p/CoachNowPlaying.dll is installed too - remove one of the two plugins" >&2
    return 0
  fi
  echo "==> skipped $(basename "$(dirname "$(dirname "$(dirname "$p")")")"): CoachNowPlaying.dll is installed there" >&2
  echo "    (EtsNowPlaying 2 is built on it; for trucks remove CoachNowPlaying.dll and re-run, or pass --with-coach)" >&2
  return 1
}

# 2. Copy it into every game found (keeps a backup of an existing Windows build).
if [[ ${#GAME_DIRS[@]} == 0 ]]; then
  for lib in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    for game in "Euro Truck Simulator 2" "American Truck Simulator"; do
      [[ -d "$lib/steamapps/common/$game/bin" ]] && GAME_DIRS+=("$lib/steamapps/common/$game")
    done
  done
fi
[[ ${#GAME_DIRS[@]} -gt 0 ]] || { echo "Neither ETS2 nor ATS found - pass --game-dir \"<path to the game>\"" >&2; exit 1; }
declare -A done_dirs=()
for GAME_DIR in "${GAME_DIRS[@]}"; do
  real="$(realpath "$GAME_DIR")"                       # ~/.steam/steam is usually a link to ~/.local/share/Steam
  [[ -n "${done_dirs[$real]:-}" ]] && continue; done_dirs[$real]=1
  [[ -d "$GAME_DIR/bin" ]] || { echo "not a game folder: $GAME_DIR" >&2; exit 1; }
  P="$GAME_DIR/bin/win_x64/plugins"
  mkdir -p "$P"
  handle_coach_conflict "$P" || continue
  if [[ -f "$P/EtsNowPlaying.dll" ]] && ! cmp -s "$DLL" "$P/EtsNowPlaying.dll"; then
    cp -p "$P/EtsNowPlaying.dll" "$P/EtsNowPlaying.dll.bak-$(date +%Y%m%d-%H%M%S)"
  fi
  # Atomic swap: a running game keeps its loaded copy (overwriting a loaded DLL in place can crash it).
  cp "$DLL" "$P/.EtsNowPlaying.dll.new" && mv -f "$P/.EtsNowPlaying.dll.new" "$P/EtsNowPlaying.dll"
  echo "==> plugin: $P/EtsNowPlaying.dll"
  # ATS has no CarPlay mod: make the Road Trip cars' screens from this game's own files (needs the Road Trip DLCs).
  if [[ -f "$GAME_DIR/dlc_rt_ford.scs" || -f "$GAME_DIR/dlc_rt_dodge.scs" ]]; then
    echo "==> Road Trip screens mod (tools/gen_roadtrip_mod.py)"
    python3 -I "$REPO/tools/gen_roadtrip_mod.py" --game-dir "$GAME_DIR" | sed 's/^/    /' \
      || echo "    (Road Trip screens mod not made - the plugin still works without it)" >&2
  fi
done

# 3. The bridge as a systemd user service (starts at login), installed by its own script.
[[ $bridge == 1 ]] || { echo "Done (bridge left as it is)."; exit 0; }
B="$(find_bridge)" || B="$(fetch_bridge)" || { echo "No bridge: the player page stays empty until it runs" >&2; exit 1; }
bash "$B/install.sh"
echo "Done. Start the game and sit in the cabin; the GPS screen shows what your system plays."
