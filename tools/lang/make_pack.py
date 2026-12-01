#!/usr/bin/env python3
"""Builds a language pack.

    tools/lang/make_pack.py DIR [--range RANGE] [--fonts-only] [--spore PATH] [-o OUT]

DIR holds app.json ("type": "lang" or "keyboard") and assets/strings.txt
(language packs: sections per owner, [os.shell], [org.mosscode.counter], ...)
or assets/layout.txt (keyboard packs).
The script finds the characters the built-in fonts lack (their range is
RANGE in tools/fonts/gen_fonts.sh), adds the ones of --range (e.g. the whole
alphabet, for messages and names: "0x104-0x107,0x118,0x119"), converts them
from IBM Plex into LVGL binary fonts assets/font-*.bin (lv_font_conv through
npx, as gen_fonts.sh) and packs DIR with the spore tool (default:
build-host/spore), unless --fonts-only. Without missing characters there
are no fonts.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FONTS = ROOT / "tools" / "fonts"
CONV = ["npx", "lv_font_conv@1.5.3"]
# File in the pack, source font, size: as the text fonts in gen_fonts.sh.
SLOTS = [
    ("font-16.bin", "IBMPlexSans-Medium.ttf", 16),
    ("font-20.bin", "IBMPlexSans-Medium.ttf", 20),
    ("font-28.bin", "IBMPlexSans-Medium.ttf", 28),
    ("font-mono-20.bin", "IBMPlexMono-Medium.ttf", 20),
    ("font-mono-48.bin", "IBMPlexMono-Medium.ttf", 48),
]


def parse_range(text):
    cps = set()
    for part in filter(None, (p.strip() for p in text.split(","))):
        lo, _, hi = part.partition("-")
        a = int(lo, 0)
        b = int(hi, 0) if hi else a
        cps.update(range(a, b + 1))
    return cps


def builtin_range():
    m = re.search(r'^RANGE="([^"]+)"', (FONTS / "gen_fonts.sh").read_text(), re.M)
    if not m:
        sys.exit("RANGE not found in tools/fonts/gen_fonts.sh")
    return parse_range(m.group(1))


def text_chars(strings):
    cps = set()
    for line in strings.splitlines():
        if line.startswith("#") or line.startswith("[") or "=" not in line:
            continue
        cps.update(ord(c) for c in line.split("=", 1)[1] if ord(c) >= 0x20)
    return cps


def layout_chars(layout):
    """Characters on the keys of a layout.txt (and the extra= label)."""
    cps = set()
    for line in layout.splitlines():
        if not line or line.startswith("#") or line.startswith("["):
            continue
        if line.startswith("extra="):
            line = line[6:]
        for key in line.split():
            if not (key.startswith("{") and key.endswith("}")):
                cps.update(ord(c) for c in key if ord(c) >= 0x20)
    return cps


def as_range(cps):
    out, run = [], []
    for c in sorted(cps):
        if run and c == run[-1] + 1:
            run.append(c)
            continue
        if run:
            out.append(f"0x{run[0]:X}" if len(run) == 1 else f"0x{run[0]:X}-0x{run[-1]:X}")
        run = [c]
    if run:
        out.append(f"0x{run[0]:X}" if len(run) == 1 else f"0x{run[0]:X}-0x{run[-1]:X}")
    return ",".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("dir", type=Path)
    ap.add_argument("--range", default="", help="more characters, e.g. the whole alphabet")
    ap.add_argument("--spore", type=Path, default=ROOT / "build-host" / "spore")
    ap.add_argument("-o", "--out")
    ap.add_argument("--fonts-only", action="store_true", help="only write assets/font-*.bin")
    args = ap.parse_args()

    assets = args.dir / "assets"
    chars = parse_range(args.range)
    if (assets / "strings.txt").exists():
        chars |= text_chars((assets / "strings.txt").read_text(encoding="utf-8"))
    if (assets / "layout.txt").exists():
        chars |= layout_chars((assets / "layout.txt").read_text(encoding="utf-8"))
    missing = chars - builtin_range()
    for name, _, _ in SLOTS:
        (assets / name).unlink(missing_ok=True)
    if missing:
        rng = as_range(missing)
        print(f"characters for the fonts: {rng}")
        for name, src, size in SLOTS:
            subprocess.run(CONV + ["--no-compress", "--no-prefilter", "--bpp", "4", "--size", str(size),
                                   "--font", str(FONTS / "src" / src), "-r", rng, "--format", "bin",
                                   "-o", str(assets / name)], check=True)
    else:
        print("no characters beyond the built-in fonts: no fonts in the pack")
    if args.fonts_only:
        return
    cmd = [str(args.spore), "pack", str(args.dir)] + (["-o", args.out] if args.out else [])
    subprocess.run(cmd, check=True)


if __name__ == "__main__":
    main()
