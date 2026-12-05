#!/usr/bin/env python3
"""
Mods and texture packs for the OpenGOAL Switch 2 build (AI-assisted). EXPERIMENTAL.

Used by switch2_sd_tool.py (GUI + CLI). Python stdlib only; Windows and Linux.

On the console a mod or texture pack is a folder holding ONLY the files it changes or adds,
laid out like the game's data/ folder, plus info.txt for the launcher's mods menu:

  switch/<game>/mods/<id>/out/<game>/iso/GAME.CGO ...   one mod at a time, own saves
  switch/<game>/texpacks/<id>/out/<game>/fr3/*.fr3      stackable, normal saves
  .../<id>/info.txt                                     name= version= author= description=

The game takes a file from the active mod, then from the switched-on texture packs (in the
order chosen in the launcher), then from data/ (common/util/mod_overlay.h).

Inputs are the PC releases people already share:
  * a mod release (zip / tar / folder) as made for the OpenGOAL mod launcher: the mod's own
    PC programs plus a data/ folder with goal_src/, decompiler/config/, game/assets/,
    custom_assets/. The PC programs are ignored: the mod's data/ is built with OUR extractor
    for the Switch's ARM64 processor, from the ISO files the SD tool already extracted.
    Mods that change the C++ engine (gk) cannot work on the Switch build.
  * a texture pack zip: custom_assets/<game>/texture_replacements/<page>/<texture>.png
    (optionally merc_replacements/ and metadata.json).

Building needs the base game already done by the SD tool: iso_data/<game> and out/<game>.
"""

from __future__ import annotations

import filecmp
import json
import re
import shutil
import tarfile
import zipfile
from pathlib import Path

GAMES = ("jak1", "jak2", "jak3")
REPO_ROOT = Path(__file__).resolve().parents[2]
WORK_ROOT = REPO_ROOT / "build-switch2-mods"


class ModError(Exception):
    """A user-actionable problem with a mod or texture pack."""


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------

def safe_id(name: str) -> str:
    """Folder name on the card: letters, digits, '-', '_' and '.', at most 48 characters."""
    s = re.sub(r"[^A-Za-z0-9._-]+", "-", name).strip("-.")[:48]
    return s or "mod"


def unpack(src: Path, dest: Path) -> Path:
    """Copy or unpack `src` (folder, .zip, .tar, .tar.gz, .tgz) into a fresh `dest`."""
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    if src.is_dir():
        shutil.copytree(src, dest, dirs_exist_ok=True)
    elif zipfile.is_zipfile(src):
        with zipfile.ZipFile(src) as zf:
            zf.extractall(dest)  # zipfile drops absolute paths and '..'
    elif tarfile.is_tarfile(src):
        with tarfile.open(src) as tf:
            try:
                tf.extractall(dest, filter="data")  # Python 3.12+: no links/paths outside dest
            except TypeError:
                for m in tf.getmembers():
                    p = (dest / m.name).resolve()
                    if not str(p).startswith(str(dest.resolve())) or m.issym() or m.islnk():
                        raise ModError(f"{src.name}: unsafe path in archive: {m.name}")
                tf.extractall(dest)
    else:
        raise ModError(f"{src}: not a folder, .zip or .tar archive.")
    return dest


def find_dir(root: Path, test, max_depth: int = 4) -> Path | None:
    """Shallowest folder under root (root included) for which test(folder) is true."""
    level = [root]
    for _ in range(max_depth + 1):
        nxt = []
        for d in level:
            if test(d):
                return d
            nxt += sorted(p for p in d.iterdir() if p.is_dir())
        level = nxt
    return None


def read_metadata(root: Path, fallback_name: str) -> dict:
    """name/version/author/description from the files the PC launcher uses, if present."""
    info = {"name": fallback_name, "version": "", "author": "", "description": ""}
    for name in ("_metadata.json", "metadata.json", "metdata.json"):
        p = find_dir(root, lambda d: (d / name).is_file(), 2)
        if not p:
            continue
        try:
            m = json.loads((p / name).read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            continue
        info["name"] = str(m.get("displayName") or m.get("name") or info["name"])
        info["description"] = str(m.get("description") or "")
        authors = m.get("authors") or m.get("author") or ""
        info["author"] = ", ".join(authors) if isinstance(authors, list) else str(authors)
        version = m.get("version") or ""
        if not version and isinstance(m.get("versions"), list) and m["versions"]:
            version = m["versions"][0].get("version", "")
        info["version"] = str(version)
        break
    return info


def write_info(dest: Path, info: dict) -> None:
    lines = []
    for k in ("name", "version", "author", "description"):
        v = " ".join(str(info.get(k, "")).split())  # one line each
        if v:
            lines.append(f"{k}={v}")
    (dest / "info.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def check_base(game: str) -> None:
    if not (REPO_ROOT / "iso_data" / game).is_dir() or not (REPO_ROOT / "out" / game / "iso").is_dir():
        raise ModError(
            f"{game}: build the base game with the SD tool first (it needs iso_data/{game} "
            f"and out/{game} from your own ISO).")


def run_extractor(exe: Path, game: str, proj: Path, steps: list[str], run_proc) -> None:
    cmd = [str(exe), str(REPO_ROOT / "iso_data" / game), "--folder", "--game", game,
           "--proj-path", str(proj)] + steps
    if "--compile" in steps:
        cmd += ["--instruction-set", "arm64"]
    rc = run_proc(cmd)
    if rc != 0:
        raise ModError(f"{game}: the extractor failed with exit code {rc}.")


def changed_files(built: Path, base: Path, names=None) -> list[Path]:
    """Files in `built` that are new or differ from the same name in `base` (flat folders)."""
    out = []
    if not built.is_dir():
        return out
    for f in sorted(built.iterdir()):
        if not f.is_file() or (names is not None and f.name.lower() not in names):
            continue
        b = base / f.name
        if not b.is_file() or not filecmp.cmp(f, b, shallow=False):
            out.append(f)
    return out


def fill_missing(src: Path, dst: Path) -> None:
    """Copy files from src that don't exist yet under dst."""
    if not src.is_dir():
        return
    for f in src.rglob("*"):
        if f.is_file():
            t = dst / f.relative_to(src)
            if not t.exists():
                t.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(f, t)


def place(files: list[Path], dest_dir: Path) -> None:
    dest_dir.mkdir(parents=True, exist_ok=True)
    for f in files:
        shutil.copy2(f, dest_dir / f.name)


# --------------------------------------------------------------------------
# mods
# --------------------------------------------------------------------------

def build_mod(game: str, src: Path, exe: Path, out_root: Path, emit, run_proc,
              mod_id: str | None = None) -> Path:
    """Builds `src` (mod release) for the Switch. Returns out_root/switch/<game>/mods/<id>."""
    check_base(game)
    mod_id = safe_id(mod_id or src.name.split(".")[0])
    work = WORK_ROOT / game / "mods" / mod_id
    emit(f"[{game}] mod '{mod_id}': unpacking {src} ...")
    unpacked = unpack(src, work / "src")
    data = find_dir(unpacked, lambda d: (d / "goal_src" / game).is_dir())
    if data is None:
        raise ModError(f"{src.name}: no goal_src/{game} folder inside - not an OpenGOAL {game} mod "
                       "release (or a mod for another game).")
    info = read_metadata(unpacked, mod_id)

    # Project folder for our extractor = the mod's data/ (its GOAL code, decompiler config,
    # assets), without anything it may have built for the PC.
    proj = work / "proj"
    if proj.exists():
        shutil.rmtree(proj)
    shutil.copytree(data, proj, ignore=shutil.ignore_patterns(
        "out", "iso_data", "decompiler_out", "log", "*.exe", "gk", "goalc", "extractor"))
    if not (proj / "decompiler" / "config" / game).is_dir():
        emit(f"[{game}] mod has no decompiler/config/{game}: using the base game's")
        shutil.copytree(REPO_ROOT / "decompiler" / "config", proj / "decompiler" / "config",
                        dirs_exist_ok=True)
    # Anything the build needs that the mod doesn't ship comes from the base game (never
    # overwriting the mod's own files): assets, custom levels referenced by game.gp, ...
    for rel in (Path("game") / "assets", Path("custom_assets") / game):
        fill_missing(REPO_ROOT / rel, proj / rel)

    emit(f"[{game}] building '{info['name']}' for the Switch (decompile + compile, arm64) ...")
    run_extractor(exe, game, proj, ["--decompile", "--compile"], run_proc)

    # Keep only what differs from the base game.
    dest = out_root / "switch" / game / "mods" / mod_id
    if dest.exists():
        shutil.rmtree(dest)
    base_out, mod_out = REPO_ROOT / "out" / game, proj / "out" / game
    iso = changed_files(mod_out / "iso", base_out / "iso")
    place(iso, dest / "out" / game / "iso")
    # Levels: new ones always; rebuilt base levels only when the mod replaces textures/models
    # (level files are not byte-identical from run to run, so they would all look changed).
    has_repl = any((proj / "custom_assets" / game / d).is_dir()
                   for d in ("texture_replacements", "merc_replacements"))
    fr3 = [f for f in changed_files(mod_out / "fr3", base_out / "fr3")
           if has_repl or not (base_out / "fr3" / f.name).exists()]
    place(fr3, dest / "out" / game / "fr3")
    write_info(dest, info)
    emit(f"[{game}] mod '{info['name']}': {len(iso)} game file(s), {len(fr3)} level file(s) "
         f"-> {dest}")
    if not iso and not fr3:
        emit(f"[{game}] WARNING: the mod changes nothing compared to the base game.")
    return dest


# --------------------------------------------------------------------------
# texture packs
# --------------------------------------------------------------------------

def build_texpack(game: str, src: Path, exe: Path, out_root: Path, emit, run_proc,
                  pack_id: str | None = None) -> Path:
    """Bakes a texture pack into level files. Returns out_root/switch/<game>/texpacks/<id>."""
    check_base(game)
    pack_id = safe_id(pack_id or src.name.split(".")[0])
    work = WORK_ROOT / game / "texpacks" / pack_id
    emit(f"[{game}] texture pack '{pack_id}': unpacking {src} ...")
    unpacked = unpack(src, work / "src")
    info = read_metadata(unpacked, pack_id)

    def has_game_assets(d: Path) -> bool:
        return (d / "custom_assets" / game).is_dir()

    root = find_dir(unpacked, has_game_assets)
    if root is not None:
        assets = root / "custom_assets" / game
    else:  # a bare texture_replacements/ folder
        tr = find_dir(unpacked, lambda d: d.name == "texture_replacements")
        if tr is None:
            raise ModError(f"{src.name}: no custom_assets/{game}/texture_replacements inside.")
        assets = tr.parent
    if not any((assets / d).is_dir() for d in ("texture_replacements", "merc_replacements")):
        raise ModError(f"{src.name}: no texture_replacements or merc_replacements for {game}.")

    # Project = the base game's decompiler config + assets + this pack's replacements.
    proj = work / "proj"
    if proj.exists():
        shutil.rmtree(proj)
    shutil.copytree(REPO_ROOT / "decompiler" / "config", proj / "decompiler" / "config")
    shutil.copytree(REPO_ROOT / "game" / "assets", proj / "game" / "assets")
    for d in ("texture_replacements", "merc_replacements"):
        if (assets / d).is_dir():
            shutil.copytree(assets / d, proj / "custom_assets" / game / d)

    emit(f"[{game}] baking '{info['name']}' into the level files ...")
    run_extractor(exe, game, proj, ["--decompile"], run_proc)

    dest = out_root / "switch" / game / "texpacks" / pack_id
    if dest.exists():
        shutil.rmtree(dest)
    fr3 = changed_files(proj / "out" / game / "fr3", REPO_ROOT / "out" / game / "fr3")
    place(fr3, dest / "out" / game / "fr3")
    write_info(dest, info)
    emit(f"[{game}] texture pack '{info['name']}': {len(fr3)} level file(s) -> {dest}")
    return dest


# --------------------------------------------------------------------------
# install
# --------------------------------------------------------------------------

def install(built: Path, sd_root: Path, emit) -> Path:
    """Copies a built mod / texture pack folder onto the card (replacing an older copy)."""
    rel = built.relative_to(built.parents[3])  # switch/<game>/<mods|texpacks>/<id>
    dst = Path(sd_root) / rel
    if dst.exists():
        shutil.rmtree(dst)
    shutil.copytree(built, dst)
    emit(f"installed -> {dst}")
    return dst
