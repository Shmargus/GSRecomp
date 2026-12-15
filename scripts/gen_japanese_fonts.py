#!/usr/bin/env python3
"""Regenerate the embedded Japanese letters after editing a Japanese text.

Writes two headers, each holding only the letters our Japanese texts use (the
launcher's, the F1 menu's and the in-game menus') plus every kana:

  shared_game/japanese_font.h          an outline font, for Dear ImGui (the
                                       launcher and the F1 menu)
  shared_game/japanese_menu_glyphs.h   12x12 one-bit letters, for the menus
                                       drawn inside the game picture

Both fonts are SIL OFL 1.1 (licenses/): the outlines are Noto Sans CJK JP, as
Linux distributions install it, which stays smooth at any size; the one-bit
letters are Fusion Pixel 12px, drawn for exactly that size
(https://github.com/TakWolf/fusion-pixel-font/releases, unpacked to .ttf).
Needs fonttools and Pillow:

    python scripts/gen_japanese_fonts.py \
        --outline /usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc \
        --pixel fusion-pixel-12px-proportional-ja.ttf
"""
import argparse
import io
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHARED = ROOT / "shared_game"
MENU = SHARED / "japanese_menu.h"
LAUNCHER = ROOT / "launcher"
JAPANESE_FACE = 0  # of the Noto .ttc collection
KANA = set(map(chr, range(0x3041, 0x3097))) | set(map(chr, range(0x30A1, 0x30FD)))
CELL, BASELINE = 12, 10  # the one-bit letters, placed as chinese_menu_glyphs.h's


def strings(text: str) -> set[str]:
    return set("".join(re.findall(r'"((?:[^"\\]|\\.)*)"', text)))


def wide(letters: set[str]) -> list[str]:
    return sorted(c for c in letters if ord(c) >= 0x2000)


def outline_font(source: Path, letters: list[str]) -> bytes:
    from fontTools import subset
    options = subset.Options()
    options.font_number = JAPANESE_FACE
    options.layout_features = []
    options.hinting = False
    options.desubroutinize = False
    font = subset.load_font(str(source), options)
    subsetter = subset.Subsetter(options)
    # The European letters too: the launcher's last resort on a system without
    # one of the fonts it looks for.
    subsetter.populate(unicodes=[*range(0x20, 0x7F), *range(0xA0, 0x100), *map(ord, letters)])
    subsetter.subset(font)
    missing = [c for c in letters if ord(c) not in font.getBestCmap()]
    if missing:
        raise SystemExit("the font has no " + "".join(missing))
    out = io.BytesIO()
    subset.save_font(font, out, options)
    return out.getvalue()


def cell(font, letter: str) -> list[int]:
    from PIL import Image, ImageDraw
    image = Image.new("1", (CELL, CELL), 0)
    ImageDraw.Draw(image).text((0, BASELINE), letter, 1, font=font, anchor="ls")
    rows = []
    for y in range(CELL):
        bits = sum((image.getpixel((x, y)) != 0) << (15 - x) for x in range(CELL))
        rows += [bits >> 8, bits & 0xFF]
    return rows


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--outline", required=True, type=Path, help="NotoSansCJK-Regular.ttc")
    parser.add_argument("--pixel", required=True, type=Path, help="fusion-pixel-12px-proportional-ja.ttf")
    args = parser.parse_args()
    from PIL import ImageFont

    menu = strings(MENU.read_text(encoding="utf-8")) | KANA
    everything = set(menu)
    for path in (LAUNCHER / "lang_text.h", LAUNCHER / "collection_popup_text.h"):
        text = path.read_text(encoding="utf-8")
        # The launcher's Japanese table alone; the popup texts share one file
        # by language, and their few other letters cost nothing.
        table = re.search(r"kJapaneseTexts\[\] = \{(.*?)\n\};", text, re.S)
        everything |= strings(table[1] if table else text)
    everything |= set("日本語")  # the language's own name in the launcher's list
    data = outline_font(args.outline, wide(everything))

    lines = ["#pragma once", "",
             "// Noto Sans CJK JP (SIL OFL 1.1, licenses/noto-cjk-OFL.txt), only the",
             "// letters our Japanese texts use. scripts/gen_japanese_fonts.py writes this.",
             "namespace gsr::japanese_font {", "",
             "// Pairs of first and last letter, ended by 0.",
             "inline constexpr unsigned short kRanges[] = {"]
    runs: list[list[int]] = []
    for code in [*range(0x20, 0x7F), *range(0xA0, 0x100), *map(ord, wide(everything))]:
        if runs and code == runs[-1][1] + 1:
            runs[-1][1] = code
        else:
            runs.append([code, code])
    lines += [f"    0x{a:04X}, 0x{b:04X}," for a, b in runs] + ["    0};", "", "inline constexpr unsigned char kData[] = {"]
    lines += ["    " + ",".join(str(b) for b in data[i:i + 32]) + "," for i in range(0, len(data), 32)]
    lines += ["};", "inline constexpr int kSize = sizeof(kData);", "", "}  // namespace gsr::japanese_font", ""]
    (SHARED / "japanese_font.h").write_text("\n".join(lines), encoding="utf-8")

    face = ImageFont.truetype(str(args.pixel), CELL)
    lines = ["#pragma once", "",
             "// Fusion Pixel 12px (SIL OFL 1.1, licenses/fusion-pixel-OFL.txt) as 12x12 one-bit",
             "// letters for the in-game menus. scripts/gen_japanese_fonts.py writes this.",
             '#include "menu_text.h"', "",
             "namespace gsr::japanese_menu_glyphs {", "inline constexpr WideGlyph kGlyphs[] = {"]
    for letter in wide(menu):
        lines.append(f"    {{{ord(letter)}, {{{','.join(map(str, cell(face, letter)))}}}}},")
    lines += ["};", "}  // namespace gsr::japanese_menu_glyphs", ""]
    (SHARED / "japanese_menu_glyphs.h").write_text("\n".join(lines), encoding="utf-8")
    print(f"{len(data)} bytes of outlines for {len(wide(everything))} letters; {len(wide(menu))} menu letters")


if __name__ == "__main__":
    main()
