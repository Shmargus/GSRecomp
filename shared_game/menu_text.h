#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include "host_config_ui.h"
#include "kana_text.h"

// Text for our own in-game menus, in the player's language, and the one
// painter both games draw it with.
//
// Two encodings reach the painter:
//   - Latin-1, one byte a letter, as both games' 8x8 menu font is laid out
//     (the European ROMs; the Polish patch's own slots too).
//   - UTF-8, for a ROM whose language the 8x8 font cannot hold (Japanese,
//     Chinese). The game names its 12x12 glyph table once at start.
namespace gsr {
struct WideGlyph { std::uint16_t code; std::uint8_t bits[24]; };  // 12 rows, 2 bytes each
struct WideFont { const WideGlyph* glyphs = nullptr; std::size_t count = 0; };
inline WideFont wide_font;  // empty: Latin-1
template <std::size_t N>
void set_wide_font(const WideGlyph (&glyphs)[N]) { wide_font = {glyphs, N}; }
inline bool wide_text() { return wide_font.count != 0; }
// Rows of a list: the 12-pixel letters need more room than the 8x8 font.
inline int menu_row_pitch() { return wide_text() ? 14 : 12; }

// A line for our own menus. The translation table is UTF-8.
inline std::string menu_text(const char* english) {
    const char* translated = gbarecomp::ui_text(english);
    if (wide_text()) return translated;
    std::string out;
    const auto* s = reinterpret_cast<const unsigned char*>(translated);
    for (; *s; ++s) {
        if ((*s == 0xC2u || *s == 0xC3u) && (s[1] & 0xC0u) == 0x80u) {
            out += static_cast<char>(((*s & 0x03u) << 6) | (s[1] & 0x3Fu));
            ++s;
        } else out += static_cast<char>(*s);
    }
    return out;
}

// A line put into the game's own screens, which its text routine draws a
// code at a time: the Japanese and Chinese codes are not known for every
// letter, so those ROMs show it in English (their font keeps ASCII; an
// Arabic one most of its capitals).
inline std::string native_text(const char* english) {
    return arabic_text::native_line(wide_text() ? std::string(english) : menu_text(english));
}

// The next letter of a menu_text() line: a font code below 0x100, or a code
// point. 0 (draws nothing) for a letter cut off by a fitted or scrolled line.
inline unsigned next_letter(const std::string& text, std::size_t& at) {
    const unsigned c = static_cast<unsigned char>(text[at++]);
    if (c < 0x80u || !wide_text()) return c;
    const int more = (c >> 5) == 0x6u ? 1 : (c >> 4) == 0xEu ? 2 : (c >> 3) == 0x1Eu ? 3 : 0;
    if (!more) return 0u;
    unsigned point = c & (0x3Fu >> more);
    for (int k = 0; k < more; ++k) {
        if (at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0u) != 0x80u) return 0u;
        point = (point << 6) | (static_cast<unsigned char>(text[at++]) & 0x3Fu);
    }
    return point;
}
// The 12x12 picture of a letter: the ROM's own for a name read from a Chinese
// ROM, else our table's.
inline const std::uint8_t* wide_glyph(unsigned code) {
    if (const std::uint8_t* own = chinese_text::picture(code)) return own;
    const WideGlyph* end = wide_font.glyphs + wide_font.count;
    const WideGlyph* g = std::lower_bound(wide_font.glyphs, end, code,
        [](const WideGlyph& row, unsigned value) { return row.code < value; });
    return g != end && g->code == code ? g->bits : nullptr;
}

constexpr int kWideAdvance = 12;
// `widths` is the menu font's advance for each code from 0x20 up.
inline int letter_advance(unsigned code, const std::uint8_t* widths) {
    if (code < 0x20u) return 0;
    return wide_text() && code >= 0x80u ? kWideAdvance : widths[code - 0x20u];
}
inline int menu_text_width(const std::string& text, const std::uint8_t* widths) {
    int width = 0;
    for (std::size_t at = 0; at < text.size();) width += letter_advance(next_letter(text, at), widths);
    return width;
}

// Letter and shadow pixels only: put(x, y, index). `pixel_of(code, gx, gy)`
// reads the 8x8 font. A wide letter is two rows taller at the top, so it
// sits on the same line.
template <class PixelOf, class Put>
void draw_menu_text(const std::string& text, int x, int y, const std::uint8_t* widths,
                    std::uint8_t letter, std::uint8_t shadow, PixelOf pixel_of, Put put) {
    for (std::size_t at = 0; at < text.size();) {
        const unsigned code = next_letter(text, at);
        if (wide_text() && code >= 0x80u) {
            if (const std::uint8_t* bits = wide_glyph(code)) {
                const auto ink = [&](int gx, int gy) {
                    return gx >= 0 && gy >= 0 && gx < 12 && gy < 12 &&
                           (bits[gy * 2 + gx / 8] >> (7 - gx % 8) & 1) != 0;
                };
                for (int gy = 0; gy <= 12; ++gy)
                    for (int gx = 0; gx <= 12; ++gx)
                        if (ink(gx, gy)) put(x + gx, y - 2 + gy, letter);
                        else if (ink(gx - 1, gy - 1)) put(x + gx, y - 2 + gy, shadow);
            }
        } else if (code >= 0x20u) {
            for (int gy = 0; gy < 8; ++gy)
                for (int gx = 0; gx < 8; ++gx) {
                    const std::uint8_t v = pixel_of(static_cast<unsigned char>(code), gx, gy);
                    if (v == letter || v == shadow) put(x + gx, y + gy, v);
                }
        }
        x += letter_advance(code, widths);
    }
}
}  // namespace gsr
