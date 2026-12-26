#!/usr/bin/env bash
# Jak X for Switch 2, from your own disc to an SD-card folder. (AI-assisted)
#
#   scripts/switch/make-jakx.sh <jakx.iso | extracted folder>
#
# Needs: build-host/ (extractor) and build-switch2/game/gk.nro built with SWITCH_GAME=jakx.
# Result: build-switch2/sd-card/switch/jakx -- copy it to the card's switch/ folder. It does not
# touch the Jak 1-3 folders or the launcher.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
[[ $# == 1 && -e "$1" ]] || { sed -n '4p' "$0" >&2; exit 2; }
if [[ -d "$1" ]]; then step=--folder; else step=--extract; fi
./build-host/decompiler/extractor "$1" --proj-path "$PWD" --game jakx "$step" \
  --decompile --compile --instruction-set arm64
# Without the level graphics (fr3) the game boots to nothing.
n=$(find out/jakx/fr3 -name '*.fr3' 2>/dev/null | wc -l)
[[ $n -gt 100 && -f out/jakx/fr3/GAME.fr3 ]] || { echo "error: level graphics missing (only $n fr3 files in out/jakx/fr3)" >&2; exit 1; }
GAME=jakx scripts/package-switch.sh "$PWD/build-switch2" "$PWD/iso_data/jakx"
