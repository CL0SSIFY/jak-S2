#!/usr/bin/env bash
# Add the multi-game launcher NRO (SWITCH_GAME=all) to an SD-card tree made by
# package-switch.sh. (AI-assisted)
#
# Usage: scripts/package-switch-launcher.sh [build-dir] [sd-card-dir]
#   build-dir    default ./build-switch-all  (built with SWITCH_GAME=all scripts/build-switch.sh)
#   sd-card-dir  default <build-dir>/sd-card
#
# Result: <sd>/switch/opengoal/opengoal.nro. The games still live in <sd>/switch/<game>/data/
# (package each one with package-switch.sh first). Their per-game gk.nro files are removed so
# hbmenu shows a single "OpenGOAL" entry; set KEEP_GAME_NROS=1 to keep them.
#
# COVERS_DIR=<dir> copies <dir>/jak{1,2,3}.{jpg,jpeg,png} (your own box art) to
# <sd>/switch/opengoal/covers/. Without covers the launcher shows built-in logo tiles.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${1:-${ROOT}/build-switch-all}"
OUT="${2:-${BUILD_DIR}/sd-card}"
NRO="${BUILD_DIR}/game/gk.nro"

[[ -f "${NRO}" ]] || { echo "error: NRO not found: ${NRO}" >&2; exit 1; }
if ! grep -aq "sdmc:/switch/opengoal/last_game.txt" "${NRO}"; then
  echo "error: ${NRO} is not a multi-game build; rebuild with SWITCH_GAME=all" >&2
  exit 1
fi

mkdir -p "${OUT}/switch/opengoal"
cp "${NRO}" "${OUT}/switch/opengoal/opengoal.nro"

if [[ -n "${COVERS_DIR:-}" ]]; then
  mkdir -p "${OUT}/switch/opengoal/covers"
  for g in jak1 jak2 jak3; do
    for ext in jpg jpeg png; do
      if [[ -f "${COVERS_DIR}/${g}.${ext}" ]]; then
        cp "${COVERS_DIR}/${g}.${ext}" "${OUT}/switch/opengoal/covers/${g}.${ext}"
        echo "cover: ${g}.${ext}"
        break
      fi
    done
  done
fi

found=0
for g in jak1 jak2 jak3; do
  if [[ -d "${OUT}/switch/${g}/data" ]]; then
    found=1
    echo "game: ${g}"
    [[ "${KEEP_GAME_NROS:-0}" == "1" ]] || rm -f "${OUT}/switch/${g}/gk.nro"
  fi
done
[[ "${found}" == "1" ]] || echo "warning: no game data under ${OUT}/switch/<game>/data yet" >&2

echo "Launcher at ${OUT}/switch/opengoal/opengoal.nro"
