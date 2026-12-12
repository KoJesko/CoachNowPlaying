#!/usr/bin/env bash
# CoachNowPlaying - download Piper (offline voice for the announcements) and voices into ETS2, per user, no root.
#   ./get-piper.sh                       Piper + the German and British English voice
#   ./get-piper.sh fr_FR pl              ... plus the French and Polish voice (code: xx or xx_YY)
#   ./get-piper.sh all                   ... plus every voice (33 more, about 2 GB)
#   ./get-piper.sh --list                show the voices that can be added
#   ./get-piper.sh --game-dir "<ETS2>"   game folder if it isn't in a usual Steam library
# Nothing is bundled with this fork: the files come from upstream's releases (videtess/CoachNowPlaying) and each
# download is checked against the sha256 below. Downloads are kept in ~/.cache/coachnowplaying-piper.
# Windows: get-piper.ps1 in the repository root does the same; keep the two in step.
set -euo pipefail

UPSTREAM=https://github.com/videtess/CoachNowPlaying/releases/download
# Piper itself (piper.exe, onnxruntime, eSpeak NG data, de_DE + en_GB voice) is in the plugin ZIP.
BASE_ZIP=v0.9.0/CoachNowPlaying_v0.9.0.zip
BASE_SHA256=970e89c66543e22c1226db1e5d55a3a41a1dbb24ce85c3e8d5a354d7169c38c7
# Voices for the other languages: one ZIP each, attached to upstream 0.8.0.
VOICE_TAG=v0.8.0
VOICES="
bg_BG d91e874e970410520265773ac3c18e55d43a93901d280641e08b827b1498874d
ca_ES 5616feefe6947d142a752c3c1578ed7547115cec34a297b983b5a2a66a424b35
cs_CZ 6947c77a2c8850144c47396da52dc5e43de53fb1e95603f029e0646ceaffa7b9
da_DK ffbfc96134ae175dd3e02f2b108a67f7f9525dc69cb9d2d5952f80ac65c46681
el_GR 2cbf5ff3c22a4c4e0ac4b8fee6f58b33c97e33c6e724529e187f827ae506fa24
en_US 9a248d5130a7fbe0603105018f908b3e9b193b8481d52c6dca83dbb8c73e8dbd
es_ES 71684d527bc5985b8151b01dabe6debbbdeae1aad6fab5d52c3d3110c418095d
es_MX 276d169fe55ae142eb878017f2c4cdc53ab9ab6c8b522d824847e7d1dd9ec262
et_EE d6212e39721d2e85f3b1908a0c680b7ba82a3e144cfddc8afb5246c2b1a95e9a
eu_ES 097f4d4f83b01631409a7f178827af8ba31e4641e83811939eaced6e680f7513
fi_FI fbd5114699c88fc78f11163b0e3c45f90ffa9ea814019eb003d4c4cac0eea2cf
fr_FR 166a849be01a4eb2d4bd54c0cff5a868d17ecf641c122e049833af5d8b733e40
hu_HU 694cd9cddf27a1f993c0c42834acd2bbbada47237fa950cf8b3a77487f54f238
it_IT 13057445dd926eccf3d9df0161fc4c44c3fe9d07c1eb6086b73792310d14ac99
ka_GE ebaca52298bdbb86d0b3cfc00f87db45b98ec99a5dad99273ad94198dff0dade
ko_KR e5ea5a524846a526118fa732f3af2af099a5b9755473a62f61fd6a9db855a947
lv_LV c88efe44bd515b09b6d5a467a6e76b9af5586d6095895f86f641696d1f622396
nl_BE 0a789ded062cf3dc3ce2513d27ec5143313f6d9f50325d2d67117bde75188307
nl_NL 4a16eae2c1e4ed9733f8514d757d1eabc17063c3bfcf1dff1c2289d9bfc413b2
no_NO 5baba87eedc7e304daa6ad4ea153ec895291e24743ef613d61c54dba99972fd5
pl_PL 6266c0db6ffd6f5a83a9e594bbc7834e7a0ffab1f3eae6e6d45f9ff4c89589dc
pt_BR 43956f4d921051ccfa26038a49ced8e231608f35fe76a3f45808c2b03c3f88df
pt_PT 8883dd401a414b147c6afb209826ffb67f30d1dbd469cf18cc12784577b72132
ro_RO 4cf07b751d728e51656b049bd4e9601c8070c064ed9d3f65d7beb1767118f9b2
ru_RU 984d6b315996c9aeae554ae67116bd9ae56c85583230c790497c221323dc3579
sk_SK dc494569b42f61274b9d18ec5672fac5d4bb0180235e7df5b050747fa3b40b1a
sl_SI d7e47f62161063446bb11b407486fc7741f371b5800c7467248c16cff502fd77
sr_RS b03c1a4f9b08a7f20fa64319315d6fc3abe4712b8e6f8d623b39c999ad99675c
sv_SE 29e988a9904a80eda59dd210b1daa7f334a39408cca088a96e99a3455af22a61
tr_TR f9385a20dd3f04e3264151f2804f27de559896a39e56f813bc8e1287c1df273b
uk_UA 4fcf64b3f0f2c9c6fa913c0d3ceb0f6ef1161e5d52da1f07ce0e2545a74d51a6
vi_VN bf6c292a4b84bc4a1deba025917ec3ecb39f21e07c83dc56ca3d0c4617321c88
zh_CN c642f533e89ac7bd702ee0da1afc802672d30bee3c66b71eac027bc3bd04db0e
"

GAME_DIR=""
want=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --game-dir) GAME_DIR="$2"; shift 2 ;;
    --list) echo "Included with Piper: de_DE en_GB"; echo "Can be added:"; echo "$VOICES" | awk 'NF{printf " %s", $1} END{print ""}'; exit 0 ;;
    -h|--help) sed -n '2,9p' "$0"; exit 0 ;;
    -*) echo "unknown option: $1" >&2; exit 2 ;;
    *) want+=("$1"); shift ;;
  esac
done
for t in curl unzip sha256sum; do
  command -v "$t" >/dev/null || { echo "$t is missing (install it with your package manager)" >&2; exit 1; }
done

# Language code -> voice code from the table: fr / fr-fr / FR_fr -> fr_FR; a bare code prefers xx_XX (nl -> nl_NL).
resolve() {
  local c="${1//-/_}" base region m
  base="${c%%_*}"; base="${base,,}"
  if [[ "$c" == *_* ]]; then region="${c#*_}"; region="${region^^}"; else region="${base^^}"; fi
  m=$(echo "$VOICES" | awk -v v="${base}_${region}" '$1==v{print $1}')
  [[ -z "$m" && "$c" != *_* ]] && m=$(echo "$VOICES" | awk -v b="${base}_" 'index($1,b)==1{print $1; exit}')
  echo "$m"
}

codes=()
for w in "${want[@]}"; do
  if [[ "${w,,}" == all ]]; then
    mapfile -t codes < <(echo "$VOICES" | awk 'NF{print $1}'); break
  fi
  case "${w,,}" in de|de_de|de-de|en|en_gb|en-gb) continue ;; esac   # come with Piper
  r=$(resolve "$w")
  [[ -n "$r" ]] || { echo "No voice for '$w'. Run with --list to see the voices." >&2; exit 2; }
  codes+=("$r")
done

if [[ -z "$GAME_DIR" ]]; then
  for lib in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam"; do
    [[ -d "$lib/steamapps/common/Euro Truck Simulator 2/bin" ]] && GAME_DIR="$lib/steamapps/common/Euro Truck Simulator 2" && break
  done
fi
[[ -d "$GAME_DIR/bin" ]] || { echo "ETS2 not found - pass --game-dir \"<path to Euro Truck Simulator 2>\"" >&2; exit 1; }
P="$GAME_DIR/bin/win_x64/plugins"
mkdir -p "$P"

CACHE="${XDG_CACHE_HOME:-$HOME/.cache}/coachnowplaying-piper"
mkdir -p "$CACHE"

# Download (or reuse) one file into $GOT and check its sha256; a mismatch is deleted and stops the script.
# (Sets a variable instead of printing the path: an exit inside $(...) would only leave the subshell.)
fetch() {
  local url="$1" sha="$2" f="$CACHE/${1##*/}"
  GOT="$f"
  if [[ -f "$f" ]] && echo "$sha  $f" | sha256sum -c --status -; then return; fi
  echo "    downloading ${url##*/}"
  curl -fL --retry 3 --progress-bar -o "$f.part" "$url"
  if ! echo "$sha  $f.part" | sha256sum -c --status -; then
    rm -f "$f.part"; echo "sha256 mismatch for ${url##*/} - not installed" >&2; exit 1
  fi
  mv -f "$f.part" "$f"
}

# Only CoachNowPlaying_piper/ is taken from the ZIPs (not the DLL or anything else in them).
put() { unzip -o -q "$1" 'CoachNowPlaying_piper/*' -d "$P"; }

echo "==> Piper (upstream $BASE_ZIP)"
fetch "$UPSTREAM/$BASE_ZIP" "$BASE_SHA256"; put "$GOT"
for c in "${codes[@]}"; do
  echo "==> voice $c"
  sha=$(echo "$VOICES" | awk -v v="$c" '$1==v{print $2}')
  fetch "$UPSTREAM/$VOICE_TAG/CoachNowPlaying_voice_$c.zip" "$sha"; put "$GOT"
done

echo "==> $P/CoachNowPlaying_piper"
echo "    voices: $(cd "$P/CoachNowPlaying_piper/voice" && ls -- *.onnx | sed 's/-.*//' | sort -u | tr '\n' ' ')"
echo "    Restart the game if it is running. Pick the language in CoachNowPlaying.ini, [announce] language=."
