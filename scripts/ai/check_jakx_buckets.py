#!/usr/bin/env python3
"""Compare dkgl's Jak X bucket table with OpenGLRenderer::init_bucket_renderers_jakx (AI-assisted).

Both functions are small loops over enum names, so this expands them with a tiny interpreter:
the C++ is reduced to (class, bucket id, viewport) by evaluating every registration for each
viewport and level. Prints PASS, or the buckets that differ.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GL = ROOT / "game/graphics/opengl_renderer/OpenGLRenderer.cpp"
DK = ROOT / "game/graphics/deko3d_renderer/dkgl/dkgl_frame.cpp"
IDS = ROOT / "game/graphics/opengl_renderer/buckets.h"

src = IDS.read_text()
src = src[src.index("namespace jakx"):src.index("}  // namespace jakx")]
ids = {m[1]: int(m[2]) for m in re.finditer(r"^\s*(\w+) = (\d+),", src, re.M)}
BG, PRIS = 6, 18
assert f"BACKGROUND_LEVEL_MAX = {BG};" in src and f"PRIS_LEVEL_MAX = {PRIS};" in src


def function(path, start):
    text = path.read_text()
    i = text.index(start)
    end = text.index("\n}\n", i)
    return re.sub(r"//[^\n]*", "", text[i:end])


def bucket(expr, vp, i):
    """Evaluate a bucket expression."""
    e = re.sub(r"\s+", "", expr)
    e = e.replace("(int)", "").replace("BucketId::", "").replace("jakx::", "")
    e = re.sub(r"\bB::", "", e)
    e = re.sub(r"LVL\((\w+),(\w+),i\)", r"lvl(VPB(\1_L0_\2),VPB(\1_L1_\2),i)", e)
    e = re.sub(r"(?:VP_BUCKET|VPB)\((\w+)\)", rf"\1_VP{vp}", e)
    m = re.fullmatch(r"(?:GET_BUCKET_ID_FOR_LIST|lvl)\((\w+),(\w+),([\w-]+)\)", e)
    if m:
        k = i if m[3] == "i" else i - BG
        return ids[m[1]] + (ids[m[2]] - ids[m[1]]) * k
    return ids[e]


def split_args(text):
    out, depth, cur = [], 0, ""
    for c in text:
        if c == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
            continue
        depth += c in "({[" 
        depth -= c in ")}]"
        cur += c
    return out + [cur.strip()]


def call_args(text, i):
    """Arguments of the call whose '(' is at i, and the end position."""
    depth = 0
    for j in range(i, len(text)):
        depth += text[j] == "("
        depth -= text[j] == ")"
        if depth == 0:
            return split_args(text[i + 1:j]), j
    raise ValueError


def levels(text, pos):
    """Which loop a registration sits in: background levels, car levels, or none."""
    best = [0]
    for m in re.finditer(r"for \(int i = ([\w:]+); i < ([\w:]+); i\+\+\) \{", text):
        depth = 0
        for j in range(m.end() - 1, len(text)):
            depth += text[j] == "{"
            depth -= text[j] == "}"
            if depth == 0:
                break
        if m.end() <= pos < j:
            val = {"0": 0, "BACKGROUND_LEVEL_MAX": BG, "PRIS_LEVEL_MAX": PRIS}
            best = range(val[m[1].split("::")[-1]], val[m[2].split("::")[-1]])
    return best


def detail(text):
    m = re.search(r"(TieCategory|TFragmentTreeKind|Mode)::(\w+)", text)
    if m:
        return m[2]
    return "PRIM" if "kPrim" in text else "NORMAL" if "kNormal" in text else ""


def expand(text, regs):
    out = {}
    for pos, cls, expr, extra, fixed_vp in regs:
        for i in levels(text, pos):
            for vp in (0, 1):
                b = bucket(expr, vp, i)
                per_vp = re.search(r"VP_BUCKET|VPB|LVL|_VP[01]", expr)
                v = -1 if not per_vp else vp
                if fixed_vp is not None:
                    v = fixed_vp
                out[b] = (cls, extra, v)
    return out


gl = function(GL, "void OpenGLRenderer::init_bucket_renderers_jakx() {")
regs = []
for m in re.finditer(r"init_bucket_renderer<(\w+)>\(", gl):
    a, _ = call_args(gl, m.end() - 1)
    if m[1] == "SkipRenderer":
        continue
    extra = " ".join(a[3:])
    flags = tuple(x for x in a[3:] if x in ("true", "false"))
    if m[1] == "TextureUploadHandler":
        d = "direct" if flags[:1] == ("true",) else "cars" if flags[1:] == ("true",) else ""
    else:
        d = detail(extra)
    fixed = 0 if a[2].endswith("OCEAN_NEAR_VP0") else 1 if a[2].endswith("OCEAN_NEAR_VP1") else None
    regs.append((m.start(), m[1], a[2], d, fixed))
want = expand(gl, regs)

dk = function(DK, "bool init_jakx(TexturePool* pool, Loader* loader, int loaded) {")
body = dk[dk.index("constexpr auto kPrim"):]
regs = [(0, "BlitDisplays", "B::BLIT", "", None)]
dk_cls = {"merc": "Merc2BucketRenderer", "generic": "Generic2BucketRenderer",
          "tex": "TextureUploadHandler", "direct": "DirectRenderer", "tfrag": "TFragment",
          "tie_cat": "Tie3AnotherCategory"}
for m in re.finditer(r"(?<![\w.>])(merc|generic|tex|direct|tfrag|tie_cat)\(\"", body):
    a, _ = call_args(body, m.end() - 2)
    k = 2 if m[1] in ("merc", "generic") else 1
    d = detail(" ".join(a[k + 1:]))
    if m[1] == "tex":
        d = "direct" if a[2:3] == ["true"] else "cars" if a[3:4] == ["true"] else ""
    regs.append((m.start(), dk_cls[m[1]], a[k], d, None))
for m in re.finditer(r"\badd\(", body):
    a, _ = call_args(body, m.end() - 1)
    c = re.search(r"make_unique<(\w+)>", a[0])
    cls = c[1] if c else {"std::move(vis)": "VisDataHandler",
                          "std::move(tie_owned)": "Tie3"}.get(a[0])
    if cls == "SkipRenderer" or a[1] == "bucket":
        continue
    if a[1] == "(int)b":  # the three shadows
        for n in ("SHADOW", "SHADOW2", "SHADOW3"):
            regs.append((m.start(), cls, f"VPB({n})", "", None))
        continue
    regs.append((m.start(), cls, a[1], "", None))
got = expand(body, regs)

bad = 0
for b in sorted(set(want) | set(got)):
    if want.get(b) != got.get(b):
        bad += 1
        print(f"bucket {b}: GL {want.get(b)}  dkgl {got.get(b)}")
print(f"check_jakx_buckets: {'FAIL' if bad else 'PASS'} ({len(want)} GL buckets, {len(got)} dkgl)")
sys.exit(1 if bad else 0)
