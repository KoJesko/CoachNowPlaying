#!/usr/bin/env bash
# EtsNowPlaying for Linux (ETS2 / ATS under Proton) - installer, per user, no root needed.
#   ./linux/install.sh                      build (if possible), install the DLL into ETS2 and ATS and the bridge service
#   ./linux/install.sh --game-dir "<game>"  a game folder that isn't in a standard Steam library (repeatable)
#   ./linux/install.sh --uninstall          stop/remove the bridge service (the DLL stays; delete it by hand)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(dirname "$HERE")"
UNIT_DIR="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"
# Same bridge (name, port, protocol) as CoachNowPlaying's Linux build: one service serves either plugin.
NAME=coach-mpris-bridge
GAME_DIRS=()
uninstall=0
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir) GAME_DIRS+=("$2"); shift 2 ;;
    --uninstall) uninstall=1; shift ;;
    -h|--help) sed -n '2,5p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done
have() { command -v "$1" >/dev/null 2>&1; }

if [[ $uninstall == 1 ]]; then
  systemctl --user disable --now "$NAME.service" 2>/dev/null || true
  rm -f "$UNIT_DIR/$NAME.service"; systemctl --user daemon-reload || true
  echo "Bridge removed. Delete EtsNowPlaying.dll from <game>/bin/win_x64/plugins to remove the plugin."
  echo "(If CoachNowPlaying is installed too, it used the same bridge: re-run its installer.)"
  exit 0
fi

python3 -c "from gi.repository import Gio" 2>/dev/null || {
  echo "PyGObject is missing (Arch: python-gobject, Debian/Ubuntu: python3-gi, Fedora: python3-gobject)" >&2; exit 1; }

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

# CoachNowPlaying (the coach plugin) also draws onto the cab screen; upstream says not to load both.
# $1 = the game's plugins folder. Called before EtsNowPlaying.dll is copied there.
handle_coach_conflict() {
  local p="$1"
  [[ -f "$p/CoachNowPlaying.dll" ]] || return 0
  # Only a warning for now: the installer never moves or deletes another plugin.
  echo "    warning: $p/CoachNowPlaying.dll is installed too - the two plugins should not be loaded together" >&2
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
  handle_coach_conflict "$P"
  if [[ -f "$P/EtsNowPlaying.dll" ]] && ! cmp -s "$DLL" "$P/EtsNowPlaying.dll"; then
    cp -p "$P/EtsNowPlaying.dll" "$P/EtsNowPlaying.dll.bak-$(date +%Y%m%d-%H%M%S)"
  fi
  # Atomic swap: a running game keeps its loaded copy (overwriting a loaded DLL in place can crash it).
  cp "$DLL" "$P/.EtsNowPlaying.dll.new" && mv -f "$P/.EtsNowPlaying.dll.new" "$P/EtsNowPlaying.dll"
  echo "==> plugin: $P/EtsNowPlaying.dll"
done

# 3. Talk detection (optional): YAMNet speech/music model in a private Python environment.
DATA="${XDG_DATA_HOME:-$HOME/.local/share}/$NAME"
PY=python3
if [[ "${NO_YAMNET:-0}" != 1 ]]; then
  echo "==> talk detection: Python venv with onnxruntime + YAMNet (set NO_YAMNET=1 to skip)"
  if [[ ! -x "$DATA/venv/bin/python" ]]; then
    python3 -m venv --system-site-packages "$DATA/venv"
  fi
  if "$DATA/venv/bin/pip" install -q onnxruntime numpy >/dev/null 2>&1; then
    PY="$DATA/venv/bin/python"
    if [[ ! -f "$DATA/model/yamnet-onnx-float/yamnet.onnx" ]]; then
      mkdir -p "$DATA/model"
      # Pinned: the model is loaded by onnxruntime, so only unpack the exact release archive.
      YAMNET_SHA256=cf08212c3b9c03160d3c343a5cf99dd53edcb3176b49b6dd330d7d0480abd309
      curl -fsSL -o "$DATA/model/y.zip" \
        https://qaihub-public-assets.s3.us-west-2.amazonaws.com/qai-hub-models/models/yamnet/releases/v0.66.0/yamnet-onnx-float.zip \
        && echo "$YAMNET_SHA256  $DATA/model/y.zip" | sha256sum -c --status \
        && (cd "$DATA/model" && unzip -o -q y.zip && rm -f y.zip) \
        || { rm -f "$DATA/model/y.zip"; echo "    (model download failed or checksum mismatch - talk detection by name only)"; }
    fi
  else
    echo "    (pip install failed - talk detection by name and Shazam misses only)"
  fi
fi

# 4. The bridge as a user service (starts at login).
mkdir -p "$UNIT_DIR"
chmod +x "$HERE/$NAME.py"
sed -e "s|@BRIDGE@|$HERE/$NAME.py|" -e "s|/usr/bin/env python3|$PY|" "$HERE/$NAME.service" > "$UNIT_DIR/$NAME.service"
systemctl --user daemon-reload
systemctl --user enable "$NAME.service" >/dev/null 2>&1; systemctl --user restart "$NAME.service"
echo "==> bridge service running: systemctl --user status $NAME"

have songrec && have pw-record || echo "    tip: install songrec (and PipeWire's pw-record) to identify songs on stations that don't send them"
echo "Done. Start the game and sit in the cabin; the GPS screen shows what your system plays."
