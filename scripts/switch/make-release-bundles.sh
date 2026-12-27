#!/usr/bin/env bash
# make-release-bundles.sh -- build the player downloads for a Switch 2 release (AI-assisted)
#
# Produces one archive per PC platform. Each is everything a player needs except the game:
#
#   opengoal-switch2/
#     START-HERE.txt                      how to use it
#     scripts/switch/switch2_sd_tool.py   drop-your-ISO tool (GUI + CLI)
#     bin/extractor[.exe] bin/goalc[.exe] prebuilt extractor (needs --instruction-set arm64)
#     switch2/opengoal.nro                prebuilt launcher + runtime for Jak 1/2/3
#     switch2/jakx/gk.nro                 prebuilt Jak X engine (its own, launcher spawns it)
#     goal_src/ decompiler/ game/ ...     game source the extractor compiles from (git HEAD)
#
# No game data, no cover art: players use their own ISO, covers are optional.
#
# The extractor binaries come from a GitHub release of the fork's upstream (default:
# fildicio/jak-project-nx v.1.1.4-Beta-deko3D). The host-side extractor code is the same on
# this branch (the common/ changes only affect the Switch build), so those binaries produce
# the same data as a local build.
#
# Usage: scripts/switch/make-release-bundles.sh [NRO] [OUT_DIR]
#   NRO      default build-switch2-all/game/gk.nro (built from a clean HEAD)
#   OUT_DIR  default build-switch2-release
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
NRO="${1:-build-switch2-all/game/gk.nro}"
OUT="${2:-build-switch2-release}"
EXTRACTOR_REPO="${EXTRACTOR_REPO:-fildicio/jak-project-nx}"
EXTRACTOR_TAG="${EXTRACTOR_TAG:-v.1.1.4-Beta-deko3D}"

[ -f "$NRO" ] || { echo "missing NRO: $NRO" >&2; exit 1; }
grep -aq "sdmc:/switch/opengoal/opengoal.nro" "$NRO" \
  || { echo "$NRO is not the multi-game launcher build (SWITCH_GAME=all)" >&2; exit 1; }
# Jak X is a separate engine the launcher spawns (sdmc:/switch/jakx/gk.nro); ship it too.
JAKX_GK="${JAKX_GK:-build-switch2/game/gk.nro}"
[ -f "$JAKX_GK" ] || { echo "missing Jak X engine NRO: $JAKX_GK (build with SWITCH_GAME=jakx)" >&2; exit 1; }
grep -aq "sdmc:/switch/jakx/gk.nro" "$JAKX_GK" \
  || { echo "$JAKX_GK is not a SWITCH_GAME=jakx build" >&2; exit 1; }
if [ -n "$(git status --porcelain --untracked-files=no)" ]; then
  echo "working tree has uncommitted changes; commit first so the bundle matches git" >&2
  exit 1
fi

rm -rf "$OUT"; mkdir -p "$OUT/dl"
SHA="$(git rev-parse --short HEAD)"

# Jak X needs a jakx-capable extractor; fildicio's upstream release predates Jak X, so we can't
# just download it. Provide local builds per platform (each dir holds extractor[.exe] + goalc[.exe],
# and any .dll for Windows). A platform without a dir is skipped. For a Linux host build:
#   EXTRACTOR_LINUX_DIR=build-host/decompiler  (goalc is in build-host/goalc)
EXTRACTOR_LINUX_DIR="${EXTRACTOR_LINUX_DIR:-}"
EXTRACTOR_WINDOWS_DIR="${EXTRACTOR_WINDOWS_DIR:-}"
echo "== extractor sources: linux='${EXTRACTOR_LINUX_DIR:-none}' windows='${EXTRACTOR_WINDOWS_DIR:-none}'"

write_readme() { # $1 = platform name, $2 = file
  cat > "$2" <<EOF
OpenGOAL for Nintendo Switch 2 - Jak 1, 2, 3 and Jak X ($1)
===========================================================
Unofficial, beta. Built from commit $SHA.
Made with AI assistance; see AI_PR_NOTICE.md.

NO GAME DATA IS INCLUDED. You need your own copy of the games as ISO files
(Jak and Daxter: The Precursor Legacy, Jak II, Jak 3, Jak X: Combat Racing
- PS2, NTSC-U tested).

What you need
-------------
- A Switch 2 that runs homebrew through kaiHEN + hbloader.
- An SD card with about 3 GB free per game.
- Python 3.10 or newer. Windows: install from https://www.python.org/downloads/
  and tick "Add python.exe to PATH". Linux: usually installed already; the
  window needs Tk (Debian/Ubuntu: sudo apt install python3-tk).

Steps
-----
1. Unpack this whole folder somewhere with ~25 GB free (the extractor writes
   its work files here). Keep the folder structure as is.
2. Start the tool:
$( [ "$1" = Windows ] && echo '     double-click  "Start SD Tool.bat"' || echo '     ./start-sd-tool.sh      (or: python3 scripts/switch/switch2_sd_tool.py)' )
3. Drop or pick your ISO(s), choose your SD card (or "make zip"), press Start.
   Each game takes 10-30 minutes the first time.
4. Put the SD card in the Switch 2, open hbloader and start "OpenGOAL".
   Pick a game in the launcher. "Quit" in the game's menu returns to it.

The tool only replaces the program and each game's data folder.
Your saves (switch/<game>/OpenGOAL/) are never touched.

Updating from an older version: run the tool again with your ISO(s). It
rebuilds the program and the game data; saves and settings stay.

Mods and texture packs (UNTESTED)
---------------------------------
Press X on a game in the launcher to open its mods menu. Build a mod or a
texture pack for the Switch with the tool ("Mods and texture packs" box, or
--add-mod jak1=/path/mod.zip / --add-texpack jak1=/path/pack.zip). Mods get
their own saves; texture packs use your normal saves. Not tested on many
mods yet: they may crash or break the saves made with them.

Command line instead of the window:
  python3 scripts/switch/switch2_sd_tool.py --cli --iso jak1=/path/jak1.iso --sd /path/to/sdcard

Known issues
------------
- After quitting a game, starting a second game can crash (a kaiHEN JIT
  limit). Restart hbloader between games to avoid it.
- Areas can pause briefly while loading.

Cover art is optional: put jak1.jpg / jak2.jpg / jak3.jpg (or .png) into
switch2/covers/ before running the tool, otherwise plain tiles are shown.

Do not share the data folders the tool creates - they come from your ISO.
EOF
}

make_bundle() { # $1 = linux|windows
  local plat="$1" stage="$OUT/stage-$1/opengoal-switch2"
  echo "== $plat bundle"
  mkdir -p "$stage"
  git archive --format=tar HEAD -- . \
      ':!third-party' ':!test' ':!.github' ':!docker' ':!.vs' ':!.vscode' ':!.zed' \
    | tar -x -C "$stage"
  mkdir -p "$stage/bin" "$stage/switch2"
  cp "$NRO" "$stage/switch2/opengoal.nro"
  mkdir -p "$stage/switch2/jakx"; cp "$JAKX_GK" "$stage/switch2/jakx/gk.nro"
  local tmp="$OUT/stage-$1/x"; mkdir -p "$tmp"
  if [ "$plat" = windows ]; then
    cp "$EXTRACTOR_WINDOWS_DIR"/extractor.exe "$EXTRACTOR_WINDOWS_DIR"/goalc.exe "$stage/bin/"
    cp "$EXTRACTOR_WINDOWS_DIR"/*.dll "$stage/bin/" 2>/dev/null || true
    write_readme Windows "$stage/START-HERE.txt"
    printf '@echo off\r\ncd /d "%%~dp0"\r\npython scripts\\switch\\switch2_sd_tool.py %%*\r\nif errorlevel 1 pause\r\n' \
      > "$stage/Start SD Tool.bat"
    sed -i 's/$/\r/' "$stage/START-HERE.txt"
    rm -rf "$tmp"
    (cd "$OUT/stage-$1" && zip -qr -X "$ROOT/$OUT/opengoal-switch2-windows-x86_64.zip" opengoal-switch2)
  else
    install -m755 "$EXTRACTOR_LINUX_DIR"/extractor "$EXTRACTOR_LINUX_DIR"/goalc "$stage/bin/"
    write_readme Linux "$stage/START-HERE.txt"
    printf '#!/bin/sh\ncd "$(dirname "$0")" && exec python3 scripts/switch/switch2_sd_tool.py "$@"\n' \
      > "$stage/start-sd-tool.sh"
    chmod +x "$stage/start-sd-tool.sh"
    rm -rf "$tmp"
    tar -czf "$OUT/opengoal-switch2-linux-x86_64.tar.gz" -C "$OUT/stage-$1" opengoal-switch2
  fi
}

if [ -n "$EXTRACTOR_LINUX_DIR" ]; then make_bundle linux; else echo "== skipping linux bundle (set EXTRACTOR_LINUX_DIR)"; fi
if [ -n "$EXTRACTOR_WINDOWS_DIR" ]; then make_bundle windows; else echo "== skipping windows bundle (set EXTRACTOR_WINDOWS_DIR)"; fi
cp "$NRO" "$OUT/opengoal.nro"
(cd "$OUT" && sha256sum opengoal.nro $(ls opengoal-switch2-linux-x86_64.tar.gz opengoal-switch2-windows-x86_64.zip 2>/dev/null) > SHA256SUMS.txt)
echo "== done"; ls -la "$OUT"; cat "$OUT/SHA256SUMS.txt"
