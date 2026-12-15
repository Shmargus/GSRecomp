#!/usr/bin/env python3
"""Regenerate launcher/launcher_font.h from the launcher's translation tables.

The launcher draws its interface with Dear ImGui 1.91, whose font atlas is
built up front from fixed glyph ranges, so every Chinese character the
interface can show must be in the embedded subset. This script collects the
characters used by launcher/lang_text.h and launcher/collection_popup_text.h
and rebuilds the header, so adding text needs one command after editing the
tables.

Usage:
    python launcher/scripts/gen_launcher_font.py --font /path/to/fusion-pixel-12px-proportional-zh_hans.ttf

The font is Fusion Pixel Font 12px (SIL OFL 1.1):
    https://github.com/TakWolf/fusion-pixel-font/releases
Needs fonttools (`pip install fonttools`).
"""
import argparse
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAUNCHER = ROOT / "launcher"
# Every launcher source: hardcoded Chinese (such as combo entries) must be in
# the subset too. The generated font header itself is skipped.
HEADERS = sorted(p for p in LAUNCHER.rglob("*") if p.suffix in (".h", ".cpp") and p.name != "launcher_font.h")


def characters() -> set[str]:
    chars: set[str] = set()
    for header in HEADERS:
        text = header.read_text(encoding="utf-8", errors="replace")
        for match in re.finditer(r'"([^"]*)"', text):
            for ch in match.group(1):
                if ord(ch) >= 0x80:
                    chars.add(ch)
    return chars


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--font", required=True, help="Fusion Pixel 12px TrueType file")
    parser.add_argument("--out", default=str(LAUNCHER / "launcher_font.h"))
    args = parser.parse_args()

    from fontTools import subset
    from fontTools.ttLib import TTFont

    chars = characters()
    if not chars:
        raise SystemExit("no Chinese characters found in the launcher tables")
    unicodes = sorted(set(ord(c) for c in chars) | set(range(32, 127)) | {0xFFFD, 0x2026, 0x00B7})
    options = subset.Options()
    options.name_IDs = ["*"]
    options.name_legacy = True
    options.notdef_outline = True
    options.recalc_bounds = True
    font = subset.load_font(args.font, options)
    subsetter = subset.Subsetter(options)
    subsetter.populate(unicodes=unicodes)
    subsetter.subset(font)
    temporary = Path(args.out).with_suffix(".ttf")
    subset.save_font(font, str(temporary), options)
    data = temporary.read_bytes()
    temporary.unlink()

    # The exact glyph ranges the subset carries: ImGui pre-builds these, so no
    # usable character is filtered out by its "common characters" range.
    tt = TTFont(__import__("io").BytesIO(data))
    codepoints = sorted(tt.getBestCmap().keys())
    ranges: list[list[int]] = []
    for cp in codepoints:
        if ranges and cp == ranges[-1][1] + 1:
            ranges[-1][1] = cp
        else:
            ranges.append([cp, cp])

    lines = [
        "#pragma once",
        "",
        "// Fusion Pixel Font 12px (SIL OFL 1.1,",
        "// https://github.com/TakWolf/fusion-pixel-font), subset to the characters",
        "// the launcher's translation tables use. Regenerate with",
        "// launcher/scripts/gen_launcher_font.py after editing them.",
        "namespace gsr_launcher {",
        "",
        "inline constexpr unsigned short kChineseRanges[] = {",
    ]
    for lo, hi in ranges:
        lines.append(f"    0x{lo:04X}, 0x{hi:04X},")
    lines += ["    0, 0,", "};", "", "inline constexpr unsigned char kChineseFont[] = {"]
    for i in range(0, len(data), 20):
        lines.append("    " + ",".join(f"0x{x:02X}" for x in data[i:i + 20]) + ",")
    lines += [
        "};",
        "inline constexpr int kChineseFontSize = sizeof(kChineseFont);",
        "",
        "}  // namespace gsr_launcher",
        "",
    ]
    Path(args.out).write_text("\n".join(lines), encoding="utf-8")
    print(f"{Path(args.out)}: {len(data)} bytes, {len(codepoints)} glyphs, {len(ranges)} ranges")


if __name__ == "__main__":
    main()
