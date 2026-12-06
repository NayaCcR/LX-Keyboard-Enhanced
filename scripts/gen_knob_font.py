"""Generate the subset CJK font used by the knob UI (one-time step).

The knob's Chinese strings live in knob/components/ui and knob/components/input_strain.
This script collects every non-ASCII character they use and produces the three
lx_font_zh_* sources that ui_i18n.h references. Requires Node.js + lv_font_conv and a
CJK TrueType font (Noto Sans SC works well).

Usage:
    python scripts/gen_knob_font.py --ttf C:/path/to/NotoSansSC-Regular.otf

Without --ttf the script still prints the exact lv_font_conv commands, so the fonts can
be generated manually. The .c files are written to knob/components/ui/assets/fonts/,
which ui/CMakeLists.txt already compiles.
"""
import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "knob" / "components" / "ui" / "assets" / "fonts"

# Files that hold the user-facing Chinese strings.
SOURCES = [
    ROOT / "knob" / "components" / "ui" / "ui_screens.c",
    ROOT / "knob" / "components" / "ui" / "ui_screen_sub.c",
    ROOT / "knob" / "components" / "input_strain" / "strain_cal_text.c",
]

SIZES = (14, 20, 34)


def collect_codepoints():
    codepoints = set(range(0x20, 0x7F))  # ASCII printable (digits, "%", etc.)
    for path in SOURCES:
        for line in path.read_text(encoding="utf-8").splitlines():
            # Only string literal contents contribute; the whole line is safe enough
            # for a subset font (unused glyphs are just omitted by the range below).
            for ch in line:
                if ord(ch) > 0x7F:
                    codepoints.add(ord(ch))
    return sorted(codepoints)


def ranges_arg(codepoints):
    parts = []
    start = prev = codepoints[0]
    for cp in codepoints[1:]:
        if cp == prev + 1:
            prev = cp
            continue
        parts.append(f"{start:#x}" if start == prev else f"{start:#x}-{prev:#x}")
        start = prev = cp
    parts.append(f"{start:#x}" if start == prev else f"{start:#x}-{prev:#x}")
    return ",".join(parts)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ttf", help="CJK TrueType/OpenType font path")
    parser.add_argument("--bpp", type=int, default=4, help="bits per pixel (default 4)")
    args = parser.parse_args()

    codepoints = collect_codepoints()
    rng = ranges_arg(codepoints)
    OUT.mkdir(parents=True, exist_ok=True)

    if not args.ttf:
        print("No --ttf given; printing commands only.\n")
        for size in SIZES:
            print(
                f"npx lv_font_conv --font <CJK_FONT> --size {size} "
                f"-r {rng} --bpp {args.bpp} --format lvgl --no-compress "
                f"--lv-font-name lx_font_zh_{size} -o {OUT / f'lx_font_zh_{size}.c'}"
            )
        return 0

    for size in SIZES:
        cmd = [
            ("npx.cmd" if sys.platform == "win32" else "npx"), "lv_font_conv",
            "--font", args.ttf,
            "--size", str(size),
            "-r", rng,
            "--bpp", str(args.bpp),
            "--format", "lvgl",
            "--no-compress",
            "--lv-include", "lvgl.h",
            "--lv-font-name", f"lx_font_zh_{size}",
            "-o", str(OUT / f"lx_font_zh_{size}.c"),
        ]
        print(" ".join(cmd))
        if sys.platform == "win32":
            subprocess.run(subprocess.list2cmdline(cmd), shell=True, check=True)
        else:
            subprocess.run(cmd, check=True)

    print(f"\nGenerated {len(codepoints)} glyphs at sizes {SIZES} into {OUT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
