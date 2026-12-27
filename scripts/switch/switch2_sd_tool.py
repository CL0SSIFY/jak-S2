#!/usr/bin/env python3
"""
OpenGOAL Switch 2 SD Tool (AI-assisted) - turn your own Jak 1/2/3/X ISOs into a
ready-to-copy Switch 2 SD card tree.  Python stdlib only; Windows and Linux.

The Switch 2 build is ONE multi-game NRO (the launcher with cover art) instead
of one gk.nro per game, so the card layout is:

  switch/opengoal/opengoal.nro       launcher + runtime for all three games
  switch/opengoal/covers/<game>.jpg  optional cover art (plain tile if missing)
  switch/<game>/data/...             compiled game data, one folder per game
  switch/<game>/OpenGOAL/...         saves + settings, written by the game

The prebuilt opengoal.nro ships with this tool, so nobody needs devkitPro.
Per game the pipeline is the upstream one (extractor: extract -> decompile ->
compile for arm64); packaging and SD install are Switch 2 specific:
  * voice files: only VAGWAD.ENG + VAGWAD.INT by default (Jak 3 needs .INT for
    all music and dialogue); the other languages would add ~3.8 GB,
  * installing never deletes switch/<game>/OpenGOAL (your saves and settings).

Two ways to run it:
  GUI:  python3 scripts/switch/switch2_sd_tool.py
  CLI:  python3 scripts/switch/switch2_sd_tool.py --cli --iso jak1=/path/jak1.iso \
            [--iso jak2=...] [--sd /media/me/SWITCH] [--zip] [--all-languages]

Only process assets extracted from a copy you legally own.  Do not
redistribute the produced data folders.
"""

from __future__ import annotations

import argparse
import os
import queue
import shutil
import string
import subprocess
import sys
import threading
import time
import zipfile
from pathlib import Path
from types import SimpleNamespace

GAMES = ("jak1", "jak2", "jak3", "jakx")
# Jak X is a separate OpenGOAL engine: unlike jak1/2/3 (run in-process by the launcher), it is
# launched as its own sdmc:/switch/jakx/gk.nro, which ships in the bundle and is installed per-game.
JAKX_ENGINE_GAMES = ("jakx",)
REPO_ROOT = Path(__file__).resolve().parents[2]
IS_WINDOWS = os.name == "nt"
EXE_EXT = ".exe" if IS_WINDOWS else ""


class StageError(Exception):
    """A step failed with a user-actionable message."""


class Cancelled(Exception):
    """The user pressed Cancel."""


def find_extractor() -> Path | None:
    """Host `extractor` next to the tool (release bundle) or in a build directory.
    Same search as upstream extractor_app.py, plus the bundle's bin/ folder."""
    cands = [REPO_ROOT / "bin" / ("extractor" + EXE_EXT)]
    cands += [REPO_ROOT / d / "decompiler" / ("extractor" + EXE_EXT)
              for d in ("build", "build-host", "out/build")]
    cands += sorted(REPO_ROOT.glob("build*/decompiler/extractor" + EXE_EXT))
    return next((c for c in cands if c.is_file()), None)


def detect_sd_root() -> Path | None:
    """Best-effort detection of a mounted Switch SD card (same rules as upstream)."""
    mounts: list[Path] = []
    try:
        if sys.platform.startswith("linux"):
            user = os.environ.get("USER") or os.environ.get("LOGNAME") or ""
            for b in (Path(f"/media/{user}"), Path(f"/run/media/{user}")):
                if b.is_dir():
                    mounts += [p for p in b.iterdir() if p.is_dir()]
        elif IS_WINDOWS:
            mounts = [Path(f"{c}:\\") for c in string.ascii_uppercase if Path(f"{c}:\\").exists()]
    except OSError:
        pass
    for m in mounts:
        if "switch" in m.name.lower():
            return m
    return next((m for m in mounts if (m / "switch").is_dir()), None)


# Kept so the code below reads like upstream's (base.X); nothing imports tkinter at load time.
base = SimpleNamespace(StageError=StageError, Cancelled=Cancelled, IS_WINDOWS=IS_WINDOWS,
                       find_extractor=find_extractor, detect_sd_root=detect_sd_root)
APP_TITLE = "OpenGOAL Switch 2 SD Tool"
SETTINGS_FILE = Path.home() / ".opengoal-switch2-sd-tool.json"
OUT_ROOT = REPO_ROOT / "build-switch2-package"
# The multi-game launcher NRO hands control back to itself on Quit; this path is
# compiled into it and identifies a Switch 2 multi-game build.
LAUNCHER_MARKER = b"sdmc:/switch/opengoal/opengoal.nro"
KEEP_VOICES = ("VAGWAD.ENG", "VAGWAD.INT")
COVER_EXTS = ("jpg", "jpeg", "png")

README_TMPL = """OpenGOAL {game} for Nintendo Switch 2
Switch port made by fildicio (github.com/fildicio/jak-project-switch).
Do not re-upload, mirror or share the pre-compiled binaries without explicit attribution.

Start sdmc:/switch/opengoal/opengoal.nro (the launcher) and pick the game.

Logs:  sdmc:/switch/{game}/gk_boot_log.txt, gk_run_log.txt, gk_fatal.txt and gk_stdout.txt
Saves: sdmc:/switch/{game}/OpenGOAL/{game}/saves

Only use assets extracted from a game copy you legally own. Do not redistribute this data folder.
"""


# --------------------------------------------------------------------------
# locating things
# --------------------------------------------------------------------------

def nro_is_launcher(nro: Path) -> bool:
    return _file_contains(nro, LAUNCHER_MARKER)


def _file_contains(path: Path, needle: bytes) -> bool:
    try:
        with open(path, "rb") as f:
            tail = b""
            while True:
                chunk = f.read(1 << 20)
                if not chunk:
                    return False
                if needle in tail + chunk:
                    return True
                tail = chunk[-len(needle):]
    except OSError:
        return False


def find_launcher_nro() -> Path | None:
    """The bundled release NRO first, then a local multi-game build."""
    cands = [REPO_ROOT / "switch2" / "opengoal.nro",
             REPO_ROOT / "build-switch2-all" / "game" / "gk.nro"]
    cands += sorted(REPO_ROOT.glob("build-switch2*/game/gk.nro"))
    for c in cands:
        if c.is_file() and nro_is_launcher(c):
            return c
    return None


def find_jakx_gk() -> Path | None:
    """Jak X's own engine NRO (installed to switch/jakx/gk.nro). Bundled under switch2/jakx/,
    or a local SWITCH_GAME=jakx build."""
    cands = [REPO_ROOT / "switch2" / "jakx" / "gk.nro",
             REPO_ROOT / "build-switch2" / "game" / "gk.nro"]
    cands += sorted(REPO_ROOT.glob("build-switch2*/game/gk.nro"))
    for c in cands:
        if c.is_file() and _file_contains(c, b"sdmc:/switch/jakx/gk.nro"):
            return c
    return None


def find_covers_dir() -> Path | None:
    for c in (REPO_ROOT / "switch2" / "covers", REPO_ROOT / "covers"):
        if c.is_dir():
            return c
    return None


def find_cover(covers_dir: Path | None, game: str) -> Path | None:
    if covers_dir is None:
        return None
    for ext in COVER_EXTS:
        p = covers_dir / f"{game}.{ext}"
        if p.is_file():
            return p
    return None


# --------------------------------------------------------------------------
# packaging + installing
# --------------------------------------------------------------------------

def _voice_filter(all_languages: bool):
    """shutil.copytree ignore callback: drop the other VAGWAD languages."""
    def ignore(_dir, names):
        if all_languages:
            return []
        return [n for n in names
                if n.upper().startswith("VAGWAD.") and n.upper() not in KEEP_VOICES]
    return ignore


def copy_tree(src: Path, dst: Path, progress, cancel, ignore=None) -> None:
    """copytree with byte progress, cancellation and an optional ignore filter."""
    total = 0
    for dirpath, dirs, files in os.walk(src):
        skipped = set(ignore(dirpath, files)) if ignore else set()
        for name in files:
            if name not in skipped:
                try:
                    total += (Path(dirpath) / name).stat().st_size
                except OSError:
                    pass
    total = max(total, 1)
    done = 0

    def copying(source, target):
        nonlocal done
        shutil.copy2(source, target)
        done += Path(source).stat().st_size
        progress(done, total)
        if cancel.is_set():
            raise base.Cancelled()

    shutil.copytree(src, dst, copy_function=copying, ignore=ignore, dirs_exist_ok=True)


def check_compiled(game: str) -> None:
    out_game = REPO_ROOT / "out" / game
    if not ((out_game / "iso").is_dir() and (out_game / "obj").is_dir()):
        raise base.StageError(
            f"{game}: {out_game} is missing or incomplete - the extract/compile step "
            "did not finish for this game.")


def package_game(game: str, all_languages: bool, emit, progress, cancel) -> Path:
    """<OUT_ROOT>/switch/<game>/{data,README.txt} - same tree as the hardware-tested card."""
    check_compiled(game)
    app_dir = OUT_ROOT / "switch" / game
    data_dir = app_dir / "data"
    if app_dir.exists():
        shutil.rmtree(app_dir)
    (data_dir / "game" / "graphics" / "opengl_renderer").mkdir(parents=True)
    (data_dir / "log").mkdir(parents=True)

    emit(f"[{game}] copying runtime assets ...")
    copy_tree(REPO_ROOT / "game" / "assets", data_dir / "game" / "assets", progress, cancel)
    copy_tree(REPO_ROOT / "game" / "graphics" / "opengl_renderer" / "shaders",
              data_dir / "game" / "graphics" / "opengl_renderer" / "shaders", progress, cancel)
    if (REPO_ROOT / "custom_assets").is_dir():
        copy_tree(REPO_ROOT / "custom_assets", data_dir / "custom_assets", progress, cancel)
    emit(f"[{game}] copying compiled game data"
         + ("" if all_languages else " (English voices only)") + " ...")
    copy_tree(REPO_ROOT / "out" / game, data_dir / "out" / game, progress, cancel,
              ignore=_voice_filter(all_languages))
    (app_dir / "README.txt").write_text(README_TMPL.format(game=game), encoding="utf-8")
    if game in JAKX_ENGINE_GAMES:
        gk = find_jakx_gk()
        if gk is None:
            raise base.StageError(
                "jakx: its engine gk.nro was not found (ships in the tool's switch2/jakx/ folder).")
        shutil.copy2(gk, app_dir / "gk.nro")
        emit(f"[{game}] engine: {gk} -> {app_dir / 'gk.nro'}")
    return app_dir


def package_launcher(nro: Path, covers_dir: Path | None, emit) -> Path:
    if nro is None or not nro.is_file():
        raise base.StageError("opengoal.nro was not found. It ships in the tool's switch2/ folder.")
    if not nro_is_launcher(nro):
        raise base.StageError(f"{nro} is not a Switch 2 multi-game launcher build.")
    app_dir = OUT_ROOT / "switch" / "opengoal"
    app_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(nro, app_dir / "opengoal.nro")
    emit(f"launcher: {nro} -> {app_dir / 'opengoal.nro'}")
    for game in GAMES:
        cover = find_cover(covers_dir, game)
        if cover:
            (app_dir / "covers").mkdir(exist_ok=True)
            shutil.copy2(cover, app_dir / "covers" / cover.name)
            emit(f"cover: {cover.name}")
    return app_dir


def make_zip(games: list[str]) -> Path:
    """Clean zip from the fresh package tree only (never from a card)."""
    zip_path = OUT_ROOT / "opengoal-switch2-sd.zip"
    if zip_path.exists():
        zip_path.unlink()
    roots = [OUT_ROOT / "switch" / "opengoal"] + [OUT_ROOT / "switch" / g for g in games]
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
        for root in roots:
            for path in sorted(root.rglob("*")):
                if path.is_file():
                    zf.write(path, path.relative_to(OUT_ROOT))
    return zip_path


def install_to_sd(sd_root: Path, games: list[str], emit, progress, cancel) -> None:
    """Copy the package onto the card.  Per game only data/ and README.txt are
    replaced: switch/<game>/OpenGOAL (saves, settings) and the gk_* logs stay.
    Nothing outside switch/opengoal and switch/<game> is touched."""
    dest_switch = Path(sd_root) / "switch"
    dest_switch.mkdir(parents=True, exist_ok=True)

    src_launcher = OUT_ROOT / "switch" / "opengoal"
    dst_launcher = dest_switch / "opengoal"
    dst_launcher.mkdir(exist_ok=True)
    emit(f"installing launcher -> {dst_launcher}")
    shutil.copy2(src_launcher / "opengoal.nro", dst_launcher / "opengoal.nro")
    if (src_launcher / "covers").is_dir():
        copy_tree(src_launcher / "covers", dst_launcher / "covers", progress, cancel)

    for game in games:
        src = OUT_ROOT / "switch" / game
        if not src.is_dir():
            raise base.StageError(f"{game}: nothing packaged to install.")
        dst = dest_switch / game
        dst.mkdir(exist_ok=True)
        if (dst / "data").exists():
            emit(f"[{game}] removing the old data folder (saves are kept) ...")
            shutil.rmtree(dst / "data")
        emit(f"[{game}] installing -> {dst}")
        copy_tree(src / "data", dst / "data", progress, cancel)
        shutil.copy2(src / "README.txt", dst / "README.txt")
        if (src / "gk.nro").is_file():   # Jak X: its own engine, alongside the data folder
            shutil.copy2(src / "gk.nro", dst / "gk.nro")
            emit(f"[{game}] engine gk.nro installed")


# --------------------------------------------------------------------------
# the pipeline (shared by GUI and CLI)
# --------------------------------------------------------------------------

def run_extractor(exe: Path, game: str, src: Path, run_proc) -> None:
    cmd = [str(exe), str(src), "--proj-path", str(REPO_ROOT), "--game", game]
    cmd += ["--folder"] if src.is_dir() else ["--extract"]
    cmd += ["--decompile", "--compile", "--instruction-set", "arm64"]
    rc = run_proc(cmd)
    if rc != 0:
        raise base.StageError(f"{game}: the extractor failed with exit code {rc}.")


def run_pipeline(cfg: dict, emit, stage, progress, cancel, run_proc) -> str:
    games = [g for g in GAMES if g in cfg["isos"]]
    if cfg["build"]:
        for game in games:
            stage(f"{game}: extract + decompile + compile (arm64) ...")
            emit(f"=== {game}: {cfg['isos'][game]}")
            run_extractor(cfg["exe"], game, cfg["isos"][game], run_proc)
    stage("Packaging ...")
    package_launcher(cfg["nro"], cfg["covers"], emit)
    for game in games:
        package_game(game, cfg["all_languages"], emit, progress, cancel)
    emit(f"Packaged: {OUT_ROOT / 'switch'}")
    if cfg["zip"]:
        stage("Writing zip ...")
        emit(f"Zip written: {make_zip(games)}")
    if cfg["sd_root"] is not None:
        stage("Installing onto the SD card ...")
        install_to_sd(cfg["sd_root"], games, emit, progress, cancel)
    return (", ".join(games) + ": done. Card tree: " +
            (str(Path(cfg["sd_root"]) / "switch") if cfg["sd_root"] else str(OUT_ROOT / "switch")))


def popen_streaming(cmd, on_line, cancel, holder=None) -> int:
    emit_cmd = "$ " + " ".join(str(c) for c in cmd)
    on_line(emit_cmd)
    proc = subprocess.Popen(
        cmd, cwd=str(REPO_ROOT), stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, errors="replace",
        creationflags=subprocess.CREATE_NO_WINDOW if base.IS_WINDOWS else 0)
    if holder is not None:
        holder["proc"] = proc
    assert proc.stdout is not None
    for line in proc.stdout:
        if cancel.is_set():
            break
        on_line(line.rstrip("\r\n"))
    if cancel.is_set():
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        raise base.Cancelled()
    return proc.wait()


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------

def cli(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=APP_TITLE)
    ap.add_argument("--cli", action="store_true")
    ap.add_argument("--iso", action="append", default=[], metavar="GAME=PATH",
                    help="jak1|jak2|jak3|jakx = ISO file or extracted folder (repeatable)")
    ap.add_argument("--package-only", action="store_true",
                    help="skip the extractor; package already compiled out/<game>")
    ap.add_argument("--games", default="", help="with --package-only: e.g. jak1,jak3")
    ap.add_argument("--sd", type=Path, help="SD card root to install onto")
    ap.add_argument("--zip", action="store_true")
    ap.add_argument("--all-languages", action="store_true")
    ap.add_argument("--nro", type=Path)
    ap.add_argument("--covers", type=Path)
    ap.add_argument("--extractor", type=Path)
    ap.add_argument("--add-mod", action="append", default=[], metavar="GAME=PATH",
                    help="UNTESTED: build an OpenGOAL mod release (zip/tar/folder) for the "
                         "Switch (needs the base game built first)")
    ap.add_argument("--add-texpack", action="append", default=[], metavar="GAME=PATH",
                    help="UNTESTED: bake a texture pack (zip/folder) for the Switch")
    a = ap.parse_args(argv)

    if a.add_mod or a.add_texpack:
        return cli_mods(ap, a)

    isos: dict[str, Path] = {}
    for item in a.iso:
        game, _, path = item.partition("=")
        if game not in GAMES or not path:
            ap.error(f"bad --iso {item!r} (want jak1=PATH)")
        isos[game] = Path(path).expanduser()
    if a.package_only:
        for g in filter(None, a.games.split(",")):
            isos.setdefault(g, Path("."))
    if not isos:
        ap.error("give at least one --iso GAME=PATH (or --package-only --games ...)")
    exe = a.extractor or base.find_extractor()
    if not a.package_only and exe is None:
        ap.error("extractor binary not found; pass --extractor")
    cancel = threading.Event()
    cfg = {"isos": isos, "build": not a.package_only, "exe": exe,
           "nro": a.nro or find_launcher_nro(), "covers": a.covers or find_covers_dir(),
           "all_languages": a.all_languages, "zip": a.zip, "sd_root": a.sd}
    last = [0.0]

    def progress(done, total):
        now = time.monotonic()
        if now - last[0] > 2 or done >= total:
            last[0] = now
            print(f"  ... {done * 100 // total}% of {total // (1 << 20)} MB", flush=True)

    try:
        print(run_pipeline(cfg, print, lambda s: print(f"## {s}"), progress, cancel,
                           lambda cmd: popen_streaming(cmd, print, cancel)))
        return 0
    except (base.StageError, base.Cancelled) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


def cli_mods(ap, a) -> int:
    """--add-mod / --add-texpack (AI-assisted): build into the package tree, then the card."""
    import switch2_mods as mods
    exe = a.extractor or base.find_extractor()
    if exe is None:
        ap.error("extractor binary not found; pass --extractor")
    exe = Path(exe).expanduser().resolve()  # the extractor runs with cwd = the repo
    cancel = threading.Event()
    jobs = [(mods.build_mod, item) for item in a.add_mod] + \
           [(mods.build_texpack, item) for item in a.add_texpack]
    try:
        for build, item in jobs:
            game, _, path = item.partition("=")
            if game not in GAMES or not path:
                ap.error(f"bad {item!r} (want jak1=PATH)")
            built = build(game, Path(path).expanduser().resolve(), exe, OUT_ROOT, print,
                          lambda cmd: popen_streaming(cmd, print, cancel))
            if a.sd is not None:
                mods.install(built, a.sd, print)
        return 0
    except (mods.ModError, base.StageError, base.Cancelled) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1


# --------------------------------------------------------------------------
# GUI
# --------------------------------------------------------------------------

def gui() -> None:
    import json
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    def load():
        try:
            d = json.loads(SETTINGS_FILE.read_text(encoding="utf-8"))
            return d if isinstance(d, dict) else {}
        except Exception:
            return {}

    def save(d):
        try:
            SETTINGS_FILE.write_text(json.dumps(d, indent=2), encoding="utf-8")
        except Exception:
            pass

    class App(tk.Tk):
        def __init__(self):
            super().__init__()
            self.title(APP_TITLE)
            self.minsize(780, 560)
            self.q: queue.Queue = queue.Queue()
            self.cancel = threading.Event()
            self.holder: dict = {}
            self.running = False
            s = load()
            pad = {"padx": 6, "pady": 4}
            frm = ttk.Frame(self, padding=10)
            frm.pack(fill="both", expand=True)
            frm.columnconfigure(2, weight=1)

            games = ttk.LabelFrame(frm, text="Your games (ISO file or extracted folder)", padding=6)
            games.grid(row=0, column=0, columnspan=4, sticky="we", **pad)
            games.columnconfigure(2, weight=1)
            self.use, self.path = {}, {}
            names = {"jak1": "Jak and Daxter", "jak2": "Jak II", "jak3": "Jak 3"}
            for r, g in enumerate(GAMES):
                self.use[g] = tk.BooleanVar(value=bool(s.get(f"use_{g}", False)))
                self.path[g] = tk.StringVar(value=s.get(f"iso_{g}", ""))
                ttk.Checkbutton(games, text=names[g], variable=self.use[g]).grid(
                    row=r, column=0, sticky="w", **pad)
                ttk.Entry(games, textvariable=self.path[g]).grid(
                    row=r, column=2, sticky="we", **pad)
                ttk.Button(games, text="ISO...", command=lambda g=g: self._pick(g, False)).grid(
                    row=r, column=3, **pad)
                ttk.Button(games, text="Folder...", command=lambda g=g: self._pick(g, True)).grid(
                    row=r, column=4, **pad)

            opts = ttk.LabelFrame(frm, text="Options", padding=6)
            opts.grid(row=1, column=0, columnspan=4, sticky="we", **pad)
            self.build = tk.BooleanVar(value=bool(s.get("build", True)))
            self.all_lang = tk.BooleanVar(value=bool(s.get("all_languages", False)))
            self.zip = tk.BooleanVar(value=bool(s.get("zip", False)))
            self.sd = tk.BooleanVar(value=bool(s.get("sd", True)))
            self.sd_root = tk.StringVar(value=s.get("sd_root", ""))
            ttk.Checkbutton(opts, text="Extract + compile the games (uncheck to only re-package)",
                            variable=self.build).pack(anchor="w")
            ttk.Checkbutton(opts, text="Keep all voice languages (+~3.8 GB; default: English only)",
                            variable=self.all_lang).pack(anchor="w")
            ttk.Checkbutton(opts, text="Also write a zip of the card tree",
                            variable=self.zip).pack(anchor="w")
            line = ttk.Frame(opts)
            line.pack(anchor="w", fill="x")
            ttk.Checkbutton(line, text="Install onto SD card:", variable=self.sd).pack(side="left")
            ttk.Entry(line, textvariable=self.sd_root).pack(side="left", fill="x", expand=True)
            ttk.Button(line, text="Browse...", command=self._pick_sd).pack(side="left")

            # AI-assisted: mods + texture packs (UNTESTED), built into the same SD tree.
            modf = ttk.LabelFrame(frm, text="Mods and texture packs (UNTESTED - needs the "
                                            "game built above first)", padding=6)
            modf.grid(row=6, column=0, columnspan=4, sticky="we", **pad)
            modf.columnconfigure(2, weight=1)
            self.mod_game = tk.StringVar(value=s.get("mod_game", "jak1"))
            self.mod_path = tk.StringVar(value="")
            ttk.Combobox(modf, textvariable=self.mod_game, values=list(GAMES), width=6,
                         state="readonly").grid(row=0, column=0, **pad)
            ttk.Entry(modf, textvariable=self.mod_path).grid(row=0, column=2, sticky="we", **pad)
            ttk.Button(modf, text="File...", command=lambda: self._pick_mod(False)).grid(
                row=0, column=3, **pad)
            ttk.Button(modf, text="Folder...", command=lambda: self._pick_mod(True)).grid(
                row=0, column=4, **pad)
            mb = ttk.Frame(modf)
            mb.grid(row=1, column=0, columnspan=5, sticky="w", **pad)
            self.add_mod = ttk.Button(mb, text="Add mod", command=lambda: self._start_mod("mod"))
            self.add_mod.pack(side="left")
            self.add_tex = ttk.Button(mb, text="Add texture pack",
                                      command=lambda: self._start_mod("texpack"))
            self.add_tex.pack(side="left", padx=8)
            ttk.Label(mb, text="A mod release (zip) from the OpenGOAL mod launcher, or a texture "
                               "pack zip. Mods that change the game engine can't work.").pack(
                side="left", padx=8)

            info = ttk.Frame(frm)
            info.grid(row=2, column=0, columnspan=4, sticky="we", **pad)
            exe, nro = base.find_extractor(), find_launcher_nro()
            self.exe, self.nro, self.covers = exe, nro, find_covers_dir()
            ttk.Label(info, text=f"Extractor: {exe or 'NOT FOUND'}").pack(anchor="w")
            ttk.Label(info, text=f"opengoal.nro: {nro or 'NOT FOUND'}").pack(anchor="w")
            ttk.Label(info, text=f"Covers: {self.covers or 'none (plain tiles)'}").pack(anchor="w")

            btns = ttk.Frame(frm)
            btns.grid(row=3, column=0, columnspan=4, sticky="we", **pad)
            self.start = ttk.Button(btns, text="Start", command=self._start)
            self.start.pack(side="left")
            self.stop = ttk.Button(btns, text="Cancel", command=self._cancel, state="disabled")
            self.stop.pack(side="left", padx=8)
            self.stage = tk.StringVar(value="Ready.")
            ttk.Label(btns, textvariable=self.stage).pack(side="left", padx=12)
            self.bar = ttk.Progressbar(frm, mode="indeterminate")
            self.bar.grid(row=4, column=0, columnspan=4, sticky="we", **pad)
            self.log = tk.Text(frm, height=14, state="disabled", wrap="none",
                               font=("Courier New", 10))
            self.log.grid(row=5, column=0, columnspan=4, sticky="nsew", **pad)
            frm.rowconfigure(5, weight=1)
            self.protocol("WM_DELETE_WINDOW", self._close)
            self.after(120, self._poll)

        def _settings(self):
            d = {f"use_{g}": self.use[g].get() for g in GAMES}
            d.update({f"iso_{g}": self.path[g].get().strip() for g in GAMES})
            d.update(build=self.build.get(), all_languages=self.all_lang.get(),
                     zip=self.zip.get(), sd=self.sd.get(), sd_root=self.sd_root.get().strip(),
                     mod_game=self.mod_game.get())
            return d

        def _pick_mod(self, folder):
            p = (filedialog.askdirectory(parent=self, title="Mod or texture pack folder") if folder
                 else filedialog.askopenfilename(
                     parent=self, title="Mod or texture pack",
                     filetypes=[("Archives", "*.zip *.tar *.tar.gz *.tgz"), ("All files", "*.*")]))
            if p:
                self.mod_path.set(p)

        def _start_mod(self, kind):
            if self.running:
                return
            src = Path(self.mod_path.get().strip()).expanduser()
            if not self.mod_path.get().strip() or not src.exists():
                messagebox.showerror(APP_TITLE, "Choose a mod or texture pack first.", parent=self)
                return
            if self.exe is None:
                messagebox.showerror(APP_TITLE, "The extractor was not found next to this tool.",
                                     parent=self)
                return
            sd_root = None
            if self.sd.get():
                txt = self.sd_root.get().strip()
                sd_root = Path(txt).expanduser() if txt else base.detect_sd_root()
                if sd_root is None or not sd_root.is_dir():
                    messagebox.showerror(APP_TITLE, "No SD card found. Insert it or use Browse...",
                                         parent=self)
                    return
                self.sd_root.set(str(sd_root))
            save(self._settings())
            self.cancel.clear()
            self.running = True
            for b in (self.start, self.add_mod, self.add_tex):
                b.state(["disabled"])
            self.stop.state(["!disabled"])
            self.bar.start(40)
            threading.Thread(target=self._work_mod,
                             args=(kind, self.mod_game.get(), src.resolve(), sd_root),
                             daemon=True).start()

        def _work_mod(self, kind, game, src, sd_root):
            import switch2_mods as mods
            put = self.q.put
            try:
                build = mods.build_mod if kind == "mod" else mods.build_texpack
                put(("stage", f"{game}: building {'mod' if kind == 'mod' else 'texture pack'} ..."))
                built = build(game, src, Path(self.exe).resolve(), OUT_ROOT,
                              lambda m: put(("log", m)),
                              lambda cmd: popen_streaming(cmd, lambda m: put(("log", m)),
                                                          self.cancel, self.holder))
                msg = f"Built: {built}"
                if sd_root is not None:
                    msg = f"Installed: {mods.install(built, sd_root, lambda m: put(('log', m)))}"
                put(("done", (True, msg + "\nChoose it on the Switch: launcher -> X (Mods).")))
            except base.Cancelled:
                put(("done", (False, "Cancelled.")))
            except (mods.ModError, base.StageError) as exc:
                put(("done", (False, str(exc))))
            except Exception as exc:  # noqa: BLE001
                put(("done", (False, f"Unexpected error: {exc!r}")))

        def _pick(self, g, folder):
            p = (filedialog.askdirectory(parent=self, title=f"{g}: extracted folder") if folder
                 else filedialog.askopenfilename(
                     parent=self, title=f"{g}: ISO",
                     filetypes=[("PS2 image", "*.iso *.bin *.img"), ("All files", "*.*")]))
            if p:
                self.path[g].set(p)
                self.use[g].set(True)

        def _pick_sd(self):
            p = filedialog.askdirectory(parent=self, title="SD card root")
            if p:
                self.sd_root.set(p)

        def _start(self):
            if self.running:
                return
            isos = {}
            for g in GAMES:
                if self.use[g].get():
                    p = Path(self.path[g].get().strip()).expanduser()
                    if self.build.get() and not p.exists():
                        messagebox.showerror(APP_TITLE, f"{g}: path does not exist:\n{p}", parent=self)
                        return
                    isos[g] = p
            if not isos:
                messagebox.showerror(APP_TITLE, "Tick at least one game.", parent=self)
                return
            if self.build.get() and self.exe is None:
                messagebox.showerror(APP_TITLE, "The extractor was not found next to this tool.",
                                     parent=self)
                return
            if self.nro is None:
                messagebox.showerror(APP_TITLE, "opengoal.nro was not found (switch2/ folder).",
                                     parent=self)
                return
            sd_root = None
            if self.sd.get():
                txt = self.sd_root.get().strip()
                sd_root = Path(txt).expanduser() if txt else base.detect_sd_root()
                if sd_root is None or not sd_root.is_dir():
                    messagebox.showerror(APP_TITLE, "No SD card found. Insert it or use Browse...",
                                         parent=self)
                    return
                self.sd_root.set(str(sd_root))
                if not messagebox.askyesno(
                        APP_TITLE,
                        f"This writes to\n{sd_root / 'switch'}\n\nIt replaces opengoal.nro and the "
                        "data folder of each selected game. Saves and settings are kept. "
                        "Nothing else on the card is touched. Continue?", parent=self):
                    return
            save(self._settings())
            cfg = {"isos": isos, "build": self.build.get(), "exe": self.exe, "nro": self.nro,
                   "covers": self.covers, "all_languages": self.all_lang.get(),
                   "zip": self.zip.get(), "sd_root": sd_root}
            self.cancel.clear()
            self.running = True
            self.start.state(["disabled"])
            self.stop.state(["!disabled"])
            self.bar.start(40)
            threading.Thread(target=self._work, args=(cfg,), daemon=True).start()

        def _work(self, cfg):
            put = self.q.put
            try:
                msg = run_pipeline(
                    cfg, lambda m: put(("log", m)), lambda s: put(("stage", s)),
                    lambda d, t: put(("progress", (d, t))), self.cancel,
                    lambda cmd: popen_streaming(cmd, lambda m: put(("log", m)), self.cancel,
                                                self.holder))
                put(("done", (True, msg)))
            except base.Cancelled:
                put(("done", (False, "Cancelled.")))
            except base.StageError as exc:
                put(("done", (False, str(exc))))
            except Exception as exc:  # noqa: BLE001
                put(("done", (False, f"Unexpected error: {exc!r}")))

        def _cancel(self):
            if self.running:
                self.cancel.set()
                self.stage.set("Cancelling ...")
                proc = self.holder.get("proc")
                if proc is not None and proc.poll() is None:
                    proc.terminate()

        def _poll(self):
            try:
                while True:
                    kind, p = self.q.get_nowait()
                    if kind == "log":
                        self._log(p)
                    elif kind == "stage":
                        self.stage.set(p)
                        self.bar.stop()
                        self.bar.configure(mode="indeterminate")
                        self.bar.start(40)
                    elif kind == "progress":
                        self.bar.stop()
                        self.bar.configure(mode="determinate", maximum=p[1], value=min(p))
                    elif kind == "done":
                        ok, msg = p
                        self.running = False
                        self.bar.stop()
                        for b in (self.start, self.add_mod, self.add_tex):
                            b.state(["!disabled"])
                        self.stop.state(["disabled"])
                        self.stage.set("Done." if ok else "Failed.")
                        self._log(msg)
                        (messagebox.showinfo if ok else messagebox.showerror)(APP_TITLE, msg,
                                                                              parent=self)
            except queue.Empty:
                pass
            self.after(120, self._poll)

        def _log(self, line):
            self.log.configure(state="normal")
            self.log.insert("end", line + "\n")
            if float(self.log.index("end-1c")) > 120000.0:
                self.log.delete("1.0", "20000.0")
            self.log.see("end")
            self.log.configure(state="disabled")

        def _close(self):
            save(self._settings())
            if self.running and not messagebox.askyesno(APP_TITLE, "A build is running. Quit?",
                                                        parent=self):
                return
            self._cancel()
            self.destroy()

    App().mainloop()


if __name__ == "__main__":
    if "--cli" in sys.argv[1:]:
        sys.exit(cli(sys.argv[1:]))
    gui()
