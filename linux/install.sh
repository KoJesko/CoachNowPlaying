#!/usr/bin/env bash
# CoachNowPlaying for Linux (ETS2 under Proton) - installer, per user, no root needed.
#   ./linux/install.sh                      build (if possible), install the DLL into ETS2 and the bridge service
#   ./linux/install.sh --game-dir "<ETS2>"  game folder if it isn't in ~/.local/share/Steam
#   ./linux/install.sh --uninstall          stop/remove the bridge service (the DLL stays; delete it by hand)
# BRIDGE_DIR=<dir> uses that copy of the bridge (a folder with coach-mpris-bridge.py and install.sh).
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname "$HERE")"
GAME_DIR=""
uninstall=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir) GAME_DIR="$2"; shift 2 ;;
    --uninstall) uninstall=1; shift ;;
    -h|--help) sed -n '2,6p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
have() { command -v "$1" >/dev/null 2>&1; }

# The now-playing bridge (coach-mpris-bridge) lives in the Linux port of Local Radio, linux/bridge/, and is shared with
# EtsNowPlaying. Use a clone of that repo if there is one, otherwise that release's copy, checked against this hash.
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
  echo "Delete CoachNowPlaying.dll from <ETS2>/bin/win_x64/plugins to remove the plugin."
  echo "(If EtsNowPlaying is installed too, it used the same bridge: re-run its installer.)"
  exit 0
fi

# 1. The DLL: build with llvm-mingw if it's there, otherwise use a downloaded release DLL next to this script.
DLL=""
if have cmake && compgen -G "$HOME/.local/opt/llvm-mingw-*" >/dev/null; then
  echo "==> building CoachNowPlaying.dll (llvm-mingw)"
  cmake -S "$REPO" -B "$REPO/build-linux" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$HERE/toolchain-llvm-mingw.cmake" >/dev/null
  cmake --build "$REPO/build-linux" -j >/dev/null
  DLL="$REPO/build-linux/CoachNowPlaying.dll"
elif [[ -f "$HERE/CoachNowPlaying.dll" ]]; then
  DLL="$HERE/CoachNowPlaying.dll"
else
  echo "No build toolchain and no prebuilt DLL: download CoachNowPlaying.dll from the Linux release and put it in $HERE/" >&2
  exit 1
fi

# 2. Copy it into the game (keeps a backup of an existing Windows build).
if [[ -z "$GAME_DIR" ]]; then
  for lib in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    [[ -d "$lib/steamapps/common/Euro Truck Simulator 2/bin" ]] && GAME_DIR="$lib/steamapps/common/Euro Truck Simulator 2" && break
  done
fi
[[ -d "$GAME_DIR/bin" ]] || { echo "ETS2 not found - pass --game-dir \"<path to Euro Truck Simulator 2>\"" >&2; exit 1; }
P="$GAME_DIR/bin/win_x64/plugins"
mkdir -p "$P"
if [[ -f "$P/CoachNowPlaying.dll" ]] && ! cmp -s "$DLL" "$P/CoachNowPlaying.dll"; then
  cp -p "$P/CoachNowPlaying.dll" "$P/CoachNowPlaying.dll.bak-$(date +%Y%m%d-%H%M%S)"
fi
# Atomic swap: a running game keeps its loaded copy (overwriting a loaded DLL in place can crash it).
cp "$DLL" "$P/.CoachNowPlaying.dll.new" && mv -f "$P/.CoachNowPlaying.dll.new" "$P/CoachNowPlaying.dll"
echo "==> plugin: $P/CoachNowPlaying.dll"
[[ -d "$P/CoachNowPlaying_piper" ]] || echo "    note: for the voice announcements run $HERE/get-piper.sh (add languages: get-piper.sh fr pl, --list)"

# 3. The bridge as a systemd user service (starts at login), installed by its own script.
B="$(find_bridge)" || B="$(fetch_bridge)" || { echo "No bridge: the music page stays empty until it runs" >&2; exit 1; }
bash "$B/install.sh"
echo "Done. Start ETS2; the coach screen's music page shows what your system plays."
